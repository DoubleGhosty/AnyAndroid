// A stream of libaaudio: see aaudio_stream.h.
#include "framework-bridge/aaudio_stream.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>
#include <utility>

#include "framework-bridge/audio_flinger.h"

namespace aa::bridge::aaudio {

namespace {

// What AudioFlinger would not find room for in the client's heap.
constexpr int64_t kMaxBufferBytes = 32 << 20;

audio::Format format_of(int32_t format) {
  switch (format) {
    case kI16: return audio::Format::kPcm16;
    case kI24Packed: return audio::Format::kPcm24;
    case kI32: return audio::Format::kPcm32;
    default: return audio::Format::kFloat;
  }
}

}  // namespace

// AudioStreamBuilder::build, AudioStream::open and AudioStreamTrack::open.
Result Stream::open(const Parameters& request, Stream** out) {
  if (const Result result = request.validate(); result != kOk) return result;
  if (request.direction == kInput) {
    log_error("[AnyAndroid] openStream: recording is not implemented; refused as without the RECORD_AUDIO permission");
    return kErrorInternal;  // what a PERMISSION_DENIED of AudioRecord becomes
  }
  if (request.performance == kPowerSavingOffloaded) return kErrorIllegalArgument;  // no offload on this output
  if (request.format > kI32) {
    log_error("[AnyAndroid] openStream: format %d needs a direct output, there is none", request.format);
    return kErrorIllegalArgument;
  }

  auto s = std::make_shared<Stream>();
  Parameters& p = s->p = request;
  // PRIVACY_SENSITIVE_DEFAULT: for the camcorder and the voice communication presets.
  s->privacy_sensitive = p.privacy < 0 ? p.preset == 5 || p.preset == 7 : p.privacy != 0;
  p.device_id = kUnspecified;  // as AudioTrack.getRoutedDevices here: no list of devices
  p.sharing = kShared;
  if (p.usage == kUnspecified) p.usage = 1;                    // MEDIA
  if (p.content == kUnspecified) p.content = 2;                // MUSIC
  if (p.spatialization == kUnspecified) p.spatialization = 1;  // AUTO
  if (p.preset == kUnspecified) p.preset = 6;                  // VOICE_RECOGNITION
  if (p.capture == kUnspecified) p.capture = 1;                // BY_ALL
  if (p.format == kUnspecifiedFormat) p.format = kFloat;
  if (p.sample_rate == kUnspecified) p.sample_rate = int32_t(audio::kOutputSampleRate);
  if (p.channel_mask == kUnspecified) p.set_channel_mask(kStereoMask);

  // AUDIO_OUTPUT_FLAG_FAST: a callback, at the output's rate, mono or stereo. No output has a deep buffer.
  const bool fast = p.performance == kLowLatency && p.has_callback() && p.sample_rate == int32_t(audio::kOutputSampleRate) && p.channels <= 2;
  p.performance = fast ? kLowLatency : kPerformanceNone;

  audio::TrackParams params;
  params.sample_rate = uint32_t(p.sample_rate);
  params.channels = uint32_t(p.channels);
  params.format = format_of(p.format);
  // One or two channels without a place are mono or stereo (AAudio_getChannelMaskForOpen).
  if (!(p.channel_mask & kChannelIndexBit) || p.channels > 2) params.channel_mask = p.channel_mask;
  s->frame_size = audio::bytes_per_sample(params.format) * params.channels;
  // A burst is a period of the output, in the stream's frames.
  s->burst = int32_t((uint64_t(audio::kPeriodFrames) * params.sample_rate + audio::kOutputSampleRate - 1) / audio::kOutputSampleRate);
  if (p.capacity == kUnspecified && fast) p.capacity = 8 * s->burst;
  p.capacity = std::max(p.capacity, (fast ? 2 : 4) * s->burst);
  if (p.capacity > kMaxBufferBytes / int64_t(s->frame_size)) {
    log_error("openStream: no memory for %d frames", p.capacity);
    return kErrorInternal;
  }
  params.frame_count = size_t(p.capacity);
  if (p.frames_per_callback != kUnspecified) s->block.resize(size_t(p.frames_per_callback) * s->frame_size);

  audio::ClientTrack::Callbacks callbacks;
  if (p.has_callback()) callbacks.more_data = [stream = s.get()](uint8_t* data, size_t size) { return stream->more_data(data, size); };
  s->track = audio::ClientTrack::create(params, size_t(s->burst), std::move(callbacks), s);
  if (!s->track) return kErrorInternal;
  s->state = kOpen;
  s->self = s;
  *out = s.get();
  return kOk;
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

Result Stream::start() {
  if (in_callback()) {
    log_error("%s cannot be called from a callback!", "requestStart");
    return kErrorInvalidState;
  }
  std::lock_guard<std::mutex> guard(lock);
  switch (state) {
    case kOpen:
    case kPausing:
    case kPaused:
    case kStopping:
    case kStopped:
    case kFlushing:
    case kFlushed:
      break;
    default:
      return kErrorInvalidState;
  }
  position_when_starting = track->position();
  callbacks_enabled = true;
  set_state(kStarting);
  track->start();
  return kOk;
}

Result Stream::pause() {
  if (in_callback()) {
    log_error("%s cannot be called from a callback!", "requestPause");
    return kErrorInvalidState;
  }
  std::lock_guard<std::mutex> guard(lock);
  switch (state) {
    case kStarting:
    case kStarted:
      break;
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
  set_state(kPausing);
  track->pause();
  callbacks_enabled = false;
  position_when_pausing = track->position();
  return kOk;
}

Result Stream::flush() {
  if (in_callback()) {
    log_error("stream cannot be flushed from a callback!");
    return kErrorInvalidState;
  }
  std::lock_guard<std::mutex> guard(lock);
  if (state != kOpen && state != kPaused && state != kStopped && state != kFlushed) {
    log_error("can only flush stream when PAUSED, OPEN or STOPPED, state = %s", text_of_state(state));
    return kErrorInvalidState;
  }
  set_state(kFlushing);
  {
    // What was written and not played counts as read.
    std::lock_guard<std::mutex> count(counters);
    read.catch_up(written.get());
    track->flush();
    read.restart();
    timestamped.restart();
  }
  std::lock_guard<std::mutex> blocks(block_lock);
  block_position = block_frames = 0;
  block_epoch++;
  return kOk;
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
      break;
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
  set_state(kStopping);
  {
    std::lock_guard<std::mutex> count(counters);
    read.catch_up(written.get());
    timestamped.catch_up(written.get());
    track->stop();
    read.restart();
    timestamped.restart();
  }
  callbacks_enabled = false;
  return kOk;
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
  track->destroy();
  std::lock_guard<std::mutex> guard(lock);
  set_state(kClosed);
  self.reset();
  return kOk;
}

// updateStateMachine: while the callback runs, its thread does it.
void Stream::update_state() {
  if (!callback_active()) advance_state();
}

// AudioStreamTrack::processCommands.
void Stream::advance_state() {
  // From what was seen: a request made meanwhile is not undone.
  const auto become = [this](int32_t from, int32_t to) {
    {
      std::lock_guard<std::mutex> guard(changed_lock);
      if (!state.compare_exchange_strong(from, to)) return;
    }
    changed.notify_all();
  };
  switch (state) {
    case kStarting:
      if (track->position() != position_when_starting) become(kStarting, kStarted);
      break;
    case kPausing:
      if (track->state() != audio::ClientTrack::State::kActive) {
        const uint32_t position = track->position();
        if (position == position_when_pausing) become(kPausing, kPaused);
        position_when_pausing = position;
      }
      break;
    case kFlushing:
      if (track->position() == 0) become(kFlushing, kFlushed);
      break;
    case kStopping:
      if (track->state() != audio::ClientTrack::State::kActive) become(kStopping, kStopped);
      break;
    default:
      break;
  }
}

Result Stream::wait_for_change(int32_t from, int32_t* next, int64_t timeout_ns) {
  const std::shared_ptr<Stream> keep = shared_from_this();
  constexpr int64_t kSlice = 20000000;
  update_state();
  int32_t now = state;
  while (now == from && timeout_ns > 0) {
    const int64_t slice = std::min(kSlice, timeout_ns);
    {
      std::unique_lock<std::mutex> guard(changed_lock);
      changed.wait_for(guard, std::chrono::nanoseconds(slice), [&] { return state != from; });
    }
    timeout_ns -= slice;
    update_state();
    now = state;
  }
  if (next) *next = now;
  return now == from ? kErrorTimeout : kOk;
}

int32_t Stream::write(const void* data, int32_t frames, int64_t timeout_ns) {
  if (frames > INT32_MAX / int32_t(frame_size)) return kErrorOutOfRange;
  if (p.has_callback()) return kErrorInvalidState;  // AudioTrack::write, of a track that asks for its data
  const std::shared_ptr<Stream> keep = shared_from_this();
  // As AudioTrack: a blocking write ends when all was taken or the track no longer plays, whatever the time.
  const size_t done = track->write(static_cast<const uint8_t*>(data), size_t(frames), timeout_ns > 0);
  {
    std::lock_guard<std::mutex> count(counters);
    written.add(int64_t(done));
  }
  update_state();
  return int32_t(done);
}

int32_t Stream::set_buffer_size(int32_t frames) {
  track->set_buffer_size(size_t(std::max(frames, burst)));
  return int32_t(track->buffer_size());
}

int64_t Stream::frames_written() {
  std::lock_guard<std::mutex> count(counters);
  return written.get();
}

int64_t Stream::frames_read() {
  std::lock_guard<std::mutex> count(counters);
  switch (state) {
    case kStarting:
    case kStarted:
    case kStopping:
    case kPausing:
    case kPaused:
      read.update(track->position());
      break;
    default:
      break;
  }
  return read.get();
}

Result Stream::timestamp(int64_t* position, int64_t* time_ns) {
  std::lock_guard<std::mutex> count(counters);
  uint32_t at = 0;
  int64_t when = 0;
  if (!track->timestamp(at, when)) return kErrorInvalidState;
  timestamped.update(at);
  if (timestamped.get() >= written.get()) return kErrorInvalidState;
  *position = timestamped.get();
  // The clocks of the shims do not stop: CLOCK_BOOTTIME is CLOCK_MONOTONIC.
  *time_ns = when;
  return kOk;
}

// AudioTrack::setPlaybackRate, its ranges read in the libraries of the Android 17 image.
Result Stream::set_playback(const PlaybackParameters& wanted) {
  if (wanted.fallback < 0 || wanted.fallback > 2 || wanted.stretch < 0 || wanted.stretch > 1) return kErrorIllegalArgument;
  const bool strict = wanted.fallback == 2;  // AAUDIO_FALLBACK_MODE_FAIL: what the stretcher does well
  const float least = strict ? 0.1f : 0.01f, most = strict ? 6.0f : 20.0f;
  const auto within = [](float v, float from, float to) { return v >= from && v <= to; };  // false for a NaN
  if (!within(wanted.speed, least, most) || !within(wanted.pitch, 0.25f, 4.0f)) return kErrorIllegalArgument;
  std::lock_guard<std::mutex> guard(lock);
  if (p.performance == kLowLatency) return kErrorInvalidState;  // INVALID_OPERATION on a fast track
  if (!within(wanted.speed / wanted.pitch, least, most)) return kErrorIllegalArgument;
  if (wanted.speed != wanted.pitch) {
    log_error("[AnyAndroid] setPlaybackParameters: speed %g with pitch %g needs a time stretch, not implemented", double(wanted.speed),
              double(wanted.pitch));
    return kErrorUnimplemented;
  }
  track->set_sample_rate(uint32_t(float(p.sample_rate) * wanted.pitch + 0.5f));
  playback = wanted;
  return kOk;
}

PlaybackParameters Stream::playback_parameters() {
  std::lock_guard<std::mutex> guard(lock);
  return playback;
}

// --- The data callback ----------------------------------------------------------------------------

// AudioStreamLegacy::onMoreData.
size_t Stream::more_data(uint8_t* data, size_t size) {
  if (!callbacks_enabled) return 0;
  const int32_t wanted = int32_t(size / frame_size);
  bool stopped = false;
  int32_t frames;
  if (block.empty()) {
    frames = call(data, wanted);
    stopped = frames < 0;
    frames = std::max(frames, 0);
  } else {
    frames = call_by_blocks(data, wanted, &stopped);
  }
  if (stopped) {
    std::lock_guard<std::mutex> guard(lock);
    stop_locked();
    callbacks_enabled = false;
  }
  advance_state();
  return size_t(frames) * frame_size;
}

// The frames the application gave; negative: it wants to stop.
int32_t Stream::call(uint8_t* data, int32_t frames) {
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
    std::lock_guard<std::mutex> count(counters);
    written.add(result);
  }
  return result;
}

// FixedBlockReader::processVariableBlock, in frames.
int32_t Stream::call_by_blocks(uint8_t* data, int32_t frames, bool* stopped) {
  const int32_t whole = p.frames_per_callback;
  int32_t done = 0;
  while (done < frames) {
    uint8_t* to = data + size_t(done) * frame_size;
    uint64_t epoch;
    {
      std::lock_guard<std::mutex> guard(block_lock);
      if (block_position < block_frames) {
        const int32_t n = std::min(frames - done, block_frames - block_position);
        std::memcpy(to, block.data() + size_t(block_position) * frame_size, size_t(n) * frame_size);
        block_position += n;
        done += n;
        continue;
      }
      epoch = block_epoch;
    }
    const bool direct = frames - done >= whole;
    const int32_t given = call(direct ? to : block.data(), whole);
    if (given < 0) {
      *stopped = true;
      break;
    }
    if (direct) {
      done += given;
    } else {
      std::lock_guard<std::mutex> guard(block_lock);
      if (epoch != block_epoch) break;  // flushed meanwhile
      block_position = 0;
      block_frames = given;
    }
    if (given != whole) break;  // the rest a period later
  }
  return done;
}

}  // namespace aa::bridge::aaudio
