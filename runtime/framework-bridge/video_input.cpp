#include "framework-bridge/video_input.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "common/clock.h"
#include "common/log.h"

namespace aa::bridge {

namespace {

// The images a producer may have ahead of the encoder: GraphicBufferSource's queue has as many as its producer
// dequeues, 3 or more.
constexpr size_t kQueued = 4;
constexpr int kRepeats = 10;               // kRepeatLastFrameCount
constexpr int64_t kMaxJitterUs = 2000;     // FrameDropper

struct ToYuv {
  int32_t yr, yg, yb, ur, ug, ub, vr, vg, vb, luma_offset;
};

// R'G'B' to Y'CbCr, 16 bits of fraction.
ToYuv to_yuv(const VideoColors& colors) {
  double kr = 0.299, kb = 0.114;
  if (colors.standard == 1) kr = 0.2126, kb = 0.0722;
  if (colors.standard == 6) kr = 0.2627, kb = 0.0593;
  const double kg = 1 - kr - kb;
  const bool full = colors.range == 1;
  const double luma = full ? 1.0 : 219.0 / 255, chroma = full ? 1.0 : 224.0 / 255;
  const auto fixed = [](double v) { return int32_t(std::lround(v * 65536)); };
  const double cb = chroma / (2 * (1 - kb)), cr = chroma / (2 * (1 - kr));
  return {fixed(luma * kr), fixed(luma * kg), fixed(luma * kb), fixed(-cb * kr), fixed(-cb * kg), fixed(cb * (1 - kb)),
          fixed(cr * (1 - kr)), fixed(-cr * kg), fixed(-cr * kb), full ? 0 : 16};
}

uint8_t clamped(int32_t v) { return uint8_t(std::clamp(v, 0, 255)); }

}  // namespace

void rgba_to_nv12(const uint32_t* rgba, int32_t width, int32_t height, const VideoColors& colors, uint8_t* out) {
  const ToYuv c = to_yuv(colors);
  const size_t w = size_t(width), h = size_t(height);
  uint8_t* uv = out + w * h;
  const int32_t half = (c.luma_offset << 16) + 32768;
  for (size_t y = 0; y < h; ++y) {
    const uint32_t* row = rgba + y * w;
    uint8_t* to = out + y * w;
    for (size_t x = 0; x < w; ++x) {
      const uint32_t p = row[x];
      to[x] = clamped((c.yr * int32_t(p & 255) + c.yg * int32_t((p >> 8) & 255) + c.yb * int32_t((p >> 16) & 255) + half) >> 16);
    }
  }
  // Each chroma sample is that of the four pixels around it.
  constexpr int32_t kMiddle = (128 << 18) + (1 << 17);
  for (size_t y = 0; y + 1 < h; y += 2) {
    const uint32_t *a = rgba + y * w, *b = a + w;
    for (size_t x = 0; x + 1 < w; x += 2) {
      const auto sum = [&](int shift) {
        return int32_t(((a[x] >> shift) & 255) + ((a[x + 1] >> shift) & 255) + ((b[x] >> shift) & 255) + ((b[x + 1] >> shift) & 255));
      };
      const int32_t r = sum(0), g = sum(8), bl = sum(16);
      uv[y / 2 * w + x] = clamped((c.ur * r + c.ug * g + c.ub * bl + kMiddle) >> 18);
      uv[y / 2 * w + x + 1] = clamped((c.vr * r + c.vg * g + c.vb * bl + kMiddle) >> 18);
    }
  }
}

struct VideoInput::State {
  struct Action {
    bool suspend;
    int64_t since_us;
  };

  std::mutex lock;
  std::condition_variable changed;
  Options options;
  std::deque<QueuedImage> images;
  std::deque<Action> actions;
  std::shared_ptr<Sink> sink;  // null: no encoder runs
  uint64_t run = 0;            // changes with the sink
  bool closed = false, quit = false;
  bool suspended = false;
  bool end_expected = false, end_wanted = false, ended = false;
  int64_t time_offset_us = 0, skip_before_us = -1;
  // GraphicBufferSource's times: of the picture before, of the first one and of its capture.
  int64_t previous_us = -1, previous_capture_us = -1, base_us = 0, base_capture_us = 0;
  int64_t next_wanted_us = -1;  // FrameDropper
  // The last picture, given again while no other comes.
  std::vector<uint8_t> latest;
  int64_t latest_us = 0;
  int repeats = 0;
  std::chrono::steady_clock::time_point repeat_at;

  void restart() {
    end_expected = end_wanted = ended = false;
    previous_us = previous_capture_us = next_wanted_us = -1;
    latest.clear();
    repeats = 0;
  }

  // The rest is with the lock.

  // The suspensions that are due at an image of this time (fillCodecBuffer_l); whether it is to be left out.
  bool skipped(int64_t time_us) {
    while (!actions.empty() && actions.front().since_us <= time_us) {
      suspended = actions.front().suspend;
      actions.pop_front();
    }
    return suspended || (skip_before_us >= 0 && time_us < skip_before_us);
  }

