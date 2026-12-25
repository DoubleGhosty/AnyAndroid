#pragma once
// A stream of libaaudio (AAudioStream*): an output on a track of opensles_track.h, as AudioStreamTrack does
// on an AudioTrack (frameworks/av/media/libaaudio/src/legacy, android-17.0.0_r1). There is no MMAP path.
//
// Locks: `lock` (mStreamMutex) orders the changes of state, then `counters` the frame counts, then the
// track's own. None is held while the application is called, so its data callback may use any stream; what
// AAudio refuses there (starting, stopping or closing the stream it is called for) is refused here.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "framework-bridge/aaudio_types.h"
#include "framework-bridge/opensles_track.h"

namespace aa::bridge::aaudio {

struct PlaybackParameters {
  int32_t fallback = 2 /* FAIL, as AudioTrack has it */, stretch = 0;
  float pitch = 1, speed = 1;
};

// MonotonicCounter: a count of frames that goes on over the 32-bit positions of the track.
class FrameCounter {
 public:
  int64_t get() const { return total_; }
  void add(int64_t frames) { total_ += frames > 0 ? frames : 0; }
  void catch_up(int64_t total) { total_ = total > total_ ? total : total_; }
  void update(uint32_t position) {
    if (const int32_t delta = int32_t(position - last_); delta > 0) {
      total_ += delta;
      last_ = position;
    }
  }
  void restart() { last_ = 0; }

 private:
  int64_t total_ = 0;
  uint32_t last_ = 0;
};

struct Stream : std::enable_shared_from_this<Stream> {
  // Null and the error, or an open stream that keeps itself until close().
  static Result open(const Parameters& request, Stream** out);

  Result start();
  Result pause();
  Result flush();
  Result stop();
  Result release();
  Result close();
  Result wait_for_change(int32_t from, int32_t* next, int64_t timeout_ns);
  int32_t write(const void* data, int32_t frames, int64_t timeout_ns);
  int32_t set_buffer_size(int32_t frames);
  Result timestamp(int64_t* position, int64_t* time_ns);
  Result set_playback(const PlaybackParameters& wanted);
  PlaybackParameters playback_parameters();

  bool callback_active() const { return p.has_callback() && (state == kStarting || state == kStarted); }
  int64_t frames_written();
  int64_t frames_read();

  Parameters p;
  int32_t burst = 0;
  bool privacy_sensitive = false;
  std::atomic<int32_t> state{kUninitialized};
  std::shared_ptr<audio::ClientTrack> track;  // from open() on

 private:
  bool in_callback() const;
  void set_state(int32_t to);
  Result stop_locked();
  void update_state();
  void advance_state();
  // From the track's thread.
  size_t more_data(uint8_t* data, size_t size);
  int32_t call(uint8_t* data, int32_t frames);
  int32_t call_by_blocks(uint8_t* data, int32_t frames, bool* stopped);

  std::mutex lock;
  std::condition_variable changed;
  std::mutex changed_lock;
  std::atomic<bool> callbacks_enabled{false};
  std::atomic<uint32_t> callback_thread{0};
  std::atomic<uint32_t> position_when_starting{0}, position_when_pausing{0};
  PlaybackParameters playback;  // guarded by `lock`

  std::mutex counters;
  FrameCounter written, read, timestamped;

  // FixedBlockReader, for setFramesPerDataCallback. Its thread's, but for flush().
  std::mutex block_lock;
  std::vector<uint8_t> block;
  int32_t block_position = 0, block_frames = 0;
  uint64_t block_epoch = 0;

  size_t frame_size = 0;
  std::shared_ptr<Stream> self;
};

}  // namespace aa::bridge::aaudio
