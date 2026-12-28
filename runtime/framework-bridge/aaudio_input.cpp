// An input of libaaudio on a recording: AudioStreamRecord. See aaudio_stream.h.
//
// As every input here, it is a normal one: AAUDIO_PERFORMANCE_MODE_NONE whatever was asked, and a burst of 20 ms.
#include <algorithm>
#include <climits>
#include <cstring>
#include <utility>

#include "framework-bridge/aaudio_stream.h"
#include "framework-bridge/opensles_record.h"

namespace aa::bridge::aaudio {

namespace {

constexpr int32_t kCapturePrivate = 1 << 13;  // AUDIO_FLAG_CAPTURE_PRIVATE
constexpr uint32_t kInMono = 0x10, kInStereo = 0xC;  // AUDIO_CHANNEL_IN_*

// AAudioConvert_androidToAAudioResult, for what a recording answers.
Result result_of(int32_t status) {
  switch (status) {
    case kInputOk: return kOk;
    case kInputBadValue: return kErrorIllegalArgument;
    case kInputInvalidOperation: return kErrorInvalidState;
    case kInputDeadObject: return kErrorNoService;
    default: return kErrorInternal;
  }
}

// AAudioConvert_aaudioToAndroidInputChannelMask, of the masks Parameters::validate() lets through.
uint32_t input_mask(uint32_t mask) {
  switch (mask) {
    case 0x1: return kInMono;
    case 0x104: return 0x30;         // FRONT_BACK
    case 0xC0003: return 0x60000C;   // 2POINT0POINT2
    case 0xC000B: return 0x70000C;   // 2POINT1POINT2
    case 0xC0007: return 0x64000C;   // 3POINT0POINT2
    case 0xC000F: return 0x74000C;   // 3POINT1POINT2
    case 0x3F: return 0x17000C;      // 5POINT1
    default: return kInStereo;
  }
}

class Input final : public Stream {
 public:
  using Stream::Stream;
  Result open();

  int32_t read(void* data, int32_t frames, int64_t timeout_ns) override;
  int32_t set_buffer_size(int32_t) override { return p.capacity; }
  int32_t buffer_size() override { return p.capacity; }
  int32_t xruns() override { return 0; }  // AudioStreamRecord does not count them
  Result timestamp(int64_t* position, int64_t* time_ns) override;
  int64_t frames_written() override;
  int64_t frames_read() override;
  Hardware hardware() const override { return {48000, 1, kI16}; }  // the microphone's (AudioPolicyService.java)

 protected:
  bool can_pause() const override { return false; }
  Result do_start() override;
  Result do_stop() override;
  void do_close() override { record->destroy(); }
  void advance_state() override;

 private:
  // From the recording's thread.
  size_t more_data(uint8_t* data, size_t size);
  int32_t call_by_blocks(uint8_t* data, int32_t frames, bool* stopped);

