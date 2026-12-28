#pragma once
// A stream of libaaudio (AAudioStream*), as frameworks/av/media/libaaudio/src/legacy has it at android-17.0.0_r1: an
// output on a track of opensles_track.h (AudioStreamTrack on an AudioTrack, aaudio_output.cpp), an input on a recording
// of opensles_record.h (AudioStreamRecord on an AudioRecord, aaudio_input.cpp). There is no MMAP path.
//
// Locks: `lock` (mStreamMutex) orders the changes of state, then `counters` the frame counts, then the
// track's or the recording's own. None is held while the application is called, so its data callback may use any
// stream; what AAudio refuses there (starting, stopping or closing the stream it is called for) is refused here.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "framework-bridge/aaudio_types.h"
#include "framework-bridge/audio_flinger.h"

namespace aa::bridge::aaudio {

struct PlaybackParameters {
  int32_t fallback = 2 /* FAIL, as AudioTrack has it */, stretch = 0;
  float pitch = 1, speed = 1;
};
// What the device itself takes or gives.
struct Hardware {
  int32_t sample_rate, channels, format;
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
  // The request, completed with what does not depend on the device.
  explicit Stream(const Parameters& request);
  virtual ~Stream() = default;
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;

  Result start();
  Result pause();
  Result flush();
  Result stop();
  Result release();
  Result close();
  Result wait_for_change(int32_t from, int32_t* next, int64_t timeout_ns);
  // What only one of the two directions does.
  virtual int32_t read(void*, int32_t, int64_t) { return kErrorUnimplemented; }
  virtual int32_t write(const void*, int32_t, int64_t) { return kErrorUnimplemented; }
  virtual Result set_playback(const PlaybackParameters&) { return kErrorIllegalArgument; }
  virtual Result playback_parameters(PlaybackParameters&) { return kErrorIllegalArgument; }

  virtual int32_t set_buffer_size(int32_t frames) = 0;
  virtual int32_t buffer_size() = 0;
  virtual int32_t xruns() = 0;
  virtual Result timestamp(int64_t* position, int64_t* time_ns) = 0;
  virtual int64_t frames_written() = 0;
  virtual int64_t frames_read() = 0;
  virtual Hardware hardware() const = 0;

  // The state for the application, which sees nothing else once the device is gone.
  int32_t shown_state() const { return disconnected ? int32_t(kDisconnected) : state.load(); }
  bool callback_active() const { return p.has_callback() && (state == kStarting || state == kStarted); }

  Parameters p;
  int32_t burst = 0;
  bool privacy_sensitive = false;
  std::vector<int32_t> devices;  // the ports of the audio devices it goes through

 protected:
  virtual bool can_pause() const { return true; }  // and flush
  // Called with `lock`, in a state that allows it.
  virtual Result do_start() = 0;
  virtual Result do_pause() { return kErrorUnimplemented; }
  virtual Result do_flush() { return kErrorUnimplemented; }
  virtual Result do_stop() = 0;
  // Called without: no callback runs after it.
  virtual void do_close() = 0;
  // processCommands: the changes of state that follow the device.
  virtual void advance_state() = 0;

  void set_state(int32_t to);
  // From what was seen: a request made meanwhile is not undone.
  void become(int32_t from, int32_t to);
  // updateStateMachine: while the callback runs, its thread does it.
  void update_state();
  // The device is gone; `tell`: the error callback says so.
  void disconnect(bool tell);
  // Calls the application's data callback: the frames it gave or took, counted, or a negative value when it wants to stop.
  int32_t call(void* data, int32_t frames, FrameCounter& count);
  // What a data callback that wants to stop does.
  void stop_from_callback();

  std::mutex lock;
  std::atomic<int32_t> state{kUninitialized};
  std::atomic<bool> disconnected{false};
  std::atomic<bool> callbacks_enabled{false};
  std::mutex counters;
  FrameCounter written, read_count, timestamped;
  std::vector<uint8_t> block;  // for setFramesPerDataCallback: that many frames, else empty
  size_t frame_size = 0;

 private:
  bool in_callback() const;
  Result stop_locked();

  std::condition_variable changed;
  std::mutex changed_lock;
  std::atomic<uint32_t> callback_thread{0};
  std::shared_ptr<Stream> self;
};

audio::Format format_of(int32_t format);
// An open stream, or null and the error.
std::shared_ptr<Stream> open_output(const Parameters& request, Result& error);
std::shared_ptr<Stream> open_input(const Parameters& request, Result& error);

}  // namespace aa::bridge::aaudio
