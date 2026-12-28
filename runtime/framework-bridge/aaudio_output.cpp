// An output of libaaudio on a track: AudioStreamTrack. See aaudio_stream.h.
#include <algorithm>
#include <climits>
#include <cstring>
#include <utility>

#include "framework-bridge/aaudio_stream.h"
#include "framework-bridge/opensles_track.h"

namespace aa::bridge::aaudio {

namespace {

// What AudioFlinger would not find room for in the client's heap.
constexpr int64_t kMaxBufferBytes = 32 << 20;

class Output final : public Stream {
 public:
  using Stream::Stream;
  Result open();

  int32_t write(const void* data, int32_t frames, int64_t timeout_ns) override;
  Result set_playback(const PlaybackParameters& wanted) override;
  Result playback_parameters(PlaybackParameters& out) override;
  int32_t set_buffer_size(int32_t frames) override;
  int32_t buffer_size() override { return int32_t(track->buffer_size()); }
  int32_t xruns() override { return int32_t(track->underruns()); }
  Result timestamp(int64_t* position, int64_t* time_ns) override;
  int64_t frames_written() override;
  int64_t frames_read() override;
  Hardware hardware() const override { return {int32_t(audio::kOutputSampleRate), int32_t(audio::kOutputChannels), kI16}; }

 protected:
  Result do_start() override;
  Result do_pause() override;
  Result do_flush() override;
  Result do_stop() override;
  void do_close() override { track->destroy(); }
  void advance_state() override;

 private:
  // From the track's thread.
  size_t more_data(uint8_t* data, size_t size);
  int32_t call_by_blocks(uint8_t* data, int32_t frames, bool* stopped);

  std::shared_ptr<audio::ClientTrack> track;  // from open() on
  std::atomic<uint32_t> position_when_starting{0}, position_when_pausing{0};
  PlaybackParameters playback;  // guarded by `lock`

  // FixedBlockReader. Its thread's, but for flush().
  std::mutex block_lock;
  int32_t block_position = 0, block_frames = 0;
  uint64_t block_epoch = 0;
};

// AudioStreamTrack::open. No list of devices, as AudioTrack.getRoutedDevices here.
Result Output::open() {
  // AUDIO_OUTPUT_FLAG_FAST: a callback, at the output's rate, mono or stereo. No output has a deep buffer.
  const bool fast = p.performance == kLowLatency && p.has_callback() && p.sample_rate == int32_t(audio::kOutputSampleRate) && p.channels <= 2;
  p.performance = fast ? kLowLatency : kPerformanceNone;

  audio::TrackParams params;
  params.sample_rate = uint32_t(p.sample_rate);
  params.channels = uint32_t(p.channels);
  params.format = format_of(p.format);
  // One or two channels without a place are mono or stereo (AAudio_getChannelMaskForOpen).
  if (!(p.channel_mask & kChannelIndexBit) || p.channels > 2) params.channel_mask = p.channel_mask;
  // A burst is a period of the output, in the stream's frames.
  burst = int32_t((uint64_t(audio::kPeriodFrames) * params.sample_rate + audio::kOutputSampleRate - 1) / audio::kOutputSampleRate);
  if (p.capacity == kUnspecified && fast) p.capacity = 8 * burst;
  p.capacity = std::max(p.capacity, (fast ? 2 : 4) * burst);
  if (p.capacity > kMaxBufferBytes / int64_t(frame_size)) {
    log_error("openStream: no memory for %d frames", p.capacity);
    return kErrorInternal;
  }
  params.frame_count = size_t(p.capacity);
  if (p.frames_per_callback != kUnspecified) block.resize(size_t(p.frames_per_callback) * frame_size);

  audio::ClientTrack::Callbacks callbacks;
  if (p.has_callback()) callbacks.more_data = [this](uint8_t* data, size_t size) { return more_data(data, size); };
  track = audio::ClientTrack::create(params, size_t(burst), std::move(callbacks), shared_from_this());
  return track ? kOk : kErrorInternal;
}

Result Output::do_start() {
  position_when_starting = track->position();
  callbacks_enabled = true;
  set_state(kStarting);
  track->start();
  return kOk;
}

Result Output::do_pause() {
  set_state(kPausing);
  track->pause();
  callbacks_enabled = false;
  position_when_pausing = track->position();
  return kOk;
}

Result Output::do_flush() {
  set_state(kFlushing);
  {
    // What was written and not played counts as read.
    std::lock_guard<std::mutex> count(counters);
    read_count.catch_up(written.get());
    track->flush();
    read_count.restart();
    timestamped.restart();
  }
  std::lock_guard<std::mutex> blocks(block_lock);
  block_position = block_frames = 0;
  block_epoch++;
  return kOk;
}

Result Output::do_stop() {
  set_state(kStopping);
  {
    std::lock_guard<std::mutex> count(counters);
    read_count.catch_up(written.get());
    timestamped.catch_up(written.get());
    track->stop();
    read_count.restart();
    timestamped.restart();
  }
  callbacks_enabled = false;
  return kOk;
}

void Output::advance_state() {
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

int32_t Output::write(const void* data, int32_t frames, int64_t timeout_ns) {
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

int32_t Output::set_buffer_size(int32_t frames) {
  track->set_buffer_size(size_t(std::max(frames, burst)));
  return int32_t(track->buffer_size());
}

int64_t Output::frames_written() {
  std::lock_guard<std::mutex> count(counters);
  return written.get();
}

int64_t Output::frames_read() {
  std::lock_guard<std::mutex> count(counters);
  switch (state) {
    case kStarting:
    case kStarted:
    case kStopping:
    case kPausing:
    case kPaused:
      read_count.update(track->position());
      break;
    default:
      break;
  }
  return read_count.get();
}

Result Output::timestamp(int64_t* position, int64_t* time_ns) {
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
Result Output::set_playback(const PlaybackParameters& wanted) {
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

Result Output::playback_parameters(PlaybackParameters& out) {
  std::lock_guard<std::mutex> guard(lock);
  out = playback;
  return kOk;
}

// --- The data callback ----------------------------------------------------------------------------

// AudioStreamLegacy::onMoreData.
size_t Output::more_data(uint8_t* data, size_t size) {
  if (!callbacks_enabled) return 0;
  const int32_t wanted = int32_t(size / frame_size);
  bool stopped = false;
  int32_t frames;
  if (block.empty()) {
    frames = call(data, wanted, written);
    stopped = frames < 0;
    frames = std::max(frames, 0);
  } else {
    frames = call_by_blocks(data, wanted, &stopped);
  }
  if (stopped) stop_from_callback();
  advance_state();
  return size_t(frames) * frame_size;
}

// FixedBlockReader::processVariableBlock, in frames.
int32_t Output::call_by_blocks(uint8_t* data, int32_t frames, bool* stopped) {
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
    const int32_t given = call(direct ? to : block.data(), whole, written);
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

}  // namespace

std::shared_ptr<Stream> open_output(const Parameters& request, Result& error) {
  auto s = std::make_shared<Output>(request);
  error = s->open();
  return error == kOk ? s : nullptr;
}

}  // namespace aa::bridge::aaudio
