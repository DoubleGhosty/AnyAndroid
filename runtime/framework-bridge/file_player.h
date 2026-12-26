#pragma once
// What NuPlayer does for MediaPlayer with a file that has a video track (libmediaplayerservice's
// NuPlayer.cpp, NuPlayerRenderer.cpp, NuPlayerDecoder.cpp and GenericSource.cpp, android-17.0.0_r1): its
// audio and video tracks decoded as they are played, by a thread of its own, the pictures on a
// VideoOutput and the sound on a stream track of audio_flinger.h.
//
// - The sound sets the clock while there is some, the system's clock otherwise. A picture is handed
//   over two refreshes before its time, and dropped when it is more than 40 ms late; the first one
//   after the start or a seek is shown at once, paused or not.
// - Without a surface the video track is not decoded and the sound plays alone; a surface given
//   later starts it at the sync sample before the position.
// - A seek goes to the sync sample its mode picks in the video track, the sound to the same time;
//   SEEK_CLOSEST decodes from the sync sample before and shows nothing until the time asked.
// - The end is that of both tracks: kComplete, paused, or the start again when looping.
// - A track that cannot be decoded is left out (MEDIA_INFO_PLAY_AUDIO_ERROR, _VIDEO_ERROR) while the
//   other one plays, an error when none does.
//
// The first audio and the first video track of the file are played (GenericSource::initFromDataSource);
// no choice of another one, no subtitles, no playback speed.
#include <cstdint>
#include <functional>
#include <memory>

#include "framework-bridge/media_extractor.h"
#include "framework-bridge/video_output.h"

namespace aa::bridge {

class FilePlayer {
 public:
  enum class Event {
    kVideoSize,       // MEDIA_SET_VIDEO_SIZE: width, height
    kStarted,         // MEDIA_STARTED
    kRenderingStart,  // MEDIA_INFO_RENDERING_START
    kSeekComplete,    // MEDIA_SEEK_COMPLETE
    kComplete,        // the end, when not looping
    kInfo,            // MEDIA_INFO: its code, the error
    kError,           // MEDIA_ERROR: MEDIA_ERROR_UNKNOWN, the error
  };
  // Called on the player's thread, which holds no lock then.
  using Listener = std::function<void(Event event, int32_t a, int32_t b)>;

  // Whether `container` has a video track, which makes it a file for this player.
  static bool takes(const media::Container& container);
  // `container`: one that open_container read from `source` and that this player takes.
  FilePlayer(std::shared_ptr<media::ByteSource> source, media::Container container, Listener listener);
  // No event comes from calls made after this; one may be under way.
  ~FilePlayer();
  FilePlayer(const FilePlayer&) = delete;
  FilePlayer& operator=(const FilePlayer&) = delete;

  int64_t duration_us() const;  // the longest track's, -1 when the file does not say
  // The size to show the video at (NuPlayer::updateVideoSize): pixel shape and rotation applied.
  void video_size(int32_t& width, int32_t& height) const;
  int32_t rotation() const;  // the file's, clockwise degrees

  // Where the pictures go; null stops decoding them.
  void set_output(std::shared_ptr<VideoOutput> output);
  void set_looping(bool looping);
  void set_volume(float left, float right);
  // After the end, from the start again.
  void start();
  void pause();
  // MediaPlayer.SEEK_*: 0 previous sync, 1 next sync, 2 closest sync, 3 closest. A seek asked during
  // another one waits for its end, and replaces one that waits. `notify`: kSeekComplete at its end.
  void seek(int64_t time_us, int32_t mode, bool notify);
  int64_t position_us() const;

 private:
  struct State;
  std::shared_ptr<State> state_;  // shared with the thread, which may outlive this
};

}  // namespace aa::bridge
