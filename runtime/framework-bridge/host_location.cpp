// The host's position, its made-up source and the natives of aa.host.services.HostLocation: see host_location.h.
#include "framework-bridge/host_location.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <numbers>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>

#include "common/clock.h"
#include "framework-bridge/internal.h"

namespace aa::bridge::location {

namespace {

constexpr int64_t kNever = std::numeric_limits<int64_t>::min();
constexpr int64_t kMs = 1'000'000;
// How long an answer of Windows about its permission is believed.
constexpr int64_t kAccessMs = 10'000;
// After a failure: then twice as long each time.
constexpr int64_t kFirstRetryMs = 1'000, kLastRetryMs = 30'000;

int64_t now() { return clock::monotonic_nanos(); }

bool number(std::string_view text, double& out) {
  const std::string copy(text);
  char* end = nullptr;
  out = std::strtod(copy.c_str(), &end);
  return !copy.empty() && *end == 0 && std::isfinite(out);
}

bool parse_place(std::string_view text, Place& out) {
  if (const size_t colon = text.find(':'); colon != text.npos) {
    if (!number(text.substr(0, colon), out.seconds)) return false;
    text.remove_prefix(colon + 1);
  }
  double values[4] = {0, 0, out.accuracy, out.altitude};
  size_t n = 0;
  while (true) {
    const size_t comma = text.find(',');
    if (n == 4 || !number(text.substr(0, comma), values[n++])) return false;
    if (comma == text.npos) break;
    text.remove_prefix(comma + 1);
  }
  if (n < 2 || std::abs(values[0]) > 90 || std::abs(values[1]) > 180 || values[2] < 0) return false;
  out.latitude = values[0];
  out.longitude = values[1];
  out.accuracy = values[2];
  out.altitude = values[3];
  return true;
}

// --- The thread and what it shares ------------------------------------------------------------------------

struct Engine {
  std::mutex lock;
  std::condition_variable changed;  // the request, the options
  std::condition_variable told;     // the news
  Options options = parse_options(std::getenv("AA_HOST_LOCATION"));
  Request request;
  uint64_t asked = 0;  // counts the requests
  bool started = false;
  bool is_open = false;
  std::optional<Access> access;
  int64_t access_at = kNever;
  bool refresh = false;
  News news;
  // The made-up source.
  int64_t first_open = kNever;
  int openings = 0;

