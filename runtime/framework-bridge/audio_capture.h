#pragma once
// The audio input of the device: what AudioFlinger's RecordThread does for the recordings of the process
// (frameworks/av/services/audioflinger, android-17.0.0_r1), in this process.
//
// One input, the host's default recording device in shared mode (WASAPI, audio_capture_wasapi.cpp), opened with
// the first recording that starts and closed with the last one that stops: while nothing records, nothing is
// listened to. Its thread gives each active recording the frames it wants: channels, then rate (a windowed sinc),
// then format. A recording has a ring of frame_count frames that read() empties; when it is full, the frames wait
// in the input's own memory (kInputPeriods), then are lost: an overrun.
//
// The audio policy (AudioPolicyService.java, in the system's process) says which recordings hear silence, by
// their port, and AudioService whether the microphone is muted: memory shared by the processes of the device.
// Such a recording goes on, with zeros.
//
// AA_HOST_MICROPHONE replaces the host's device: "none", or "tone [hertz [rate [channels [ms]]]]", a sine at half
// scale from a device that is unplugged for good after that many milliseconds of recording (0: never). The tests
// never open the real microphone.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "framework-bridge/audio_flinger.h"

namespace aa::bridge::audio {

// Where the frames come from: interleaved floats.
class CaptureSource {
 public:
  virtual ~CaptureSource() = default;
  virtual uint32_t sample_rate() const = 0;
  virtual uint32_t channels() const = 0;
  virtual bool start() = 0;
  virtual void stop() = 0;
  // Returns when there may be frames, or after `ms`.
  virtual void wait(int ms) = 0;
  // Appends what was captured since the last call, `when` being the time of its last frame
  // (clock::monotonic_nanos); false when the device is gone.
  virtual bool pull(std::vector<float>& out, int64_t& when) = 0;
};

// The host's default recording device; null and why when there is none, or when Windows refuses it.
std::unique_ptr<CaptureSource> open_host_microphone(std::string& error);
// Whether there is one, without opening it.
bool host_microphone_present();

struct CaptureOptions {
  enum class Kind { kHost, kNone, kTone };
  Kind kind = Kind::kHost;
  uint32_t tone_hz = 440, sample_rate = 48000, channels = 1, lasts_ms = 0;
};
// AA_HOST_MICROPHONE's text; what it does not say is the default, and what makes no sense is "none".
CaptureOptions parse_capture_options(const char* text);
// Replaces what the environment says, for the next time the input opens (unit tests).
void configure_capture(const CaptureOptions& options);
// Whether the device has a microphone.
bool microphone_present();

// The HAL's buffer: 20 ms.
constexpr uint32_t kInputPeriodMs = 20;
constexpr uint32_t kInputPeriods = 8;

struct RecordParams {
  uint32_t sample_rate = 0;
  uint32_t channels = 0;    // 1 to kMaxChannels
  uint32_t index_mask = 0;  // which of the device's, by their number, a bit each; 0: by their place
  Format format = Format::kPcm16;
  size_t frame_count = 0;
  int32_t port = 0;  // its port in the audio policy; 0: nothing silences it but the mute
};
// RecordThread::createRecordTrack_l: the frames of the buffer for `requested` ones (0: the least), and of a
// notification period (0: the most).
size_t record_frame_count(uint32_t sample_rate, size_t requested, size_t& notification_frames);

// AudioRecord::EVENT_MARKER, EVENT_NEW_POS, EVENT_OVERRUN.
struct RecordEvent {
  enum class Kind { kMarker, kNewPosition, kOverrun };
  Kind kind;
  uint32_t position;
};

// A recording: android::AudioRecord and its RecordTrack.
class Record {
 public:
  explicit Record(const RecordParams& params);
  ~Record();
  Record(const Record&) = delete;
  Record& operator=(const Record&) = delete;

  const RecordParams& params() const { return params_; }
  size_t frame_size() const { return params_.channels * bytes_per_sample(params_.format); }

  // Drops what was not read and counts from 0 again; waits for the device. False when it does not open.
  bool start();
  void stop();
  bool active() const;
  // The device went away while it recorded (DEAD_OBJECT), until the next start.
  bool dead() const;

  // Whole frames, as many as there are; the bytes copied.
  size_t read(void* data, size_t bytes);
  size_t available() const;  // frames
  // Until `frames` are there, the recording is no longer active or `ms` passed.
  void wait(size_t frames, int ms) const;

  // The frames recorded since the last start (wraps at 2^32).
  uint32_t position() const;
  // 0: none. A marker told once is told again after the next start.
  void set_marker(uint32_t frame);
  uint32_t marker() const;
  void set_update_period(uint32_t frames);
  uint32_t update_period() const;
  uint32_t overruns() const;
  // The frames recorded and when the last one was; false before the first.
  bool timestamp(int64_t& frames, int64_t& when) const;

  // Events since the last call. The listener is called after each batch of frames, from the input's thread.
  std::vector<RecordEvent> take_events();
  void set_listener(std::function<void()> listener);

  struct Impl;

 private:
  RecordParams params_;
  std::shared_ptr<Impl> impl_;
};

// --- What the audio policy decides for every process -------------------------------------------

// What names the shared memory; asked once. Without it, the memory is this process's own.
void set_capture_domain(std::function<std::string()> name);
// AudioFlinger::setRecordSilenced. A port hears silence until the policy says otherwise, and again once forgotten; false
// when it still does because no more recording fits. Port 0, that of no policy, is never silenced.
bool set_record_silenced(int32_t port, bool silenced);
void forget_record(int32_t port);
bool record_silenced(int32_t port);
void set_microphone_mute(bool mute);
bool microphone_muted();

// Changes the rate of interleaved floats: a sinc under a Kaiser window, cut at the lower of the two rates.
// Frame n of the output is what the input is at n * from / to.
class Resampler {
 public:
  void configure(uint32_t from, uint32_t to, uint32_t channels);
  void reset();
  // Appends to `out` the frames that `in` completes.
  void process(const float* in, size_t frames, std::vector<float>& out);
  uint32_t from() const { return from_; }
  uint32_t channels() const { return channels_; }

 private:
  uint32_t from_ = 0, to_ = 0, channels_ = 0;
  uint32_t up_ = 1, down_ = 1;  // to / from, reduced
  uint32_t phases_ = 1;
  size_t half_ = 0;
  std::vector<float> kernel_;  // phases_ rows of 2 * half_
  std::vector<float> input_;   // what the next frames still need
  size_t at_ = 0;
  uint32_t phase_ = 0;
};

}  // namespace aa::bridge::audio
