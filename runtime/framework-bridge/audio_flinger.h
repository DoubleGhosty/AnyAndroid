#pragma once
// The audio output of the device: what AudioFlinger's mixer thread does for the tracks of the
// process (frameworks/av/services/audioflinger, android-17.0.0_r1), in this process.
//
// One primary output, 48000 Hz stereo, mixed in periods of 10 ms (480 frames) by its own thread:
// each playing track gives its frames, converted to float, resampled linearly to the output rate,
// mono spread to both sides, more than two channels mixed down to them, scaled by its volume, then
// summed and clipped. The output goes to the host's default device (winmm waveOut) when there is one,
// otherwise it only keeps time; with `summary` it never reaches a device and each track's
// rendered output is summed up instead
// (frames, peak, checksum: deterministic for the e2e tests, whatever the timing).
//
// Tracks follow AudioTrack/AudioFlinger::Track: a stream track has a ring buffer of frame_count
// frames that write() fills (and the mixer drains); a static track has one buffer written once
// (from its start, as the shared memory of MODE_STATIC) and played from its position, with loop
// points. stop() lets a stream track play what it has (STOPPING, then STOPPED), pause() holds,
// flush() drops what was not played. The position is the number of frames the mixer consumed.
// Marker and periodic position events are queued for the owner's callback thread.
//
// The mix of more than two channels follows their places (channel_mask): the sides and the back at
// -3 dB on their side, the centre at -3 dB on both, the low frequencies at -6 dB on both. These are the
// usual coefficients; they were not compared with audio_utils' ChannelMix.
//
// The volumes of the streams are those of AudioPolicyManager: AudioService (Java) gives each stream its
// range, its index per device and whether it is muted; the curve of the stream on the speaker turns the
// index into decibels, and the mixer scales the tracks of the stream by them. One process holds
// AudioService, each has its mixer: the volumes are in memory they share.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace aa::bridge::audio {

constexpr uint32_t kOutputSampleRate = 48000;
constexpr uint32_t kOutputChannels = 2;
constexpr uint32_t kPeriodFrames = 480;  // 10 ms

// audio_format_t of system/audio.h.
enum class Format : uint32_t { kPcm16 = 0x1, kPcm8 = 0x2, kPcm32 = 0x3, kFloat = 0x5, kPcm24 = 0x6 /* packed, 3 bytes */ };

constexpr uint32_t kMaxChannels = 32;
// Of audio_channel_mask_t: the channels have no place, bit n is the output's channel n.
constexpr uint32_t kIndexMask = 0x80000000u;

size_t bytes_per_sample(Format f);

struct TrackParams {
  uint32_t sample_rate = 0;
  uint32_t channels = 0;  // 1 to kMaxChannels
  Format format = Format::kPcm16;
  size_t frame_count = 0;  // the buffer's size in frames
  bool is_static = false;
  // AUDIO_CHANNEL_OUT_* bits, or kIndexMask and indices; 0: the usual places of that many channels.
  uint32_t channel_mask = 0;
  int32_t stream = 3;  // audio_stream_type_t: whose volume applies; AUDIO_STREAM_MUSIC by default
};

// An event of a track for its owner (AudioTrack::EVENT_MARKER, EVENT_NEW_POS, EVENT_BUFFER_END).
struct TrackEvent {
  enum class Kind { kMarker, kNewPosition, kBufferEnd };
  Kind kind;
  uint32_t position;
};

class Track {
 public:
  enum class State { kStopped, kPlaying, kStopping, kPaused, kFlushed };

  explicit Track(const TrackParams& params);
  const TrackParams& params() const { return params_; }
  size_t frame_size() const { return params_.channels * bytes_per_sample(params_.format); }

  // Copies what fits: stream tracks take up to the free space of the ring buffer (0 when full),
  // static tracks copy into their buffer from its start (at most its size). Returns the bytes taken.
  size_t write(const uint8_t* data, size_t bytes);
  void start();
  void stop();
  void pause();
  // Drops what was not played, unless the track plays; `while_stopping`: also while it plays its last
  // frames after stop(), as a client's AudioTrack::flush does (its own state is then STOPPED).
  void flush(bool while_stopping = false);
  State state() const;
  // The playback head in frames (wraps at 2^32, as AudioTrack::getPosition).
  uint32_t position() const;
  // Frames written since creation (or the last flush).
  uint64_t written_frames() const;
  // Static tracks: back to the start, or to a frame; loop points (count -1: forever).
  bool reload_static();
  bool set_position(uint32_t frame);
  bool set_loop(uint32_t start, uint32_t end, int32_t count);
  // Static tracks, in any state (MediaPlayer's seekTo): the next frame to play.
  bool seek(uint32_t frame);
  // The next frame to play of the buffer (static) or of the stream.
  uint32_t cursor() const;
  void set_volume(float left, float right);
  // The source rate the mixer resamples from (AudioTrack::setSampleRate, SoundPool's rate).
  void set_sample_rate(uint32_t rate);
  void set_marker(uint32_t frame);
  uint32_t marker() const;
  void set_update_period(uint32_t frames);
  uint32_t update_period() const;
  uint32_t underruns() const;
  // How many times it ran out of frames, whatever the length (AudioTrack::getUnderrunCount).
  uint32_t underrun_events() const;
  // Free space of a stream track, in frames.
  size_t free_frames() const;
  // How much of the ring write() may fill (AudioTrack::setBufferSizeInFrames), at most frame_count.
  void set_buffer_size(size_t frames);
  size_t buffer_size() const;
  // The listener is also called after each period of a playing track that leaves at least `frames` free
  // (AudioTrack's notification period); 0: never.
  void set_notify_free(size_t frames);
  // The head and when the mixer last moved it (clock::monotonic_nanos, which is native code's
  // CLOCK_MONOTONIC); false when it never did.
  bool timestamp(uint32_t& position, int64_t& when) const;