  // calculateCodecTimestamp_l; nothing for an image that goes back in time.
  std::optional<int64_t> encoder_time(int64_t time_us) {
    time_us += time_offset_us;
    const double fps = double(options.frame_rate), capture = double(options.capture_fps);
    if (capture > 0 && fps > 0 && (fps > 2 * capture || capture > 2 * fps)) {
      if (previous_capture_us < 0) {
        previous_capture_us = base_capture_us = time_us;
        previous_us = base_us = std::llround(double(time_us) * capture / fps);
      } else {
        if (time_us <= previous_capture_us) return std::nullopt;
        previous_capture_us = time_us;
        previous_us = base_us + std::llround(double(time_us - base_capture_us) * (capture / fps));
      }
      return previous_us;
    }
    if (time_us <= previous_us) return std::nullopt;
    previous_us = time_us;
    return time_us;
  }

  // FrameDropper::shouldDrop.
  bool too_soon(int64_t time_us) {
    if (!(options.max_fps > 0)) return false;
    const auto interval = std::max<int64_t>(1, int64_t(1000000.0f / options.max_fps));
    if (next_wanted_us < 0) {
      next_wanted_us = time_us + interval;
      return false;
    }
    if (time_us < next_wanted_us - kMaxJitterUs) return true;
    next_wanted_us += ((time_us - next_wanted_us + kMaxJitterUs) / interval + 1) * interval;
    return false;
  }

  std::vector<uint8_t> convert(const QueuedImage& image, const Options& how) const {
    const size_t pixels = size_t(how.width) * size_t(how.height);
    if (!image.pixels || image.width <= 0 || image.height <= 0 || how.width <= 0 || how.height <= 0 ||
        image.pixels->data.size() < size_t(image.width) * size_t(image.height)) {
      return {};
    }
    std::vector<uint8_t> out(pixels * 3 / 2);
    const uint32_t* from = image.pixels->data.data();
    std::vector<uint32_t> fitted;
    if (image.width != how.width || image.height != how.height) {
      fitted.resize(pixels);
      fit_picture(from, image.width, image.height, 0, false, fitted.data(), how.width, how.height);
      from = fitted.data();
    }
    rgba_to_nv12(from, how.width, how.height, how.colors, out.data());
    return out;
  }

  void work() {
    std::unique_lock<std::mutex> guard(lock);
    for (;;) {
      const auto ready = [&] { return quit || (sink && !ended && (!images.empty() || end_wanted)); };
      if (sink && repeats > 0 && !latest.empty() && !suspended && !ended) {
        if (!changed.wait_until(guard, repeat_at, ready)) {
          if (!sink || latest.empty() || suspended) continue;
          // repeatLatestBuffer_l
          latest_us += options.repeat_after_us;
          --repeats;
          repeat_at += std::chrono::microseconds(options.repeat_after_us);
          if (latest_us + time_offset_us > previous_us) {
            previous_us = latest_us + time_offset_us;
            give(guard, latest, previous_us, false);
          }
          continue;
        }
      } else {
        changed.wait(guard, [&] { return ready() || (sink && repeats > 0 && !latest.empty() && !suspended && !ended); });
      }
      if (quit) return;
      if (!sink || ended) continue;
      if (images.empty()) {
        if (!end_wanted) continue;
        ended = true;
        latest.clear();
        give(guard, {}, 0, true);  // ComponentWrapper::submitEos: without a time
        continue;
      }
      QueuedImage image = std::move(images.front());
      images.pop_front();
      changed.notify_all();
      int64_t time_us = image.timestamp / 1000;
      bool keep = !skipped(time_us);
      if (keep && skip_before_us > 0) time_us -= skip_before_us;
      keep = keep && !too_soon(time_us);
      std::optional<int64_t> encoded_us;
      if (keep) encoded_us = encoder_time(time_us);
      if (!encoded_us) {
        guard.unlock();
        image = {};  // the lent buffer's owner is told, without the lock
        guard.lock();
        continue;
      }
      const Options how = options;
      const uint64_t mine = run;
      guard.unlock();
      std::vector<uint8_t> picture = convert(image, how);
      image = {};
      guard.lock();
      if (mine != run || picture.empty()) continue;
      if (how.repeat_after_us > 0) {
        latest = picture;
        latest_us = time_us;
        repeats = kRepeats;
        repeat_at = std::chrono::steady_clock::now() + std::chrono::microseconds(how.repeat_after_us);
      }
      give(guard, std::move(picture), *encoded_us, false);
    }
  }

