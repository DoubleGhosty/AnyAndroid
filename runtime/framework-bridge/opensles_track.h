#pragma once
// The client side of an output track for native code: what libOpenSLES and libaaudio use of
// android::AudioTrack (frameworks/av/media/libaudioclient/AudioTrack.cpp), over audio_flinger.h's Track.
//
// The client's state is its own: stop() makes the track STOPPED at once, with a position of 0, while the
// mixer still plays what the buffer holds; the position starts again from 0 at the next start(), and the
// marker and the update period with it. flush() does nothing while the track is active. stop() of a
// paused track drops its buffer.
//
// With callbacks, a thread of the track's own ("AudioTrack", made by the shims' pthread_create so that
// the application's code finds what a thread of its own has) asks for data each time a notification
// period of the buffer is free, and tells the marker, the position updates and the underruns. No lock of
// the mixer's or of this class is held while it calls: the application may call anything from there.
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

#include "framework-bridge/audio_flinger.h"

namespace aa::bridge::audio {

// A line of the log of a native library, `priority` being ANDROID_LOG_*.
void log_native(int priority, const char* tag, const char* format, va_list args);
// Runs `body` on a detached thread made by the shims' pthread_create; false when there is none.
bool run_native_thread(const char* name, std::function<void()> body);
// The same on a thread that end_native_thread ends (a pthread_t); 0 when there is none.
int64_t start_native_thread(const char* name, std::function<void()> body);
// Waits for the end of the thread, or only lets it go when it is the caller's own.
void end_native_thread(int64_t thread, bool own);

// What the engine tells a client: it outlives the client, whose listener may still be running.
struct ClientSignal {
  std::mutex lock;
  std::condition_variable changed;
  uint64_t count = 0;
  bool quit = false;
  void notify();
};

class ClientTrack : public std::enable_shared_from_this<ClientTrack> {
 public:
  struct Callbacks {
    // Fills up to `size` bytes; returns how many it did. 0: nothing for now, asked again a period later.
    std::function<size_t(uint8_t* data, size_t size)> more_data;
    std::function<void()> marker, new_position, underrun;
  };
  enum class State { kStopped, kActive, kPaused, kFlushed };

  // Without `more_data`, the owner calls write(). `owner` is kept until the callbacks' thread ends.
  // Null when that thread cannot be made.
  static std::shared_ptr<ClientTrack> create(const TrackParams& params, size_t notification_frames,
                                             Callbacks callbacks, std::shared_ptr<void> owner);
  // Leaves the output. No callback runs after its return, but for the one it is called from.
  void destroy();
  bool on_callback_thread() const;

  void start();
  void stop();
  void pause();
  void flush();
  State state() const;
  // Frames played since the last start from STOPPED or FLUSHED; 0 in these two states.
  uint32_t position() const;
  // The position and when it was reached (CLOCK_MONOTONIC, nanoseconds); false when stopped, or before the first frame.
  bool timestamp(uint32_t& position, int64_t& when) const;
  // Frames taken. Blocking: until all are, or the track is no longer active.
  size_t write(const uint8_t* data, size_t frames, bool blocking);

  // 0: none.
  void set_marker(uint32_t frame);
  void set_update_period(uint32_t frames);
  void set_volume(float left, float right) { track_->set_volume(left, right); }
  void set_sample_rate(uint32_t rate) { track_->set_sample_rate(rate); }
  void set_buffer_size(size_t frames) { track_->set_buffer_size(frames); }
  size_t buffer_size() const { return track_->buffer_size(); }
  uint32_t underruns() const { return track_->underrun_events(); }

 private:
  void run();
  bool pull(uint8_t* data);
  void restart_position_locked(uint32_t base);

  std::shared_ptr<Track> track_;
  std::shared_ptr<ClientSignal> signal_ = std::make_shared<ClientSignal>();
  Callbacks callbacks_;
  size_t notification_frames_ = 0;
  mutable std::mutex lock_;  // the fields below; taken before the track's own
  State state_ = State::kStopped;
  uint32_t base_ = 0;  // the track's head where the position is 0
  uint32_t marker_ = 0, period_ = 0;
  uint64_t epoch_ = 0;  // counts the flushes: data asked for before one is dropped
  bool destroyed_ = false;
  int64_t thread_ = 0;  // pthread_t
  std::atomic<uint32_t> thread_id_{0};
};

}  // namespace aa::bridge::audio
