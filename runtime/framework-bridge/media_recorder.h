#pragma once
// The recorder behind android.media.MediaRecorder: StagefrightRecorder, AudioSource, MediaCodecSource and the limits of
// MPEG4Writer, AACWriter and AMRWriter at android-17.0.0_r1, on the encoders of media_encoder.h, the writer of
// media_muxer.h, the microphone of audio_capture.h and the input surface of video_input.h. Without the runtime: the
// natives are in framework_media_recorder.cpp.
//
// - A file: MP4 or 3GPP (AMR NB, AAC, H.264, HEVC), ADTS (AAC alone) or AMR (AMR NB alone). The defaults of
//   MediaRecorder are AMR NB at 12200 bits/s in 3GPP. AMR WB, HE-AAC, AAC ELD, Opus, WebM, Ogg and MPEG-2 TS have no
//   encoder or writer here: the recording is refused when it is prepared, as on a device without them.
// - The sound: its first 300 ms fade in; its times go by the samples received. A sampling rate the encoder does not have
//   becomes the next one it has, or its last. What the microphone lost becomes silence.
// - The pictures: those of the input surface, from 100 ms after the start on.
// - A pause takes its time away from both, less 30 ms.
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "framework-bridge/audio_capture.h"
#include "framework-bridge/media_encoder.h"
#include "framework-bridge/media_muxer.h"
#include "framework-bridge/video_input.h"

namespace aa::bridge::media {

// android::status_t, what the client's calls end with.
constexpr int32_t kRecorderOk = 0, kRecorderUnknownError = INT32_MIN, kRecorderPermissionDenied = -1, kRecorderNoInit = -19,
                  kRecorderBadValue = -22, kRecorderInvalidOperation = -38;

// MediaRecorder.OutputFormat, AudioEncoder and VideoEncoder.
constexpr int32_t kRecordThreeGpp = 1, kRecordMpeg4 = 2, kRecordAmrNbFile = 3, kRecordAacAdts = 6, kRecordFormatEnd = 12;
constexpr int32_t kRecordAmrNb = 1, kRecordAac = 3, kRecordAudioEncoderEnd = 8;
constexpr int32_t kRecordH264 = 2, kRecordHevc = 5, kRecordVideoEncoderEnd = 10;

// media_recorder_event_type and what they tell.
constexpr int32_t kRecorderEventError = 1, kRecorderEventInfo = 2, kRecorderTrackInfo = 101;
constexpr int32_t kInfoMaxDuration = 800, kInfoMaxFileSize = 801, kInfoFileSizeApproaching = 802, kInfoNextFileStarted = 803;
constexpr int32_t kTrackInfoCompletion = 1000, kTrackInfoProgress = 1001;

// What the application asked for (StagefrightRecorder's members, with the defaults of its reset).
struct RecorderSettings {
  int32_t output_format = kRecordThreeGpp;
  int32_t audio_encoder = kRecordAmrNb;
  int32_t video_encoder = 0;
  int32_t width = 176, height = 144;
  int32_t frame_rate = -1;
  int32_t video_bitrate = 192000;
  int32_t video_bitrate_mode = kBitrateModeVbr;
  int32_t video_quality = -1;
  int32_t video_profile = -1, video_level = -1;
  int32_t key_interval_s = 1;
  int32_t sample_rate = 8000;
  int32_t channels = 1;
  int32_t audio_bitrate = 12200;
  int32_t audio_time_scale = -1, video_time_scale = -1, movie_time_scale = -1;
  bool capture_fps_enabled = false;  // time lapse, slow motion
  double capture_fps = -1;
  int32_t rotation = 0;
  std::optional<int32_t> latitude_x10000, longitude_x10000;
  int64_t max_duration_us = 0, max_file_size = 0;  // 0: none
  int64_t track_status_us = 0;                     // "param-track-time-status"
  std::string log_session;

  // setParameters: "key=value;key=value". A key it does not know, or a value it refuses: kRecorderBadValue, the ones
  // before stay.
  int32_t set_parameters(std::string_view text);
  // Time lapse: the sound is left out.
  bool records_sound() const { return !(capture_fps_enabled && capture_fps < frame_rate); }

 private:
  int32_t set_parameter(std::string_view key, std::string_view value);
};

// A recording, from its preparation to its end.
class Recording {
 public:
  // What is to be told: the event, its two arguments. Called on the recording's threads or in stop(), without a lock.
  using Notify = std::function<void(int32_t event, int32_t what, int32_t extra)>;

  // The encoders and the file's format; null, and why (French), for what is not done here. `sound` and `pictures`: what
  // it records of; one of them at least.
  static std::unique_ptr<Recording> create(const RecorderSettings& settings, bool sound, std::shared_ptr<VideoInput> pictures,
                                           std::string* error);
  virtual ~Recording() = default;

  // The microphone's stream: its rate and channels, for the policy, and then the recorder itself. Before start.
  virtual bool has_sound() const = 0;
  virtual audio::RecordParams sound_params() const = 0;
  virtual void set_sound(std::unique_ptr<audio::Record> record) = 0;

  // `release`: ro.build.version.release, written in the file. False when the microphone does not start.
  virtual bool start(std::unique_ptr<MuxerSink> file, std::string release, Notify notify) = 0;
  virtual void pause() = 0;
  virtual void resume() = 0;
  // Takes what came before it, finishes the file. False when a track is empty or a write failed. Once.
  virtual bool stop() = 0;

  // The file that follows once this one is full; false when one waits already.
  virtual bool set_next_file(std::unique_ptr<MuxerSink> file) = 0;
  // The loudest sample since the last call; the first call starts the watch.
  virtual int32_t max_amplitude() = 0;
};

}  // namespace aa::bridge::media