  bool wants(uint64_t number) {
    std::lock_guard<std::mutex> guard(lock);
    return asked == number;
  }
  // With the lock.
  void answered(Access a) {
    access_at = now();
    if (access == a) return;
    access = a;
    news.access = a;
    if (a != Access::kAllowed) news.fix.reset();
    told.notify_all();
  }
  void start() {
    if (started) return;
    started = true;
    std::thread([this] { loop(); }).detach();
  }
  Access simulated_access();
  void loop();
};

Engine& engine() {
  static auto* e = new Engine();  // never destroyed: its thread uses it
  return *e;
}

// With the lock.
Access Engine::simulated_access() {
  switch (options.kind) {
    case Options::Kind::kDenied:
      return Access::kDenied;
    case Options::Kind::kPlaces: {
      const int64_t ms = first_open == kNever ? -1 : (now() - first_open) / kMs;
      if (options.unplug_ms >= 0 && ms >= options.unplug_ms) return Access::kUnavailable;
      if (options.deny_ms >= 0 && ms >= options.deny_ms) return Access::kDenied;
      return Access::kAllowed;
    }
    default:
      return Access::kUnavailable;
  }
}

class Journey final : public Source {
 public:
  Outcome read(int64_t, const std::function<bool()>&, Fix& fix) override {
    std::lock_guard<std::mutex> guard(engine().lock);
    switch (engine().simulated_access()) {
      case Access::kUnavailable:
        return Outcome::kGone;
      case Access::kDenied:
        return Outcome::kDenied;
      case Access::kAllowed:
        break;
    }
    const int64_t when = now();
    fix = place_at(engine().options.places, double(when - engine().first_open) / 1e9);
    fix.when = when;
    return Outcome::kFix;
  }
  int64_t least_interval_ms() const override { return 50; }
};

std::unique_ptr<Source> open_source(bool accurate, const std::function<bool()>& wanted, Access& access) {
  {
    Engine& e = engine();
    std::lock_guard<std::mutex> guard(e.lock);
    if (e.options.kind != Options::Kind::kWindows) {
      access = e.simulated_access();
      if (access != Access::kAllowed || e.openings++ < e.options.fail) return nullptr;
      if (e.first_open == kNever) e.first_open = now();
      return std::make_unique<Journey>();
    }
  }
  return open_windows_location(accurate, wanted, access);
}

void Engine::loop() {
  std::unique_ptr<Source> source;
  bool accurate = false;
  uint64_t served = 0;      // the request `retry_at` and `due` are for
  int64_t retry_ms = 0, retry_at = kNever, last = kNever;
  std::unique_lock<std::mutex> guard(lock);
  const auto close = [&] {
    if (!source) return;
    is_open = false;
    guard.unlock();
    source.reset();
    guard.lock();
  };
  const auto failed = [&] {
    retry_ms = retry_ms == 0 ? kFirstRetryMs : std::min(retry_ms * 2, kLastRetryMs);
    retry_at = now() + retry_ms * kMs;
  };
  // Until that time, unless something else is asked.
  const auto wait_until = [&](int64_t when) {
    const uint64_t seen = asked;
    const auto ms = std::chrono::milliseconds(std::max<int64_t>(1, (when - now() + kMs - 1) / kMs));
    changed.wait_for(guard, ms, [&] { return asked != seen || refresh; });
  };
  for (;;) {
    if (asked != served) {
      served = asked;
      retry_ms = 0;
      retry_at = kNever;
    }
    const bool stale = access_at == kNever || now() - access_at >= kAccessMs * kMs;
    if (refresh || (request.watch && stale && request.interval_ms < 0)) {
      refresh = false;
      Access a;
      if (options.kind == Options::Kind::kWindows) {
        guard.unlock();
        a = windows_location_access();
        guard.lock();
      } else {
        a = simulated_access();
      }
      answered(a);
      continue;
    }
    if (request.interval_ms < 0) {
      close();
      last = kNever;
      if (request.interval_ms >= 0 || refresh) continue;
      if (request.watch) {
        wait_until(access_at + kAccessMs * kMs);
      } else {
        changed.wait(guard, [&] { return request.watch || request.interval_ms >= 0 || refresh; });
      }
      continue;
    }
    const uint64_t number = asked;
    const auto wanted = [this, number] { return wants(number); };
    if (source && accurate != request.accurate) {
      close();
      continue;
    }
    if (retry_at != kNever && now() < retry_at) {
      wait_until(retry_at);
      continue;
    }
    if (!source) {
      const bool high = request.accurate;
      Access a = Access::kAllowed;
      guard.unlock();
      auto opened = open_source(high, wanted, a);
      guard.lock();
      answered(a);
      if (!opened) {
        if (asked == number) failed();
        continue;
      }
      source = std::move(opened);
      accurate = high;
      is_open = true;
      continue;
    }
    const int64_t interval = std::max(request.interval_ms, source->least_interval_ms());
    if (last != kNever && interval > (now() - last) / kMs) {
      // An interval may be as long as the clock: no sum of it.
      wait_until(last + std::min(interval, int64_t(3'600'000)) * kMs);
      continue;
    }
    Fix fix;
    guard.unlock();
    const auto outcome = source->read(std::min<int64_t>(interval / 2, 30'000), wanted, fix);
    guard.lock();
    switch (outcome) {
      case Source::Outcome::kFix:
        retry_ms = 0;
        last = now();
        answered(Access::kAllowed);
        // Nobody asks any more: it was not read for the next one who does.
        if (request.interval_ms < 0) break;
        news.fix = fix;
        told.notify_all();
        break;
      case Source::Outcome::kNothing:
        if (asked == number) failed();
        break;
      case Source::Outcome::kDenied:
      case Source::Outcome::kGone:
        close();
        answered(outcome == Source::Outcome::kDenied ? Access::kDenied : Access::kUnavailable);
        if (asked == number) failed();
        break;
    }
  }
}

}  // namespace

Options parse_options(const char* text) {
  Options out;
  if (!text || !*text) return out;
  Options none;
  none.kind = Options::Kind::kNone;
  if (std::strcmp(text, "denied") == 0) {
    out.kind = Options::Kind::kDenied;
    return out;
  }
  out.kind = Options::Kind::kPlaces;
  std::istringstream words(text);
  for (std::string word; words >> word;) {
    if (const size_t equals = word.find('='); equals != word.npos) {
      double value = 0;
      if (!number(std::string_view(word).substr(equals + 1), value) || value < 0 || value > 1e9) return none;
      const std::string name = word.substr(0, equals);
      if (name == "fail") {
        out.fail = int(value);
      } else if (name == "unplug") {
        out.unplug_ms = int64_t(value);
      } else if (name == "deny") {
        out.deny_ms = int64_t(value);
      } else {
        return none;
      }
      continue;
    }
    Place place;
    if (!parse_place(word, place)) return none;
    if (!out.places.empty() && place.seconds <= out.places.back().seconds) return none;
    out.places.push_back(place);
  }
  return out.places.empty() ? none : out;
}

Fix place_at(const std::vector<Place>& places, double seconds) {
  Fix fix;
  const auto next = std::find_if(places.begin(), places.end(), [&](const Place& p) { return p.seconds > seconds; });
  const Place& from = next == places.begin() ? *next : *std::prev(next);
  fix.latitude = from.latitude;
  fix.longitude = from.longitude;
  fix.accuracy = from.accuracy;
  fix.altitude = from.altitude;
  fix.speed = 0;
  if (next == places.begin() || next == places.end()) return fix;
  const double span = next->seconds - from.seconds, part = (seconds - from.seconds) / span;
  fix.latitude += part * (next->latitude - from.latitude);
  fix.longitude += part * (next->longitude - from.longitude);
  fix.altitude += part * (next->altitude - from.altitude);
  // The great circle of the whole step, on a sphere: good for a journey across a city.
  constexpr double kRadian = std::numbers::pi / 180, kEarth = 6'371'000;
  const double a = from.latitude * kRadian, b = next->latitude * kRadian, turn = (next->longitude - from.longitude) * kRadian;
  const double h = std::pow(std::sin((b - a) / 2), 2) + std::cos(a) * std::cos(b) * std::pow(std::sin(turn / 2), 2);
  fix.speed = 2 * kEarth * std::asin(std::min(1.0, std::sqrt(h))) / span;
  if (fix.speed > 0) {
    const double degrees =
        std::atan2(std::sin(turn) * std::cos(b), std::cos(a) * std::sin(b) - std::sin(a) * std::cos(b) * std::cos(turn)) / kRadian;
    fix.bearing = degrees < 0 ? degrees + 360 : degrees;
  }
  return fix;
}

void configure(const Options& options) {
  Engine& e = engine();
  std::lock_guard<std::mutex> guard(e.lock);
  e.options = options;
  e.access.reset();
  e.access_at = kNever;
  e.news = {};
  e.first_open = kNever;
  e.openings = 0;
}

void set_request(const Request& request) {
  Engine& e = engine();
  {
    std::lock_guard<std::mutex> guard(e.lock);
    e.request = request;
    e.asked++;
    if (request.interval_ms < 0) e.news.fix.reset();
    if (request.watch || request.interval_ms >= 0) e.start();
  }
  e.changed.notify_all();
}

Access access() {
  Engine& e = engine();
  std::unique_lock<std::mutex> guard(e.lock);
  if (e.options.kind != Options::Kind::kWindows) {
    const Access a = e.simulated_access();
    if (!e.access) e.access = a;  // the caller knows it: no news
    e.answered(a);
    return a;
  }
  if (!e.access) {
    guard.unlock();
    const Access a = windows_location_access();
    guard.lock();
    if (!e.access) {
      e.access = a;  // the caller knows it: no news
      e.access_at = now();
    }
  } else if (now() - e.access_at >= kAccessMs * kMs && !e.refresh) {
    e.refresh = true;
    e.start();
    e.changed.notify_all();
  }
  return *e.access;
}

News await(int ms) {
  Engine& e = engine();
  std::unique_lock<std::mutex> guard(e.lock);
  e.told.wait_for(guard, std::chrono::milliseconds(ms), [&] { return e.news.access || e.news.fix; });
  return std::exchange(e.news, {});
}

bool open() {
  std::lock_guard<std::mutex> guard(engine().lock);
  return engine().is_open;
}

}  // namespace aa::bridge::location

namespace aa::bridge {

void register_host_location(rt::NativeRegistry& r) {
  using rt::NativeArgs;
  using rt::Runtime;
  const char* host = "Laa/host/services/HostLocation;";
  r.bind(host, "nativeAccess", "()I", [](Runtime& rt, NativeArgs&) -> uint64_t {
    location::Access access = location::Access::kUnavailable;
    rt.run_blocking([&] { access = location::access(); });
    return rt::ret_int(int32_t(access));
  });
  r.bind(host, "nativeRequest", "(ZJZ)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    location::Request request;
    request.watch = a.z(0);
    request.interval_ms = a.i64(1);
    request.accurate = a.z(3);
    location::set_request(request);
    return 0;
  });
  // {access or -1} or {access or -1, latitude, longitude, accuracy, altitude, its accuracy, bearing, speed, age in
  // milliseconds}, what is unknown being NaN; null without news.
  r.bind(host, "nativeAwait", "()[D", [](Runtime& rt, NativeArgs&) -> uint64_t {
    location::News news;
    rt.run_blocking([&] { news = location::await(250); });  // the end of the process does not wait for this thread
    if (!news.access && !news.fix) return rt::ret_obj(rt::kNull);
    std::vector<double> values = {news.access ? double(int(*news.access)) : -1};
    if (news.fix) {
      const auto& f = *news.fix;
      values.insert(values.end(), {f.latitude, f.longitude, f.accuracy, f.altitude, f.vertical_accuracy, f.bearing, f.speed,
                                   double(clock::monotonic_nanos() - f.when) / 1e6});
    }
    const rt::Handle array = rt.new_array("[D", int32_t(values.size()));
    std::memcpy(rt.array(array, "double[]").data.data(), values.data(), values.size() * sizeof(double));
    return rt::ret_obj(array);
  });
}

}  // namespace aa::bridge
