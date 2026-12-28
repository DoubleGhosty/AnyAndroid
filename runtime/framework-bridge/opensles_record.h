#pragma once
// The client side of a recording for native code: what libOpenSLES and libaaudio use of android::AudioRecord
// (frameworks/av/media/libaudioclient/AudioRecord.cpp, android-17.0.0_r1), over audio_capture.h's Record and the
// audio policy, which wants the RECORD_AUDIO permission and decides whether the recording hears silence.
//
// With callbacks, a thread of the recording's own ("AudioRecord", as opensles_track.h makes its own) gives the data a
// notification period at a time, and tells the marker, the position updates, the overruns and the loss of the device.
// What the application did not take of a period is given again: at once, or 10 ms later when it took nothing. No lock
// of this class is held while it calls: the application may call anything from there.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

#include "framework-bridge/audio_capture.h"
#include "framework-bridge/audio_input.h"
#include "framework-bridge/opensles_track.h"

namespace aa::bridge::audio {

// The services of the system a recording asks; the results are audio_input.h's kInput*.
class InputPolicy {
 public:
  virtual ~InputPolicy() = default;
  virtual int32_t open(const InputRequest& request, InputClient& client) = 0;
  virtual int32_t start(const InputClient& client) = 0;
  virtual void started(const InputClient& client) = 0;
  virtual void stop(const InputClient& client) = 0;
  virtual void release(const InputClient& client) = 0;
};
// Replaces the system's, for a library that runs without a framework (unit tests); null: the system's again.
void set_input_policy(InputPolicy* policy);

class ClientRecord : public std::enable_shared_from_this<ClientRecord> {
 public:
  struct Callbacks {
    // Takes up to `size` bytes; returns how many it did.
    std::function<size_t(uint8_t* data, size_t size)> more_data;
    std::function<void()> marker, new_position, overrun;
    std::function<void()> dead;  // the device went away
  };

  // `frame_count`: 0 for the least. Without `more_data`, the owner calls read(). `owner` is kept until the callbacks'
  // thread ends. Null and the error when the policy refuses.
  static std::shared_ptr<ClientRecord> create(const InputRequest& request, size_t frame_count, Callbacks callbacks,
                                              std::shared_ptr<void> owner, int32_t& status);
  // Gives the input back. No callback runs after its return, but for the one it is called from.
  void destroy();
  bool on_callback_thread() const;

  // Drops what was not read; waits for the device. 0 or an error of kInput*.
  int32_t start();
  void stop();
  // From start() to stop(), the device lost or not.
  bool active() const { return active_; }
  // Whole frames: the bytes read, or kInputDeadObject. Blocking: until all are there or it no longer records.
  int32_t read(uint8_t* data, size_t bytes, bool blocking);

  // Frames recorded since the last start.
  uint32_t position() const { return record_->position(); }
  // The same and when the last one was; false before the first.
  bool timestamp(int64_t& position, int64_t& when) const { return record_->timestamp(position, when); }
  // 0: none.
  void set_marker(uint32_t frame) { record_->set_marker(frame); }
  void set_update_period(uint32_t frames) { record_->set_update_period(frames); }

  size_t frame_count() const { return record_->params().frame_count; }
  size_t notification_frames() const { return notification_frames_; }
  const InputClient& client() const { return client_; }

 private:
  void run();
  bool give();
  void stop_ordered();

  std::unique_ptr<Record> record_;
  std::shared_ptr<ClientSignal> signal_ = std::make_shared<ClientSignal>();
  Callbacks callbacks_;
  InputClient client_;
  size_t notification_frames_ = 0;

  std::mutex order_;  // one start, stop or destroy at a time; held while the services are called
  bool destroyed_ = false;
  int64_t thread_ = 0;  // pthread_t

  // Taken after `order_`, for no longer than a copy: what the callbacks' thread reads belongs to one recording.
  std::mutex data_lock_;
  std::atomic<bool> active_{false};
  uint64_t recording_ = 0;  // counts them

  // The callbacks' thread's.
  std::unique_ptr<uint8_t[]> data_;
  size_t taken_ = 0, held_ = 0;  // bytes of data_
  uint64_t held_recording_ = 0;
  std::atomic<uint32_t> thread_id_{0};
};

}  // namespace aa::bridge::audio
