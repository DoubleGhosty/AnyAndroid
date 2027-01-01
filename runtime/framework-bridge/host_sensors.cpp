// The sensors of the device, the simulated ones, and the queues of their events: see host_sensors.h.
//
// SensorService and SensorEventConnection (frameworks/native/services/sensorservice, android-17.0.0_r1), for the periods,
// the errors, the first event of a sensor that tells its changes, the flushes and the applications out of sight. Android
// gives every client the events at the pace of the fastest; here each has its own.
#include "framework-bridge/host_sensors.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <string_view>
#include <thread>

#include "common/clock.h"
#include "common/log.h"

namespace aa::bridge::sensors {

namespace {

constexpr int64_t kUs = 1'000, kMs = 1'000'000;
// How often a sensor that only tells its changes is looked at, at most, and any other.
constexpr int kOnChangePeriodUs = 20'000, kLeastPeriodUs = 1'000;
// The events that wait for one client; then the oldest are lost.
constexpr size_t kCapacity = 256;
// Below this, the waits need a precise timer, which nothing interrupts.
constexpr int64_t kPreciseWait = 16 * kMs;

int64_t now() { return clock::monotonic_nanos(); }

// --- The simulated sensors --------------------------------------------------------------------------------

struct Kind {
  std::string_view name;
  int type;
  size_t values;
  float max_range, resolution;
  int min_delay_us, flags;
};
// The motion sensors are faster than the 200 Hz that an application is allowed without a permission.
constexpr Kind kKinds[] = {
    {"accelerometer", kAccelerometer, 3, 78.4532f, 0.01f, 2500, kContinuous},
    {"magnetic_field", kMagneticField, 3, 2000, 0.1f, 2500, kContinuous},
    {"gyroscope", kGyroscope, 3, 34.906586f, 0.0001f, 2500, kContinuous},
    {"light", kLight, 1, 100000, 1, 0, kOnChange},
    {"rotation_vector", kRotationVector, 4, 1, 0.0001f, 2500, kContinuous},
};

class Simulated final : public Source {
 public:
  explicit Simulated(Options::Simulated what) : what_(std::move(what)) {}
  bool read(Reading& r) override {
    const int64_t time = now();
    if (start_ == 0) start_ = time;
    const std::vector<float>* values = nullptr;
    for (const auto& [ms, v] : what_.values) {
      if (time - start_ >= ms * kMs) values = &v;
    }
    std::copy(values->begin(), values->end(), r.values);
    if (what_.type == kRotationVector) r.values[4] = -1;  // the accuracy of the heading: unknown
    return true;
  }

