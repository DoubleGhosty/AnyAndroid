// The primary input and its recordings: see audio_capture.h.
#include "framework-bridge/audio_capture.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <numbers>
#include <numeric>
#include <thread>
#include <utility>

#include "common/clock.h"
#include "common/log.h"

namespace aa::bridge::audio {

namespace {

// --- The made-up microphone ----------------------------------------------------------------------

void unplug();

class Tone final : public CaptureSource {
 public:
  explicit Tone(const CaptureOptions& o) : o_(o) {}
  uint32_t sample_rate() const override { return o_.sample_rate; }
  uint32_t channels() const override { return o_.channels; }

  bool start() override {
    began_ = clock::monotonic_nanos();
    given_ = 0;
    return true;
  }
  void stop() override {}

  void wait(int ms) override {
    if (!clock::precise_sleep(int64_t(ms) * 1'000'000)) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
  }

  bool pull(std::vector<float>& out, int64_t& when) override {
    const int64_t elapsed = clock::monotonic_nanos() - began_;
    if (o_.lasts_ms != 0 && elapsed / 1'000'000 >= o_.lasts_ms) {
      unplug();
      return false;
    }
    const auto due = uint64_t(elapsed / 1000 * int64_t(o_.sample_rate) / 1'000'000);
    if (due == given_) return true;
    for (; given_ < due; given_++) {
      // The cycle first, so that a long recording keeps its precision.
      const double turn = double(given_ * o_.tone_hz % o_.sample_rate) / o_.sample_rate;
      out.insert(out.end(), o_.channels, float(0.5 * std::sin(2 * std::numbers::pi * turn)));
    }
    when = began_ + int64_t(given_ * 1'000'000 / o_.sample_rate) * 1000;
    return true;
  }

 private:
  const CaptureOptions o_;
  int64_t began_ = 0;
  uint64_t given_ = 0;
};

struct Options {
  std::mutex lock;
  CaptureOptions value = parse_capture_options(std::getenv("AA_HOST_MICROPHONE"));
};
Options& options() {
  static auto* o = new Options();  // never destroyed
  return *o;
}
CaptureOptions current_options() {
  std::lock_guard<std::mutex> guard(options().lock);
  return options().value;
}

// The made-up microphone goes away: from now on, there is none.
void unplug() {
  std::lock_guard<std::mutex> guard(options().lock);
  options().value.kind = CaptureOptions::Kind::kNone;
}

std::unique_ptr<CaptureSource> open_source(std::string& error) {
  const CaptureOptions o = current_options();
  switch (o.kind) {
    case CaptureOptions::Kind::kHost:
      return open_host_microphone(error);
    case CaptureOptions::Kind::kTone:
      return std::make_unique<Tone>(o);
    case CaptureOptions::Kind::kNone:
      break;
  }
  error = "aucun appareil d'enregistrement";
  return nullptr;
}

// --- What the processes share ----------------------------------------------------------------------

struct SharedCapture {
  static constexpr size_t kRecords = 256;
  std::atomic<int32_t> muted;
  std::atomic<int32_t> heard[kRecords];  // ports of the recordings that are not silenced
};

std::function<std::string()>& capture_domain() {
  static auto* f = new std::function<std::string()>();  // never destroyed
  return *f;
}

SharedCapture& shared() {
  static SharedCapture* s = [] {
    const std::string name = capture_domain() ? capture_domain()() : std::string();
    if (!name.empty()) {
      // Held until the process ends, as its view. A new one is zeroed.
      if (HANDLE file = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(sizeof(SharedCapture)), name.c_str())) {
        if (void* view = MapViewOfFile(file, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedCapture))) return static_cast<SharedCapture*>(view);
        CloseHandle(file);
      }
    }
    return new SharedCapture();
  }();
  return *s;
}

// --- Formats ---------------------------------------------------------------------------------------

