// What the two directions of a stream of libaaudio share: see aaudio_stream.h.
#include "framework-bridge/aaudio_stream.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace aa::bridge::aaudio {

audio::Format format_of(int32_t format) {
  switch (format) {
    case kI16: return audio::Format::kPcm16;
    case kI24Packed: return audio::Format::kPcm24;
    case kI32: return audio::Format::kPcm32;
    default: return audio::Format::kFloat;
  }
}

// AudioStreamBuilder::build.
Result Stream::open(const Parameters& request, Stream** out) {
  if (const Result result = request.validate(); result != kOk) return result;
  if (request.performance == kPowerSavingOffloaded) return kErrorIllegalArgument;  // no offload on this output
  if (request.format > kI32) {
    log_error("[AnyAndroid] openStream: format %d needs a direct output, there is none", request.format);
    return kErrorIllegalArgument;
  }
  Result error = kErrorInternal;
  const std::shared_ptr<Stream> s = request.direction == kInput ? open_input(request, error) : open_output(request, error);
  if (!s) return error;
  s->state = kOpen;
  s->self = s;
  *out = s.get();
  return kOk;
}

// AudioStream::open.
Stream::Stream(const Parameters& request) : p(request) {
  // PRIVACY_SENSITIVE_DEFAULT: for the camcorder and the voice communication presets.
  privacy_sensitive = p.privacy < 0 ? p.preset == 5 || p.preset == 7 : p.privacy != 0;
  p.device_id = kUnspecified;
  p.sharing = kShared;
  if (p.usage == kUnspecified) p.usage = 1;                    // MEDIA
  if (p.content == kUnspecified) p.content = 2;                // MUSIC
  if (p.spatialization == kUnspecified) p.spatialization = 1;  // AUTO
  if (p.preset == kUnspecified) p.preset = 6;                  // VOICE_RECOGNITION
  if (p.capture == kUnspecified) p.capture = 1;                // BY_ALL
  if (p.format == kUnspecifiedFormat) p.format = kFloat;
  if (p.sample_rate == kUnspecified) p.sample_rate = int32_t(audio::kOutputSampleRate);
  if (p.channel_mask == kUnspecified) p.set_channel_mask(kStereoMask);
  frame_size = audio::bytes_per_sample(format_of(p.format)) * size_t(p.channels);
}

bool Stream::in_callback() const { return callback_thread == GetCurrentThreadId(); }

void Stream::set_state(int32_t to) {
  {
    std::lock_guard<std::mutex> guard(changed_lock);
    const int32_t from = state;
    if (from == to || from == kClosed || (from == kClosing && to != kClosed)) return;
    state = to;
  }
  changed.notify_all();
}

void Stream::become(int32_t from, int32_t to) {
  {
    std::lock_guard<std::mutex> guard(changed_lock);
    if (!state.compare_exchange_strong(from, to)) return;
  }
  changed.notify_all();
}

Result Stream::start() {
  if (in_callback()) {
    log_error("%s cannot be called from a callback!", "requestStart");
    return kErrorInvalidState;
  }
  std::lock_guard<std::mutex> guard(lock);
  if (disconnected) return kErrorInvalidState;
  switch (state) {
    case kOpen:
    case kPausing:
    case kPaused:
    case kStopping:
    case kStopped:
    case kFlushing:
    case kFlushed:
      return do_start();
    default:
      return kErrorInvalidState;
  }
}

Result Stream::pause() {
  if (!can_pause()) return kErrorUnimplemented;
  if (in_callback()) {
    log_error("%s cannot be called from a callback!", "requestPause");
    return kErrorInvalidState;
  }
  std::lock_guard<std::mutex> guard(lock);
  switch (state) {
    case kStarting:
    case kStarted:
      return do_pause();
    case kOpen:
    case kStopped:
    case kFlushed:
      set_state(kPaused);
      return kOk;
    case kPausing:
    case kPaused:
      return kOk;
    default:
      return kErrorInvalidState;
  }
}