 private:
  const Options::Simulated what_;
  int64_t start_ = 0;
};

bool parse_values(std::string_view text, size_t count, std::vector<float>& out) {
  while (true) {
    const size_t comma = text.find(',');
    const std::string one(text.substr(0, comma));
    char* end = nullptr;
    const float value = std::strtof(one.c_str(), &end);
    if (one.empty() || *end != 0 || !std::isfinite(value)) return false;
    out.push_back(value);
    if (comma == text.npos) return out.size() == count;
    text.remove_prefix(comma + 1);
  }
}

bool parse_sensor(std::string_view text, Options::Simulated& out) {
  const size_t equals = text.find('=');
  if (equals == text.npos) return false;
  const auto* kind = std::find_if(std::begin(kKinds), std::end(kKinds), [&](const Kind& k) { return k.name == text.substr(0, equals); });
  if (kind == std::end(kKinds)) return false;
  out.type = kind->type;
  text.remove_prefix(equals + 1);
  int64_t ms = 0;
  while (true) {
    const size_t at = text.find('@');
    std::vector<float> values;
    if (!parse_values(text.substr(0, at), kind->values, values)) return false;
    out.values.emplace_back(ms, std::move(values));
    if (at == text.npos) return true;
    text.remove_prefix(at + 1);
    const size_t colon = text.find(':');
    if (colon == text.npos) return false;
    const std::string moment(text.substr(0, colon));
    char* end = nullptr;
    const long long after = std::strtoll(moment.c_str(), &end, 10);
    if (moment.empty() || *end != 0 || after <= ms || after > 3'600'000) return false;
    ms = after;
    text.remove_prefix(colon + 1);
  }
}

std::vector<Sensor> find_all(const Options& options) {
  std::vector<Sensor> found;
  if (options.kind == Options::Kind::kWindows) {
    std::string said;
    found = windows_sensors(said);
    if (!found.empty()) aa::log::print_error("[AnyAndroid] capteurs de Windows : %s\n", said.c_str());
  } else if (options.kind == Options::Kind::kSimulated) {
    for (const auto& one : options.sensors) {
      const auto* kind = std::find_if(std::begin(kKinds), std::end(kKinds), [&](const Kind& k) { return k.type == one.type; });
      Sensor s;
      s.handle = int(found.size()) + 1;
      s.type = kind->type;
      s.name = "Simulated " + std::string(kind->name);
      s.vendor = "AA_HOST_SENSORS";
      s.max_range = kind->max_range;
      s.resolution = kind->resolution;
      s.power = 0.5f;
      s.min_delay_us = kind->min_delay_us;
      s.max_delay_us = 1'000'000;
      s.flags = kind->flags;
      s.source = std::make_shared<Simulated>(one);
      found.push_back(std::move(s));
    }
  }
  return found;
}

struct Devices {
  std::mutex lock;
  // The last one is the present one; those before it stay for who still reads them.
  std::vector<std::unique_ptr<const std::vector<Sensor>>> lists;
};
Devices& devices() {
  static auto* d = new Devices();  // never destroyed: the sampling thread uses it
  return *d;
}

}  // namespace

// --- The queues -------------------------------------------------------------------------------------------

namespace {
struct Subscription {
  const Sensor* sensor;
  int64_t period;  // ns
  int64_t next;    // when it is due
  bool sent;       // `last` was given to the client
  Reading last;
};
}  // namespace

struct Queue::State {
  Limits limits;
  std::function<void()> wake;
  // With the engine's lock.
  std::map<int, Subscription> active;
  std::deque<Event> events;

  // True when the client has to be woken.
  bool push(Event event) {
    if (events.size() >= kCapacity) {
      // A flush that never completes would be worse than a lost value.
      const auto oldest = std::find_if(events.begin(), events.end(), [](const Event& e) { return !e.flushed; });
      if (oldest != events.end()) events.erase(oldest);
    }
    events.push_back(std::move(event));
    return events.size() == 1;
  }
};

namespace {

struct Engine {
  std::mutex lock;
  std::condition_variable changed;
  std::vector<std::shared_ptr<Queue::State>> queues;
  bool access = true;
  bool started = false;