// clamp8_from_float, clamp16_from_float, clamp24_from_float, clamp32_from_float (audio_utils/primitives.h).
void store_sample(uint8_t* to, float v, Format format) {
  const auto scaled = [v](double scale) {
    return std::clamp(std::nearbyint(double(v) * scale), -scale, scale - 1);
  };
  switch (format) {
    case Format::kPcm8:
      *to = uint8_t(int(scaled(128)) + 128);
      return;
    case Format::kPcm16: {
      const auto s = int16_t(scaled(32768));
      std::memcpy(to, &s, sizeof s);
      return;
    }
    case Format::kPcm24: {
      const auto s = int32_t(scaled(8388608));
      to[0] = uint8_t(s);
      to[1] = uint8_t(s >> 8);
      to[2] = uint8_t(s >> 16);
      return;
    }
    case Format::kPcm32: {
      const auto s = int32_t(int64_t(scaled(2147483648.0)));
      std::memcpy(to, &s, sizeof s);
      return;
    }
    case Format::kFloat:
      std::memcpy(to, &v, sizeof v);
      return;
  }
}

// RecordBufferConverter. By their number, the device's own channels, silent when it does not have them. By their place,
// one channel is the mean of them all, and the second is the first again when the device has only that.
void map_channels(const float* in, size_t frames, uint32_t from, uint32_t to, uint32_t index_mask, std::vector<float>& out) {
  out.resize(frames * to);
  for (size_t f = 0; f < frames; f++) {
    const float* s = in + f * from;
    float* d = out.data() + f * to;
    if (index_mask != 0) {
      for (uint32_t left = index_mask, c = 0; c < to; c++, left &= left - 1) {
        const uint32_t number = uint32_t(std::countr_zero(left));
        d[c] = number < from ? s[number] : 0.0f;
      }
      continue;
    }
    if (to == 1) {
      d[0] = std::accumulate(s, s + from, 0.0f) / float(from);
      continue;
    }
    for (uint32_t c = 0; c < to; c++) d[c] = c < from ? s[c] : from == 1 && c == 1 ? s[0] : 0.0f;
  }
}

double bessel_i0(double x) {
  double sum = 1, term = 1;
  for (int k = 1; term > sum * 1e-12; k++) {
    term *= (x / 2 / k) * (x / 2 / k);
    sum += term;
  }
  return sum;
}

}  // namespace

// --- The rate ----------------------------------------------------------------------------------------

void Resampler::configure(uint32_t from, uint32_t to, uint32_t channels) {
  from_ = from;
  to_ = to;
  channels_ = channels;
  const uint32_t common = std::gcd(from, to);
  up_ = to / common;
  down_ = from / common;
  kernel_.clear();
  if (from != to) {
    constexpr double kBeta = 8;  // of the window: about 80 dB
    constexpr uint32_t kMostPhases = 1024;
    // The band kept, of the input's; 16 lobes on each side.
    const double band = 0.94 * std::min(1.0, double(to) / from);
    half_ = size_t(std::ceil(16 / std::min(1.0, double(to) / from)));
    phases_ = std::min(up_, kMostPhases);
    kernel_.resize(phases_ * 2 * half_);
    for (uint32_t p = 0; p < phases_; p++) {
      float* row = kernel_.data() + p * 2 * half_;
      double sum = 0;
      std::vector<double> taps(2 * half_);
      for (size_t i = 0; i < taps.size(); i++) {
        const double t = double(i) - double(half_ - 1) - double(p) / phases_;
        const double x = std::numbers::pi * t * band, edge = t / double(half_);
        const double window = std::abs(edge) >= 1 ? 0 : bessel_i0(kBeta * std::sqrt(1 - edge * edge));
        taps[i] = (x == 0 ? 1 : std::sin(x) / x) * window;
        sum += taps[i];
      }
      for (size_t i = 0; i < taps.size(); i++) row[i] = float(taps[i] / sum);
    }
  }
  reset();
}

void Resampler::reset() {
  phase_ = 0;
  at_ = 0;
  // Silence before the first frame, which is under the middle of the kernel.
  input_.assign(kernel_.empty() ? 0 : (half_ - 1) * channels_, 0.0f);
}

void Resampler::process(const float* in, size_t frames, std::vector<float>& out) {
  if (kernel_.empty()) {
    out.insert(out.end(), in, in + frames * channels_);
    return;
  }
  input_.insert(input_.end(), in, in + frames * channels_);
  const size_t have = input_.size() / channels_, taps = 2 * half_;
  while (at_ + taps <= have) {
    const float* row = kernel_.data() + size_t(uint64_t(phase_) * phases_ / up_) * taps;
    const float* s = input_.data() + at_ * channels_;
    for (uint32_t c = 0; c < channels_; c++) {
      float sum = 0;
      for (size_t i = 0; i < taps; i++) sum += row[i] * s[i * channels_ + c];
      out.push_back(sum);
    }
    const uint64_t next = uint64_t(phase_) + down_;
    at_ += size_t(next / up_);
    phase_ = uint32_t(next % up_);
  }
  const size_t done = std::min(at_, have);
  input_.erase(input_.begin(), input_.begin() + ptrdiff_t(done * channels_));
  at_ -= done;
}