  std::shared_ptr<audio::ClientRecord> record;  // from open() on
  int32_t block_frames = 0;                     // of `block`: what the next one starts with
};

// AudioStreamRecord::open.
Result Input::open() {
  InputRequest request;
  request.source = p.preset;  // AAUDIO_INPUT_PRESET_* has the values of the sources
  request.flags = privacy_sensitive ? kCapturePrivate : 0;
  request.session = std::max(p.session, 0);
  request.sample_rate = uint32_t(p.sample_rate);
  request.format = format_of(p.format);
  // One or two channels without a place are mono or stereo (AAudio_getChannelMaskForOpen).
  if (!(p.channel_mask & kChannelIndexBit)) {
    request.channel_mask = input_mask(p.channel_mask);
  } else if (p.channels <= 2) {
    request.channel_mask = p.channels == 1 ? kInMono : kInStereo;
  } else {
    request.channel_mask = p.channel_mask & ~kChannelIndexBit;
    request.index_mask = true;
  }
  if (p.frames_per_callback != kUnspecified) block.resize(size_t(p.frames_per_callback) * frame_size);

  audio::ClientRecord::Callbacks callbacks;
  if (p.has_callback()) callbacks.more_data = [this](uint8_t* data, size_t size) { return more_data(data, size); };
  // Not for an application that stopped the stream meanwhile.
  callbacks.dead = [this] { disconnect(state == kStarting || state == kStarted); };
  int32_t status = kInputError;
  record = audio::ClientRecord::create(request, size_t(p.capacity), std::move(callbacks), shared_from_this(), status);
  if (!record) {
    log_error("open(), initCheck() returned %d", status);
    return result_of(status);
  }
  p.capacity = int32_t(record->frame_count());
  burst = int32_t(record->notification_frames());
  p.performance = kPerformanceNone;
  if (p.session != kSessionNone) p.session = record->client().session;
  devices = {record->client().device};
  p.device_id = devices[0];
  return kOk;
}

Result Input::do_start() {
  // Before it starts: its first call may come at once.
  callbacks_enabled = true;
  const int32_t before = state;
  set_state(kStarting);
  {
    std::lock_guard<std::mutex> count(counters);
    written.restart();
    timestamped.restart();
  }
  const int32_t status = record->start();
  if (status != kInputOk) {
    callbacks_enabled = false;
    set_state(before);
  }
  return result_of(status);
}

Result Input::do_stop() {
  set_state(kStopping);
  {
    std::lock_guard<std::mutex> count(counters);
    written.catch_up(read_count.get());
    timestamped.catch_up(read_count.get());
  }
  record->stop();
  callbacks_enabled = false;
  return kOk;
}

void Input::advance_state() {
  if (state == kStarting && record->position() > 0) become(kStarting, kStarted);
  if (state == kStopping && !record->active()) become(kStopping, kStopped);
}

int32_t Input::read(void* data, int32_t frames, int64_t timeout_ns) {
  if (frames > INT32_MAX / int32_t(frame_size)) return kErrorOutOfRange;
  if (disconnected) return kErrorDisconnected;
  if (p.has_callback()) return kErrorInvalidState;  // AudioRecord::read, of a recording that gives its data
  const std::shared_ptr<Stream> keep = shared_from_this();
  // As AudioRecord: a blocking read ends when all is there or it no longer records, whatever the time.
  const int32_t bytes = record->read(static_cast<uint8_t*>(data), size_t(frames) * frame_size, timeout_ns > 0);
  if (bytes < 0) {
    disconnect(false);
    return kErrorDisconnected;
  }
  const int32_t done = bytes / int32_t(frame_size);
  {
    std::lock_guard<std::mutex> count(counters);
    read_count.add(done);
  }
  update_state();
  return done;
}

int64_t Input::frames_written() {
  std::lock_guard<std::mutex> count(counters);
  if (state == kStarting || state == kStarted) written.update(record->position());
  return written.get();
}

int64_t Input::frames_read() {
  std::lock_guard<std::mutex> count(counters);
  return read_count.get();
}

Result Input::timestamp(int64_t* position, int64_t* time_ns) {
  if (state != kStarted) return kErrorInvalidState;
  int64_t at = 0, when = 0;
  if (!record->timestamp(at, when)) return kErrorInvalidState;
  std::lock_guard<std::mutex> count(counters);
  timestamped.update(uint32_t(at));
  *position = timestamped.get();
  // The clocks of the shims do not stop: CLOCK_BOOTTIME is CLOCK_MONOTONIC.
  *time_ns = when;
  return kOk;
}

// --- The data callback ----------------------------------------------------------------------------

// AudioStreamLegacy::onMoreData.
size_t Input::more_data(uint8_t* data, size_t size) {
  if (disconnected || !callbacks_enabled) return 0;
  const int32_t there = int32_t(size / frame_size);
  bool stopped = false;
  int32_t frames;
  if (block.empty()) {
    frames = call(data, there, read_count);
    stopped = frames < 0;
    frames = std::max(frames, 0);
  } else {
    frames = call_by_blocks(data, there, &stopped);
  }
  if (stopped) stop_from_callback();
  advance_state();
  return size_t(frames) * frame_size;
}

// FixedBlockWriter::processVariableBlock, in frames: those that were given or kept. One difference: an application
// that takes nothing of a block is asked again later, not at once.
int32_t Input::call_by_blocks(uint8_t* data, int32_t frames, bool* stopped) {
  const int32_t whole = p.frames_per_callback;
  int32_t done = 0;
  const auto keep = [&] {
    const int32_t n = std::min(frames - done, whole - block_frames);
    std::memcpy(block.data() + size_t(block_frames) * frame_size, data + size_t(done) * frame_size, size_t(n) * frame_size);
    block_frames += n;
    done += n;
  };
  if (block_frames > 0) {
    keep();
    if (block_frames == whole) {
      const int32_t taken = call(block.data(), whole, read_count);
      block_frames = 0;
      if (taken < 0) {
        *stopped = true;
        return done;
      }
      if (taken != whole) {
        block_frames = whole - taken;
        std::memmove(block.data(), block.data() + size_t(taken) * frame_size, size_t(block_frames) * frame_size);
        return done;
      }
    }
  }
  while (frames - done > whole) {
    const int32_t taken = call(data + size_t(done) * frame_size, whole, read_count);
    if (taken < 0) *stopped = true;
    if (taken <= 0) return done;
    done += taken;
  }
  keep();
  return done;
}

}  // namespace

std::shared_ptr<Stream> open_input(const Parameters& request, Result& error) {
  auto s = std::make_shared<Input>(request);
  error = s->open();
  return error == kOk ? s : nullptr;
}

}  // namespace aa::bridge::aaudio