Result Stream::flush() {
  if (!can_pause()) {
    log_error("flush not supported for this stream");
    return kErrorUnimplemented;
  }
  if (in_callback()) {
    log_error("stream cannot be flushed from a callback!");
    return kErrorInvalidState;
  }
  std::lock_guard<std::mutex> guard(lock);
  if (state != kOpen && state != kPaused && state != kStopped && state != kFlushed) {
    log_error("can only flush stream when PAUSED, OPEN or STOPPED, state = %s", text_of_state(state));
    return kErrorInvalidState;
  }
  return do_flush();
}

Result Stream::stop() {
  if (in_callback()) {
    log_error("stream cannot be stopped by calling from a callback!");
    return kErrorInvalidState;
  }
  std::lock_guard<std::mutex> guard(lock);
  return stop_locked();
}

Result Stream::stop_locked() {
  switch (state) {
    case kStarting:
    case kStarted:
      return do_stop();
    case kOpen:
    case kPaused:
    case kFlushed:
      set_state(kStopped);
      return kOk;
    case kStopping:
    case kStopped:
      return kOk;
    default:
      return kErrorInvalidState;
  }
}

void Stream::stop_from_callback() {
  std::lock_guard<std::mutex> guard(lock);
  stop_locked();
  callbacks_enabled = false;
}

Result Stream::release() {
  if (in_callback()) {
    log_error("%s cannot be called from a callback!", "release");
    return kErrorInvalidState;
  }
  std::lock_guard<std::mutex> guard(lock);
  set_state(kClosing);
  return kOk;
}

Result Stream::close() {
  if (const Result result = release(); result != kOk) return result;
  // Without the lock: a callback that is running may need it to stop the stream.
  const std::shared_ptr<Stream> keep = shared_from_this();
  do_close();
  std::lock_guard<std::mutex> guard(lock);
  set_state(kClosed);
  self.reset();
  return kOk;
}

void Stream::update_state() {
  if (!callback_active()) advance_state();
}

Result Stream::wait_for_change(int32_t from, int32_t* next, int64_t timeout_ns) {
  const std::shared_ptr<Stream> keep = shared_from_this();
  constexpr int64_t kSlice = 20000000;
  update_state();
  int32_t now = shown_state();
  while (now == from && timeout_ns > 0) {
    const int64_t slice = std::min(kSlice, timeout_ns);
    {
      std::unique_lock<std::mutex> guard(changed_lock);
      changed.wait_for(guard, std::chrono::nanoseconds(slice), [&] { return shown_state() != from; });
    }
    timeout_ns -= slice;
    update_state();
    now = shown_state();
  }
  if (next) *next = now;
  return now == from ? kErrorTimeout : kOk;
}

// AudioStreamLegacy::forceDisconnect.
void Stream::disconnect(bool tell) {
  {
    std::lock_guard<std::mutex> guard(changed_lock);
    if (disconnected || state == kClosing || state == kClosed) return;
    disconnected = true;
  }
  changed.notify_all();
  callbacks_enabled = false;
  if (!tell || !p.error_callback) return;
  callback_thread = GetCurrentThreadId();
  p.error_callback(this, p.error_context, kErrorDisconnected);
  callback_thread = 0;
}

int32_t Stream::call(void* data, int32_t frames, FrameCounter& count) {
  callback_thread = GetCurrentThreadId();
  int32_t result;
  if (p.partial_callback) {
    result = p.partial_callback(this, p.data_context, data, frames);
    if (result > frames) {
      log_error("client returned wrong frames processed=%d, provided=%d", result, frames);
      result = -1;
    }
  } else {
    result = p.data_callback(this, p.data_context, data, frames) == 0 /* CONTINUE */ ? frames : -1;
  }
  callback_thread = 0;
  if (result > 0) {
    std::lock_guard<std::mutex> guard(counters);
    count.add(result);
  }
  return result;
}

}  // namespace aa::bridge::aaudio