// --- A recording ---------------------------------------------------------------------------------------

struct Record::Impl {
  mutable std::mutex lock;
  mutable std::condition_variable changed;
  RecordParams p;
  size_t frame_size = 0;
  std::vector<uint8_t> ring;       // frame_count frames
  uint64_t front = 0, rear = 0;    // frames read and recorded since the creation
  uint64_t started_at = 0;         // `rear` at the last start: the position is 0 there
  std::vector<float> waiting;      // converted, without room in the ring
  Resampler resampler;
  std::vector<float> mapped;
  bool active = false, dead = false, overrunning = false;
  uint64_t run = 0;                // counts the starts
  uint32_t marker = 0, period = 0, next_period = 0, overruns = 0;
  bool marker_reached = false;
  int64_t when = 0;
  std::vector<RecordEvent> events;
  std::function<void()> listener;

  uint32_t position() const { return uint32_t(rear - started_at); }

  // From the input's thread; `when_last` is the time of the last frame.
  void deliver(const float* in, size_t frames, uint32_t rate, uint32_t channels, int64_t when_last) {
    std::function<void()> tell;
    {
      std::lock_guard<std::mutex> guard(lock);
      if (!active || frames == 0) return;
      map_channels(in, frames, channels, p.channels, p.index_mask, mapped);
      if (microphone_muted() || record_silenced(p.port)) std::fill(mapped.begin(), mapped.end(), 0.0f);
      if (resampler.from() != rate) resampler.configure(rate, p.sample_rate, p.channels);
      resampler.process(mapped.data(), frames, waiting);
      store();
      const size_t left = waiting.size() / p.channels;
      if (left == 0) {
        overrunning = false;
      } else {
        if (!overrunning) {
          overrunning = true;
          overruns++;
          events.push_back({RecordEvent::Kind::kOverrun, position()});
        }
        // ResamplerBufferProvider::sync: a client this late starts again from now.
        if (left > size_t(p.sample_rate) * kInputPeriodMs * kInputPeriods / 1000) waiting.clear();
      }
      when = when_last - int64_t(left * 1'000'000'000 / p.sample_rate);
      tell = listener;
    }
    changed.notify_all();
    if (tell) tell();
  }

  // What fits in the ring, and the events of the positions it reaches.
  void store() {
    const size_t have = waiting.size() / p.channels, room = p.frame_count - size_t(rear - front);
    const size_t frames = std::min(have, room), sample = bytes_per_sample(p.format);
    for (size_t f = 0; f < frames; f++) {
      uint8_t* to = ring.data() + size_t((rear + f) % p.frame_count) * frame_size;
      for (uint32_t c = 0; c < p.channels; c++) store_sample(to + c * sample, waiting[f * p.channels + c], p.format);
    }
    waiting.erase(waiting.begin(), waiting.begin() + ptrdiff_t(frames * p.channels));
    rear += frames;
    const auto reached = [this](uint32_t mark) { return position() - mark < 0x80000000u; };
    if (marker != 0 && !marker_reached && reached(marker)) {
      marker_reached = true;
      events.push_back({RecordEvent::Kind::kMarker, marker});
    }
    while (period != 0 && reached(next_period)) {
      events.push_back({RecordEvent::Kind::kNewPosition, next_period});
      next_period += period;
    }
  }

  // The device of the start number `of` is gone; a start made since then has its own.
  void fail(uint64_t of) {
    std::function<void()> tell;
    {
      std::lock_guard<std::mutex> guard(lock);
      if (!active || run != of) return;
      active = false;
      dead = true;
      tell = listener;
    }
    changed.notify_all();
    if (tell) tell();
  }
};

namespace {

// --- The input's thread ----------------------------------------------------------------------------------

struct Input {
  // A recording, and which of its starts this is.
  struct Started {
    std::shared_ptr<Record::Impl> record;
    uint64_t run;
  };

  std::mutex lock;
  std::condition_variable changed;
  std::vector<Started> active;
  bool started = false, running = false;
  uint64_t failures = 0;