  // With the lock.
  void start() {
    if (!started) {
      started = true;
      std::thread([this] { loop(); }).detach();
    }
    changed.notify_all();
  }
  void loop();
};

Engine& engine() {
  static auto* e = new Engine();  // never destroyed: its thread uses it
  return *e;
}

bool same(const Reading& a, const Reading& b) {
  return a.accuracy == b.accuracy && std::memcmp(a.values, b.values, sizeof a.values) == 0;
}

// The period of a subscription, in nanoseconds.
int64_t effective_period(const Sensor& sensor, int64_t period_us) {
  const int least = sensor.flags == kOnChange ? kOnChangePeriodUs : std::max(sensor.min_delay_us, kLeastPeriodUs);
  return std::max<int64_t>(period_us, least) * kUs;
}

// adjustSamplingPeriodBasedOnMicAndPermission; without the switch of the microphone's privacy.
int adjust_period(const Limits& limits, const Sensor& sensor, int64_t& period_us) {
  if (!rate_capped_type(sensor.type) || !limits.capped || period_us >= kCappedPeriodUs) return kOk;
  period_us = kCappedPeriodUs;
  return limits.debuggable ? kPermissionDenied : kOk;
}

void Engine::loop() {
  clock::use_precise_timers();
  std::map<const Sensor*, int> intervals;  // what each source was last asked, in microseconds
  std::unique_lock<std::mutex> guard(lock);
  while (true) {
    const int64_t time = now();
    int64_t next = std::numeric_limits<int64_t>::max();
    std::map<const Sensor*, int> wanted;
    std::map<const Sensor*, Reading> due;
    for (const auto& queue : queues) {
      if (!access) break;
      for (const auto& [handle, s] : queue->active) {
        const int period = int(s.period / kUs);
        const auto [it, first] = wanted.emplace(s.sensor, period);
        if (!first) it->second = std::min(it->second, period);
        if (s.next <= time) due[s.sensor];
        next = std::min(next, s.next);
      }
    }
    if (due.empty() && wanted == intervals) {
      if (next == std::numeric_limits<int64_t>::max()) {
        changed.wait(guard);
      } else if (const int64_t wait = next - time; wait > kPreciseWait) {
        changed.wait_for(guard, std::chrono::nanoseconds(wait - kPreciseWait));
      } else {
        guard.unlock();
        if (!clock::precise_sleep(wait)) std::this_thread::sleep_for(std::chrono::nanoseconds(wait));
        guard.lock();
      }
      continue;
    }

    guard.unlock();
    for (const auto& [sensor, period] : wanted) {
      if (const auto it = intervals.find(sensor); it == intervals.end() || it->second != period) sensor->source->set_interval_us(period);
    }
    for (const auto& [sensor, period] : intervals) {
      if (!wanted.contains(sensor)) sensor->source->set_interval_us(0);
    }
    intervals = std::move(wanted);
    std::erase_if(due, [](auto& one) { return !one.first->source->read(one.second); });
    const int64_t when = now();
    guard.lock();

    std::vector<std::shared_ptr<Queue::State>> woken;
    for (const auto& queue : queues) {
      if (!access) break;  // lost meanwhile
      bool wake = false;
      for (auto& [handle, s] : queue->active) {
        if (s.next > time) continue;
        s.next = std::max(s.next + s.period, when);
        const auto it = due.find(s.sensor);
        if (it == due.end()) continue;  // no value
        const Reading& reading = it->second;
        if (s.sensor->flags == kOnChange && s.sent && same(s.last, reading)) continue;
        s.sent = true;
        s.last = reading;
        wake |= queue->push({handle, s.sensor->type, false, when, reading});
      }
      if (wake) woken.push_back(queue);
    }
    if (woken.empty()) continue;
    guard.unlock();
    for (const auto& queue : woken) queue->wake();
    woken.clear();
    guard.lock();
  }
}

}  // namespace

Options parse_options(const char* text) {
  Options options;
  if (!text || !*text) return options;
  std::istringstream words(text);
  std::string word;
  while (words >> word) {
    Options::Simulated one;
    if (!parse_sensor(word, one)) return {Options::Kind::kNone, {}};
    options.sensors.push_back(std::move(one));
  }
  options.kind = options.sensors.empty() ? Options::Kind::kNone : Options::Kind::kSimulated;
  return options;
}

void configure(const Options& options) {
  auto found = std::make_unique<const std::vector<Sensor>>(find_all(options));
  std::lock_guard<std::mutex> guard(devices().lock);
  devices().lists.push_back(std::move(found));
}

const std::vector<Sensor>& list() {
  Devices& d = devices();
  std::lock_guard<std::mutex> guard(d.lock);
  if (d.lists.empty()) {
    d.lists.push_back(std::make_unique<const std::vector<Sensor>>(find_all(parse_options(std::getenv("AA_HOST_SENSORS")))));
  }
  return *d.lists.back();
}

const Sensor* find(int handle) {
  for (const Sensor& s : list()) {
    if (s.handle == handle) return &s;
  }
  return nullptr;
}

bool rate_capped_type(int type) {
  constexpr int kAccelerometerUncalibrated = 35, kGyroscopeUncalibrated = 16, kMagneticFieldUncalibrated = 14;
  return type == kAccelerometer || type == kAccelerometerUncalibrated || type == kGyroscope || type == kGyroscopeUncalibrated ||
         type == kMagneticField || type == kMagneticFieldUncalibrated;
}

int min_delay_us(const Sensor& sensor, const Limits& limits) {
  // Sensor::capMinDelayMicros.
  return limits.capped && rate_capped_type(sensor.type) ? std::max(sensor.min_delay_us, kCappedPeriodUs) : sensor.min_delay_us;
}

void set_access(bool active) {
  Engine& e = engine();
  std::lock_guard<std::mutex> guard(e.lock);
  if (e.access == active) return;
  e.access = active;
  if (!active) return;
  // onSensorAccessChanged: the sensors start again, those that tell their changes with their present value.
  const int64_t time = now();
  for (const auto& queue : e.queues) {
    for (auto& [handle, s] : queue->active) {
      s.next = time;
      s.sent = false;
    }
  }
  e.changed.notify_all();
}

Queue::Queue(const Limits& limits, std::function<void()> wake) : state_(std::make_shared<State>()) {
  state_->limits = limits;
  state_->wake = std::move(wake);
  Engine& e = engine();
  std::lock_guard<std::mutex> guard(e.lock);
  e.queues.push_back(state_);
}

Queue::~Queue() {
  Engine& e = engine();
  std::lock_guard<std::mutex> guard(e.lock);
  std::erase(e.queues, state_);
  e.changed.notify_all();
}

int Queue::enable(int handle, int period_us) {
  const Sensor* sensor = find(handle);
  if (!sensor) return kBadValue;
  int64_t period = std::min(period_us, sensor->max_delay_us);
  const int status = adjust_period(state_->limits, *sensor, period);
  if (status != kOk) return status;
  period = effective_period(*sensor, period);
  Engine& e = engine();
  std::lock_guard<std::mutex> guard(e.lock);
  const auto [it, added] = state_->active.emplace(handle, Subscription{sensor, period, now(), false, {}});
  if (!added) it->second.period = period;
  e.start();
  return kOk;
}

int Queue::disable(int handle) {
  Engine& e = engine();
  std::lock_guard<std::mutex> guard(e.lock);
  if (state_->active.erase(handle) == 0) return kBadValue;
  e.changed.notify_all();
  return kOk;
}

int Queue::set_rate(int handle, int64_t period_ns) {
  const Sensor* sensor = find(handle);
  if (!sensor || period_ns < 0) return kBadValue;
  int64_t period = period_ns / kUs;
  const int status = adjust_period(state_->limits, *sensor, period);
  if (status != kOk) return status;
  Engine& e = engine();
  std::lock_guard<std::mutex> guard(e.lock);
  const auto it = state_->active.find(handle);
  if (it == state_->active.end()) return kBadValue;
  it->second.period = effective_period(*sensor, period);
  it->second.next = std::min(it->second.next, now() + it->second.period);
  e.changed.notify_all();
  return kOk;
}

int Queue::flush() {
  bool wake = false;
  {
    Engine& e = engine();
    std::lock_guard<std::mutex> guard(e.lock);
    if (state_->active.empty()) return kOk;
    if (!e.access) return kInvalidOperation;
    for (const auto& [handle, s] : state_->active) wake |= state_->push({handle, 0, true, 0, {}});
  }
  if (wake) state_->wake();
  return kOk;
}

std::vector<Event> Queue::take(size_t most) {
  std::lock_guard<std::mutex> guard(engine().lock);
  auto& events = state_->events;
  const auto end = events.begin() + std::ptrdiff_t(std::min(most, events.size()));
  std::vector<Event> taken(std::make_move_iterator(events.begin()), std::make_move_iterator(end));
  events.erase(events.begin(), end);
  return taken;
}

bool Queue::empty() const {
  std::lock_guard<std::mutex> guard(engine().lock);
  return state_->events.empty();
}

}  // namespace aa::bridge::sensors
