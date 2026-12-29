// The host's camera, its made-up source and the pictures of a webcam as NV12: see host_camera.h.
#include "framework-bridge/host_camera.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "common/clock.h"
#include "framework-bridge/video_input.h"

namespace aa::bridge::camera {

namespace {

constexpr int64_t kMs = 1'000'000;
constexpr int32_t kBt601 = 4, kLimited = 2, kSdr = 3;  // VideoColors

bool number(std::string_view text, int64_t low, int64_t high, int64_t& out) {
  if (text.empty() || text.size() > 9) return false;
  int64_t v = 0;
  for (char c : text) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
  }
  out = v;
  return v >= low && v <= high;
}

bool color(std::string_view text, uint32_t& out) {
  if (text.size() != 6) return false;
  uint32_t v = 0;
  for (char c : text) {
    const size_t digit = std::string_view("0123456789ABCDEFabcdef").find(c);
    if (digit == std::string_view::npos) return false;
    v = v << 4 | uint32_t(digit < 16 ? digit : digit - 6);
  }
  out = v;
  return true;
}

bool parse_word(std::string_view word, Options& o) {
  int64_t v = 0;
  const auto after = [&](std::string_view name) {
    if (word.substr(0, name.size()) != name) return false;
    word.remove_prefix(name.size());
    return true;
  };
  if (word == "front" || word == "back") {
    o.front = word == "front";
    return true;
  }
  if (o.kind != Options::Kind::kPattern) return false;
  if (word == "deny") return o.deny = true;
  if (after("fps=")) return number(word, 1, 60, v) && (o.fps = int32_t(v));
  if (after("busy=")) return number(word, 1, INT32_MAX, v) && (o.busy = int32_t(v));
  if (after("unplug=")) {
    if (!number(word, 0, INT32_MAX, v)) return false;
    o.unplug_ms = v;
    return true;
  }
  if (after("colors=")) {
    for (size_t i = 0; i < 4; ++i) {
      const size_t comma = word.find(',');
      if ((comma == word.npos) != (i == 3) || !color(word.substr(0, comma), o.colors[i])) return false;
      if (comma != word.npos) word.remove_prefix(comma + 1);
    }
    return true;
  }
  const size_t x = word.find('x');
  int64_t height = 0;
  if (x == word.npos || !number(word.substr(0, x), 176, 4096, v) || !number(word.substr(x + 1), 144, 4096, height)) return false;
  o.width = int32_t(v), o.height = int32_t(height);
  return v % 2 == 0 && height % 2 == 0;
}

// --- What the process knows of its camera -----------------------------------------------------------------

struct Device {
  std::mutex lock;
  Options options = parse_options(std::getenv("AA_HOST_CAMERA"));
  int sources = 0;
  int openings = 0;
  int64_t first_open = -1;

  bool unplugged() {  // with the lock
    return options.unplug_ms >= 0 && first_open >= 0 && clock::monotonic_nanos() - first_open >= options.unplug_ms * kMs;
  }
};

Device& device() {
  static auto* d = new Device();  // never destroyed: the threads use it
  return *d;
}

class Pattern final : public Source {
 public:
  explicit Pattern(const Options& o) : options_(o), start_(clock::monotonic_nanos()) {
    const size_t w = size_t(o.width), h = size_t(o.height), side = h / 4;
    std::vector<uint32_t> rgba(w * h);
    for (size_t y = 0; y < h; ++y) {
      for (size_t x = 0; x < w; ++x) {
        const bool middle = x >= (w - side) / 2 && x < (w + side) / 2 && y >= (h - side) / 2 && y < (h + side) / 2;
        const uint32_t c = middle ? 0xFFFFFF : o.colors[(y >= h / 2 ? 2 : 0) + (x >= w / 2 ? 1 : 0)];
        rgba[y * w + x] = 0xFF000000u | (c & 0xFF) << 16 | (c & 0xFF00) | (c >> 16 & 0xFF);
      }
    }
    picture_.resize(w * h * 3 / 2);
    rgba_to_nv12(rgba.data(), o.width, o.height, {kBt601, kLimited, kSdr}, picture_.data());
  }

  Status read(Frame& frame, const std::function<bool()>& wanted) override {
    // The next of its times, those missed skipped.
    const int64_t period = 1'000'000'000 / options_.fps;
    shown_ = std::max(shown_ + 1, (clock::monotonic_nanos() - start_) / period);
    const int64_t when = start_ + shown_ * period;
    for (;;) {
      if (!wanted()) return Status::kWaiting;
      const int64_t left = when - clock::monotonic_nanos();
      if (left <= 0) break;
      const int64_t nap = std::min(left, 20 * kMs);
      if (!clock::precise_sleep(nap)) std::this_thread::sleep_for(std::chrono::nanoseconds(nap));
    }
    {
      std::lock_guard<std::mutex> guard(device().lock);
      if (device().unplugged()) return Status::kAbsent;
    }
    frame.width = options_.width, frame.height = options_.height;
    frame.nv12 = picture_;
    frame.colors = {kBt601, kLimited, kSdr};
    frame.when = when;
    return Status::kOk;
  }