  void loop();
  bool add(const std::shared_ptr<Record::Impl>& record, uint64_t run);
  void remove(const std::shared_ptr<Record::Impl>& record);
};

Input& input() {
  static auto* i = new Input();  // never destroyed: its thread uses it
  return *i;
}

bool Input::add(const std::shared_ptr<Record::Impl>& record, uint64_t run) {
  std::unique_lock<std::mutex> guard(lock);
  if (!started) {
    started = true;
    std::thread([this] { loop(); }).detach();
  }
  active.push_back({record, run});
  const uint64_t before = failures;
  changed.notify_all();
  changed.wait(guard, [&] { return running || failures != before; });
  return failures == before;
}

void Input::remove(const std::shared_ptr<Record::Impl>& record) {
  std::lock_guard<std::mutex> guard(lock);
  std::erase_if(active, [&](const Started& s) { return s.record == record; });
}

void Input::loop() {
  constexpr int kWaitMs = 10;
  std::unique_lock<std::mutex> guard(lock);
  bool gave = true;  // the last device gave frames before it went
  for (;;) {
    changed.wait(guard, [&] { return !active.empty(); });
    guard.unlock();
    std::string error;
    std::unique_ptr<CaptureSource> source = gave ? open_source(error) : nullptr;
    const bool ok = source && source->start();
    if (!ok && gave) aa::log::print_error("[AnyAndroid] micro : %s\n", error.empty() ? "l'enregistrement ne démarre pas" : error.c_str());
    guard.lock();
    gave = true;
    if (!ok) {
      const auto failed = std::exchange(active, {});
      failures++;
      guard.unlock();
      changed.notify_all();
      for (const auto& [record, run] : failed) record->fail(run);
      guard.lock();
      continue;
    }
    running = true;
    changed.notify_all();
    gave = false;
    std::vector<float> frames;
    bool alive = true;
    while (alive && !active.empty()) {
      const auto records = active;
      guard.unlock();
      source->wait(kWaitMs);
      frames.clear();
      int64_t when = 0;
      alive = source->pull(frames, when);
      gave = gave || !frames.empty();
      for (const auto& s : records) {
        s.record->deliver(frames.data(), frames.size() / source->channels(), source->sample_rate(), source->channels(), when);
      }
      guard.lock();
    }
    // The device is gone: the recordings go on with the new default one.
    gave = gave || alive;
    running = false;
    guard.unlock();
    source->stop();
    source.reset();
    changed.notify_all();
    guard.lock();
  }
}

}  // namespace

size_t record_frame_count(uint32_t sample_rate, size_t requested, size_t& notification_frames) {
  const size_t most = std::max<size_t>(1, (size_t(sample_rate) * kInputPeriodMs + 999) / 1000);
  // kMinNotifications (3), which is more than kMinMs (30 ms).
  if (notification_frames == 0 || notification_frames > most) notification_frames = most;
  return std::max(requested, most * 3);
}

Record::Record(const RecordParams& params) : params_(params), impl_(std::make_shared<Impl>()) {
  impl_->p = params;
  impl_->frame_size = frame_size();
  impl_->ring.resize(params.frame_count * impl_->frame_size);
}

Record::~Record() {
  set_listener(nullptr);
  stop();
}

bool Record::start() {
  uint64_t run;
  {
    std::lock_guard<std::mutex> guard(impl_->lock);
    Impl& r = *impl_;
    if (r.active) return true;
    r.front = r.started_at = r.rear;
    r.waiting.clear();
    r.resampler.reset();
    r.marker_reached = r.overrunning = r.dead = false;
    r.next_period = r.period;
    r.when = 0;
    r.active = true;
    run = ++r.run;
  }
  if (input().add(impl_, run)) return true;
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->active = impl_->dead = false;  // it did not record
  return false;
}

void Record::stop() {
  {
    std::lock_guard<std::mutex> guard(impl_->lock);
    if (!impl_->active) return;
    impl_->active = false;
  }
  impl_->changed.notify_all();
  input().remove(impl_);
}

bool Record::active() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->active;
}

bool Record::dead() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->dead;
}

size_t Record::read(void* data, size_t bytes) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  Impl& r = *impl_;
  const size_t frames = std::min(bytes / r.frame_size, size_t(r.rear - r.front));
  const size_t at = size_t(r.front % r.p.frame_count), first = std::min(frames, r.p.frame_count - at);
  auto* to = static_cast<uint8_t*>(data);
  if (first != 0) std::memcpy(to, r.ring.data() + at * r.frame_size, first * r.frame_size);
  if (first != frames) std::memcpy(to + first * r.frame_size, r.ring.data(), (frames - first) * r.frame_size);
  r.front += frames;
  return frames * r.frame_size;
}