  // Events since the last call (filled by the mixer).
  std::vector<TrackEvent> take_events();
  void set_event_listener(std::function<void()> listener);

  struct Impl;
  std::shared_ptr<Impl> impl() const { return impl_; }

 private:
  TrackParams params_;
  std::shared_ptr<Impl> impl_;
};

// A new track on the primary output (AudioFlinger::createTrack); the mixer starts with the first.
std::shared_ptr<Track> create_track(const TrackParams& params);
// Starts the mixer ahead of a track, and whether the host's device is open (or known to be missing):
// until then no track advances.
void open_output();
bool output_open();
// AudioFlinger::newAudioUniqueId: one counter per use, from AUDIO_UNIQUE_ID_USE_MAX (8) by steps
// of 8, the use in the low bits (AUDIO_UNIQUE_ID_USE_SESSION 1, _CLIENT 7).
constexpr int kUseSession = 1, kUseClient = 7;
int32_t new_unique_id(int use);
// The track leaves the output (AudioTrack's destructor): its summary is kept for the e2e tests.
void release_track(const std::shared_ptr<Track>& track);

struct OutputOptions {
  bool summary = false;  // no device; per-track summaries printed at the end
  bool capture = false;  // with `summary`: the samples each track rendered are kept (unit tests)
};
void configure_output(const OutputOptions& options);
// "sortie audio : piste 1 : 22050 Hz mono, 5512 trames lues, 12000 trames rendues, crête 16383,
// somme 0x…" lines, one per track in creation order (released or not); empty without `summary`. They are of
// what the track gives the mixer, before the volume of its stream.
std::vector<std::string> output_summary();
// With `capture`: how many tracks were created, and what the one of that number (from 1) rendered, left
// and right interleaved, after its volume and the volume of its stream.
int track_count();
std::vector<int16_t> captured_samples(int number);
// The loudest sample of the mix of this process (0 to 32767) since the last call, -1 if it has mixed nothing.
int32_t take_mix_peak();

// --- The volumes of the streams (AudioPolicyManager, its default engine) ------------------------

constexpr int32_t kStreams = 15;  // AUDIO_STREAM_CNT: 12 public ones, REROUTING, PATCH, CALL_ASSISTANT
constexpr int32_t kDeviceOutSpeaker = 0x2, kDeviceOutDefault = 0x40000000;
constexpr float kVolumeMinDb = -758;  // VOLUME_MIN_DB: silence

// What names the memory shared by the processes of the device; asked once, with the first volume or
// track. Without it, or when it answers nothing, the volumes are this process's own.
void set_volume_domain(std::function<std::string()> name);
// setMinVolumeIndexForGroup, setMaxVolumeIndexForGroup; -1 until they are set.
bool set_stream_min(int32_t stream, int32_t index);
bool set_stream_max(int32_t stream, int32_t index);
int32_t stream_min(int32_t stream);
int32_t stream_max(int32_t stream);
// setVolumeIndexForGroup: false (BAD_VALUE) out of the range, or for what is no output device.
bool set_stream_index(int32_t stream, int32_t index, bool muted, int32_t device);
int32_t stream_index(int32_t stream, int32_t device);
// getStreamVolumeDB: the curve of the stream alone; NaN without a range.
float stream_db(int32_t stream, int32_t index);
// What the mixer multiplies the tracks of the stream by now; 1 for a stream without a range (a
// program without AudioService).
float stream_gain(int32_t stream);
// setPhoneState (audio_mode_t), which caps the other streams during a call.
bool set_phone_state(int32_t mode);
void set_master_mute(bool mute);
bool master_mute();
bool set_master_volume(float volume);
float master_volume();
// isStreamActive: a track of the stream, of any process, was playing within the last `past_ms`.
bool stream_active(int32_t stream, int32_t past_ms);

}  // namespace aa::bridge::audio