 private:
  const Options options_;
  const int64_t start_;
  int64_t shown_ = -1;
  std::vector<uint8_t> picture_;
};

std::unique_ptr<Source> open_source(const std::function<bool()>& wanted, Status& status) {
  Options o;
  {
    std::lock_guard<std::mutex> guard(device().lock);
    o = device().options;
    if (o.kind == Options::Kind::kPattern) {
      const int nth = device().openings++;
      if (device().unplugged()) return status = Status::kAbsent, nullptr;
      if (o.deny) return status = Status::kDenied, nullptr;
      if (nth < o.busy) return status = Status::kBusy, nullptr;
      if (device().first_open < 0) device().first_open = clock::monotonic_nanos();
    }
  }
  switch (o.kind) {
    case Options::Kind::kPattern:
      status = Status::kOk;
      return std::make_unique<Pattern>(o);
    case Options::Kind::kWebcam:
      return open_webcam(o.width, o.height, o.fps, wanted, status);
    default:
      status = Status::kAbsent;
      return nullptr;
  }
}

}  // namespace

Options parse_options(const char* text) {
  Options o;
  if (!text || !*text) return o;
  Options none;
  none.kind = Options::Kind::kNone;
  std::istringstream words(text);
  std::string word;
  if (!(words >> word)) return none;
  if (word == "pattern") {
    o.kind = Options::Kind::kPattern;
    o.front = false;
  } else if (word != "webcam") {
    return none;
  }
  while (words >> word) {
    if (!parse_word(word, o)) return none;
  }
  return o;
}

const Options& options() { return device().options; }

void configure(const Options& options) {
  std::lock_guard<std::mutex> guard(device().lock);
  device().options = options;
  device().openings = 0;
  device().first_open = -1;
}

bool present() {
  {
    std::lock_guard<std::mutex> guard(device().lock);
    if (device().options.kind == Options::Kind::kNone) return false;
    if (device().options.kind == Options::Kind::kPattern) return !device().unplugged();
  }
  return webcam_present();
}

void gone() {
  {
    std::lock_guard<std::mutex> guard(device().lock);
    if (device().options.unplug_ms >= 0) device().first_open = clock::monotonic_nanos() - device().options.unplug_ms * kMs - 1;
  }
  forget_webcam_present();
}

int open_sources() {
  std::lock_guard<std::mutex> guard(device().lock);
  return device().sources;
}

// --- Capture ----------------------------------------------------------------------------------------------

struct Capture::State {
  std::mutex lock;
  std::condition_variable changed;
  bool wanted = true;
  Status status = Status::kWaiting;  // kWaiting, then a failure for good
  std::shared_ptr<const Frame> last;

  void fail(Status s) {
    {
      std::lock_guard<std::mutex> guard(lock);
      status = s;
    }
    changed.notify_all();
  }

  void run() {
    const auto still = [this] {
      std::lock_guard<std::mutex> guard(lock);
      return wanted;
    };
    Status s = Status::kFailed;
    try {
      std::unique_ptr<Source> source = open_source(still, s);
      uint64_t count = 0;
      while (source && still()) {
        auto frame = std::make_shared<Frame>();
        s = source->read(*frame, still);
        if (s == Status::kWaiting) continue;
        if (s != Status::kOk) break;
        frame->number = ++count;
        {
          std::lock_guard<std::mutex> guard(lock);
          if (!wanted) break;
          last = std::move(frame);
        }
        changed.notify_all();
      }
    } catch (const std::exception&) {  // no memory
      s = Status::kFailed;
    }
    // Closed by now: whoever hears of the failure may open it again.
    {
      std::lock_guard<std::mutex> guard(device().lock);
      --device().sources;
    }
    fail(s == Status::kOk || s == Status::kWaiting ? Status::kFailed : s);
  }
};

Capture::Capture() : state_(std::make_shared<State>()) {
  {
    // The one before may still be closing.
    std::lock_guard<std::mutex> guard(device().lock);
    ++device().sources;
  }
  try {
    std::thread([state = state_] {
      // One source at a time: a webcam opened twice is busy with ourselves.
      static auto& turn = *new std::timed_mutex();  // never destroyed
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      std::unique_lock<std::timed_mutex> mine(turn, std::defer_lock);
      if (!mine.try_lock_until(until)) {
        {
          std::lock_guard<std::mutex> guard(device().lock);
          --device().sources;
        }
        state->fail(Status::kBusy);
        return;
      }
      state->run();
    }).detach();
  } catch (...) {
    std::lock_guard<std::mutex> guard(device().lock);
    --device().sources;
    throw;
  }
}