size_t Record::available() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return size_t(impl_->rear - impl_->front);
}

void Record::wait(size_t frames, int ms) const {
  std::unique_lock<std::mutex> guard(impl_->lock);
  impl_->changed.wait_for(guard, std::chrono::milliseconds(ms),
                          [&] { return !impl_->active || size_t(impl_->rear - impl_->front) >= frames; });
}

uint32_t Record::position() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->position();
}

void Record::set_marker(uint32_t frame) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->marker = frame;
  impl_->marker_reached = false;
}

uint32_t Record::marker() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->marker;
}

void Record::set_update_period(uint32_t frames) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->period = frames;
  impl_->next_period = impl_->position() + frames;
}

uint32_t Record::update_period() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->period;
}

uint32_t Record::overruns() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->overruns;
}

bool Record::timestamp(int64_t& frames, int64_t& when) const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  if (impl_->when == 0) return false;
  frames = int64_t(impl_->rear - impl_->started_at);
  when = impl_->when;
  return true;
}

std::vector<RecordEvent> Record::take_events() {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return std::exchange(impl_->events, {});
}

void Record::set_listener(std::function<void()> listener) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->listener = std::move(listener);
}

// --- The policy's decisions ------------------------------------------------------------------------------

void set_capture_domain(std::function<std::string()> name) { capture_domain() = std::move(name); }

bool set_record_silenced(int32_t port, bool silenced) {
  if (port == 0) return false;
  // Only the policy writes, one call at a time.
  std::atomic<int32_t>* free = nullptr;
  for (auto& h : shared().heard) {
    const int32_t known = h;
    if (known == port) {
      if (silenced) h = 0;
      return true;
    }
    if (known == 0 && !free) free = &h;
  }
  if (silenced) return true;
  if (free) *free = port;
  return free != nullptr;
}

void forget_record(int32_t port) { set_record_silenced(port, true); }

bool record_silenced(int32_t port) {
  return port != 0 && std::none_of(std::begin(shared().heard), std::end(shared().heard),
                                   [port](const std::atomic<int32_t>& h) { return h == port; });
}

void set_microphone_mute(bool mute) { shared().muted = mute ? 1 : 0; }
bool microphone_muted() { return shared().muted != 0; }

// --- The device ----------------------------------------------------------------------------------------------

CaptureOptions parse_capture_options(const char* text) {
  CaptureOptions o;
  if (!text || !*text) return o;
  unsigned hz = o.tone_hz, rate = o.sample_rate, channels = o.channels, ms = o.lasts_ms;
  char kind[8] = {};
  std::sscanf(text, "%7s %u %u %u %u", kind, &hz, &rate, &channels, &ms);
  o.kind = CaptureOptions::Kind::kNone;
  if (std::strcmp(kind, "tone") != 0 || rate < 4000 || rate > 192000 || hz > rate / 2 || channels < 1 || channels > kMaxChannels) return o;
  o.kind = CaptureOptions::Kind::kTone;
  o.tone_hz = hz;
  o.sample_rate = rate;
  o.channels = channels;
  o.lasts_ms = ms;
  return o;
}

void configure_capture(const CaptureOptions& o) {
  {
    std::lock_guard<std::mutex> guard(options().lock);
    options().value = o;
  }
  // The input of before, which its last recording has just left.
  Input& i = input();
  std::unique_lock<std::mutex> guard(i.lock);
  i.changed.wait(guard, [&] { return !i.running || !i.active.empty(); });
}

bool microphone_present() {
  const CaptureOptions o = current_options();
  if (o.kind != CaptureOptions::Kind::kHost) return o.kind == CaptureOptions::Kind::kTone;
  // Asked again after a while: a headset may be plugged in.
  static std::mutex lock;
  static int64_t asked = 0;
  static bool present = false;
  std::lock_guard<std::mutex> guard(lock);
  const int64_t now = clock::monotonic_nanos();
  if (asked == 0 || now - asked > 2'000'000'000) {
    present = host_microphone_present();
    asked = now;
  }
  return present;
}

}  // namespace aa::bridge::audio