  void give(std::unique_lock<std::mutex>& guard, std::vector<uint8_t> picture, int64_t time_us, bool end) {
    const std::shared_ptr<Sink> to = sink;
    guard.unlock();
    try {
      (*to)(std::move(picture), time_us, end);
    } catch (...) {  // the end of the runtime, or a Java callback's exception: no caller to give it to
    }
    guard.lock();
  }
};

VideoInput::VideoInput(std::shared_ptr<State> state) : state_(std::move(state)) {}

std::shared_ptr<VideoInput> VideoInput::create() {
  auto state = std::make_shared<State>();
  std::shared_ptr<VideoInput> input(new VideoInput(state));
  std::thread([state] { state->work(); }).detach();
  return input;
}

VideoInput::~VideoInput() {
  close();
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    state_->quit = true;
  }
  state_->changed.notify_all();
}

void VideoInput::configure(const Options& options) {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->options = options;
  state_->suspended = options.suspended;
  state_->actions.clear();
  state_->time_offset_us = 0;
  state_->skip_before_us = -1;
  state_->restart();
}

void VideoInput::start(Sink sink) {
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    state_->sink = std::make_shared<Sink>(std::move(sink));
    ++state_->run;
  }
  state_->changed.notify_all();
}

void VideoInput::stop() {
  std::deque<QueuedImage> gone;  // let go without the lock
  std::shared_ptr<Sink> sink;
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    sink = std::move(state_->sink);
    state_->sink = nullptr;
    ++state_->run;
    gone.swap(state_->images);
    state_->restart();
  }
  state_->changed.notify_all();
}

void VideoInput::close() {
  stop();
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    state_->closed = true;
  }
  state_->changed.notify_all();
}

void VideoInput::expect_end() {
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    state_->end_expected = true;
  }
  state_->changed.notify_all();
}

bool VideoInput::signal_end() {
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    if (state_->end_wanted) return false;
    state_->end_wanted = true;
  }
  state_->changed.notify_all();
  return true;
}

void VideoInput::suspend(bool suspended, int64_t since_us) {
  std::deque<QueuedImage> gone;
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    if (since_us >= 0) {
      // setSuspend refuses a time to come, and one before the last action's.
      if (since_us > clock::monotonic_nanos() / 1000 || (!state_->actions.empty() && since_us < state_->actions.back().since_us)) return;
      state_->actions.push_back({suspended, since_us});
      return;
    }
    state_->suspended = suspended;
    if (suspended) gone.swap(state_->images);
  }
  state_->changed.notify_all();
}

void VideoInput::set_time_offset(int64_t offset_us) {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->time_offset_us = offset_us;
}

void VideoInput::skip_frames_before(int64_t time_us) {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->skip_before_us = time_us > 0 ? time_us : -1;
}

bool VideoInput::default_size(int32_t& width, int32_t& height) {
  std::lock_guard<std::mutex> guard(state_->lock);
  // A buffer queue's own default, before an encoder has given its size.
  width = std::max(state_->options.width, 1), height = std::max(state_->options.height, 1);
  return !state_->closed;
}

std::function<void(rt::Runtime&)> VideoInput::queue_image(QueuedImage image) {
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    // areWeDiscardingAvailableBuffers_l: closed, or after the end of the stream.
    if (state_->closed || state_->end_wanted || !image.pixels) return nullptr;
    state_->images.push_back(std::move(image));
  }
  state_->changed.notify_all();
  return nullptr;
}

bool VideoInput::has_room(int64_t nanos) {
  std::unique_lock<std::mutex> guard(state_->lock);
  return state_->changed.wait_for(guard, std::chrono::nanoseconds(nanos),
                                  [&] { return state_->closed || state_->end_expected || state_->images.size() < kQueued; });
}

VideoInput::Options video_input_options(const media::EncoderConfig& config, const media::EncoderRequest& request) {
  VideoInput::Options o;
  o.width = config.width, o.height = config.height;
  o.colors = with_default_colors({config.color_standard, config.color_range, config.color_transfer}, config.width, config.height);
  o.repeat_after_us = int64_t(std::clamp(request.number("repeat-previous-frame-after"), 0.0, 1e12));
  o.max_fps = float(request.number("max-fps-to-encoder"));
  o.capture_fps = float(request.number("capture-rate"));
  o.frame_rate = config.frame_rate;
  o.suspended = request.int32("create-input-buffers-suspended") != 0;
  return o;
}

void set_encoder_parameters(media::Encoder& encoder, VideoInput* input, const media::EncoderRequest& request) {
  if (request.has("video-bitrate")) encoder.set_bitrate(request.int32("video-bitrate"));
  if (request.has("request-sync")) encoder.request_key_frame();
  if (!input) return;
  const auto micros = [&](const char* key) { return int64_t(std::clamp(request.number(key, -1), -9e15, 9e15)); };
  if (request.has("time-offset-us")) input->set_time_offset(micros("time-offset-us"));
  if (request.has("skip-frames-before")) input->skip_frames_before(micros("skip-frames-before"));
  if (request.has("drop-input-frames")) input->suspend(request.int32("drop-input-frames") != 0, micros("drop-start-time-us"));
}

}  // namespace aa::bridge