Capture::~Capture() { stop(); }

void Capture::stop() {
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    state_->wanted = false;
    state_->last.reset();
  }
  state_->changed.notify_all();
}

Status Capture::next(uint64_t after, int ms, std::shared_ptr<const Frame>& frame) {
  std::unique_lock<std::mutex> guard(state_->lock);
  const auto fresh = [&] { return state_->last && state_->last->number > after; };
  state_->changed.wait_for(guard, std::chrono::milliseconds(ms),
                           [&] { return !state_->wanted || state_->status != Status::kWaiting || fresh(); });
  if (!state_->wanted) return Status::kWaiting;
  if (fresh()) {
    frame = state_->last;
    return Status::kOk;
  }
  return state_->status;
}

// --- Conversions ------------------------------------------------------------------------------------------

bool to_nv12(PixelFormat format, const uint8_t* data, size_t bytes, int64_t stride, int32_t width, int32_t height,
             const VideoColors& colors, std::vector<uint8_t>& out) {
  constexpr int32_t kMost = 16384;
  if (!data || width < 2 || height < 2 || width > kMost || height > kMost || width % 2 || height % 2) return false;
  const size_t w = size_t(width), h = size_t(height);
  const bool planar = format == PixelFormat::kNv12 || format == PixelFormat::kI420 || format == PixelFormat::kYv12;
  const size_t row = format == PixelFormat::kRgb32 ? w * 4 : format == PixelFormat::kRgb24 ? w * 3 : planar ? w : w * 2;
  if (stride < -(int64_t(1) << 20) || stride > int64_t(1) << 20) return false;
  const size_t step = size_t(stride < 0 ? -stride : stride);
  // Only RGB has pictures from the bottom up; the chroma of the three-plane formats has rows of half the stride.
  const bool rgb = format == PixelFormat::kRgb24 || format == PixelFormat::kRgb32;
  if (step < row || (stride < 0 && !rgb) || (planar && step % 2 && format != PixelFormat::kNv12)) return false;
  // The last row of a plane need not be padded.
  const size_t luma = step * h;
  const size_t needed = format == PixelFormat::kNv12 ? luma + step * (h / 2 - 1) + w
                        : planar                     ? luma + step / 2 * (h - 1) + w / 2
                                                     : step * (h - 1) + row;
  if (bytes < needed) return false;
  out.resize(w * h * 3 / 2);
  uint8_t* y_out = out.data();
  uint8_t* uv_out = y_out + w * h;
  if (planar) {
    for (size_t y = 0; y < h; ++y) std::memcpy(y_out + y * w, data + y * step, w);
    const uint8_t* chroma = data + luma;
    if (format == PixelFormat::kNv12) {
      for (size_t y = 0; y < h / 2; ++y) std::memcpy(uv_out + y * w, chroma + y * step, w);
      return true;
    }
    const uint8_t* first = chroma;
    const uint8_t* second = chroma + step / 2 * (h / 2);
    if (format == PixelFormat::kYv12) std::swap(first, second);
    for (size_t y = 0; y < h / 2; ++y) {
      for (size_t x = 0; x < w / 2; ++x) {
        uv_out[y * w + 2 * x] = first[y * (step / 2) + x];
        uv_out[y * w + 2 * x + 1] = second[y * (step / 2) + x];
      }
    }
    return true;
  }
  if (!rgb) {
    const size_t l = format == PixelFormat::kYuy2 ? 0 : 1, c = 1 - l;
    for (size_t y = 0; y < h; ++y) {
      const uint8_t* in = data + y * step;
      for (size_t x = 0; x < w; ++x) y_out[y * w + x] = in[2 * x + l];
      if (y % 2) continue;
      const uint8_t* below = in + step;
      for (size_t x = 0; x < w; ++x) uv_out[y / 2 * w + x] = uint8_t((in[2 * x + c] + below[2 * x + c] + 1) / 2);
    }
    return true;
  }
  // B, G, R in memory.
  const size_t size = format == PixelFormat::kRgb32 ? 4 : 3;
  std::vector<uint32_t> rgba(w * h);
  for (size_t y = 0; y < h; ++y) {
    const uint8_t* in = data + (stride < 0 ? h - 1 - y : y) * step;
    for (size_t x = 0; x < w; ++x, in += size) {
      rgba[y * w + x] = 0xFF000000u | uint32_t(in[0]) << 16 | uint32_t(in[1]) << 8 | in[2];
    }
  }
  rgba_to_nv12(rgba.data(), width, height, colors, out.data());
  return true;
}

#ifndef _WIN32
std::unique_ptr<Source> open_webcam(int32_t, int32_t, int32_t, const std::function<bool()>&, Status& status) {
  status = Status::kAbsent;
  return nullptr;
}
bool webcam_present() { return false; }
void forget_webcam_present() {}
#endif

}  // namespace aa::bridge::camera
