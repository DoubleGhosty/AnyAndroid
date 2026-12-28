// android::AudioRecord for native code: see opensles_record.h.
#include "framework-bridge/opensles_record.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdarg>
#include <utility>

#include <windows.h>

#include "framework-bridge/native_symbols.h"

namespace aa::bridge::audio {

namespace {

// AudioFlinger's bounds for a recording, and what it would not find room for.
constexpr uint32_t kMinRate = 4000, kMaxRate = 192000;
constexpr size_t kMaxBufferBytes = 32 << 20;
constexpr std::chrono::milliseconds kRetry{10};  // AudioRecord's WAIT_PERIOD_MS

// The services of the system, for the application this native code belongs to.
class SystemPolicy final : public InputPolicy {
 public:
  int32_t open(const InputRequest& request, InputClient& client) override {
    int32_t status = kInputError;
    with_native_runtime([&](rt::Runtime& rt) { status = input_open(rt, request, client); });
    return status;
  }
  int32_t start(const InputClient& client) override {
    int32_t status = kInputInvalidOperation;
    with_native_runtime([&](rt::Runtime& rt) { status = input_start(rt, client); });
    return status;
  }
  void started(const InputClient& client) override {
    with_native_runtime([&](rt::Runtime& rt) { input_started(rt, client); });
  }
  void stop(const InputClient& client) override {
    with_native_runtime([&](rt::Runtime& rt) { input_stop(rt, client); });
  }
  void release(const InputClient& client) override {
    with_native_runtime([&](rt::Runtime& rt) { input_release(rt, client); });
  }
};

std::atomic<InputPolicy*> replaced_policy{nullptr};

InputPolicy& policy() {
  static SystemPolicy system;
  InputPolicy* other = replaced_policy;
  return other ? *other : system;
}

[[gnu::format(printf, 1, 2)]] void log_record(const char* format, ...) {
  va_list args;
  va_start(args, format);
  log_native(6, "AudioRecord", format, args);
  va_end(args);
}

}  // namespace

void set_input_policy(InputPolicy* other) { replaced_policy = other; }

std::shared_ptr<ClientRecord> ClientRecord::create(const InputRequest& request, size_t frame_count, Callbacks callbacks,
                                                   std::shared_ptr<void> owner, int32_t& status) {
  RecordParams params;
  params.sample_rate = request.sample_rate;
  params.channels = uint32_t(std::popcount(request.channel_mask & ~kIndexMask));
  params.index_mask = request.index_mask ? request.channel_mask : 0;
  params.format = request.format;
  status = kInputBadValue;
  if (params.sample_rate < kMinRate || params.sample_rate > kMaxRate || params.channels == 0) return nullptr;
  size_t notification = 0;
  params.frame_count = record_frame_count(params.sample_rate, frame_count, notification);
  status = kInputError;
  if (params.frame_count > kMaxBufferBytes / (params.channels * bytes_per_sample(params.format))) return nullptr;

  auto client = std::make_shared<ClientRecord>();
  status = policy().open(request, client->client_);
  if (status != kInputOk) {
    log_record("createRecord_l: no input for source %d (status %d); recording needs the RECORD_AUDIO permission", request.source, status);
    return nullptr;
  }
  params.port = client->client_.port;
  client->record_ = std::make_unique<Record>(params);
  client->callbacks_ = std::move(callbacks);
  client->notification_frames_ = notification;
  client->record_->set_listener([signal = client->signal_] { signal->notify(); });
  const Callbacks& c = client->callbacks_;
  if (c.more_data || c.marker || c.new_position || c.overrun || c.dead) {
    client->data_ = std::make_unique<uint8_t[]>(notification * client->record_->frame_size());
    client->thread_ = start_native_thread("AudioRecord", [client, owner = std::move(owner)] { client->run(); });
    if (!client->thread_) {
      client->destroy();
      status = kInputError;
      return nullptr;
    }
  }
  return client;
}

bool ClientRecord::on_callback_thread() const { return thread_id_ == GetCurrentThreadId(); }

void ClientRecord::destroy() {
  int64_t thread;
  {
    std::lock_guard<std::mutex> order(order_);
    if (destroyed_) return;
    destroyed_ = true;
    if (active_) stop_ordered();
    policy().release(client_);
    thread = std::exchange(thread_, 0);
  }
  record_->set_listener(nullptr);
  {
    std::lock_guard<std::mutex> guard(signal_->lock);
    signal_->quit = true;
  }
  signal_->notify();
  if (thread) end_native_thread(thread, on_callback_thread());
}

int32_t ClientRecord::start() {
  std::lock_guard<std::mutex> order(order_);
  if (destroyed_) return kInputInvalidOperation;
  if (active_) {
    if (!record_->dead()) return kInputOk;
    stop_ordered();  // the device went away while it recorded
  }
  if (const int32_t status = policy().start(client_); status != kInputOk) return status;
  if (!record_->start()) {
    policy().stop(client_);
    return kInputInvalidOperation;
  }
  {
    std::lock_guard<std::mutex> guard(data_lock_);
    recording_++;
    active_ = true;
  }
  policy().started(client_);
  signal_->notify();
  return kInputOk;
}

void ClientRecord::stop() {
  std::lock_guard<std::mutex> order(order_);
  if (active_) stop_ordered();
}

void ClientRecord::stop_ordered() {
  {
    std::lock_guard<std::mutex> guard(data_lock_);
    active_ = false;
  }
  record_->stop();
  policy().stop(client_);
}

int32_t ClientRecord::read(uint8_t* data, size_t bytes, bool blocking) {
  constexpr int kWaitMs = 100;
  const size_t frame = record_->frame_size();
  size_t done = 0;
  while (done + frame <= bytes) {
    const size_t n = record_->read(data + done, bytes - done);
    done += n;
    if (n != 0) continue;
    if (record_->dead()) return done != 0 ? int32_t(done) : kInputDeadObject;
    if (!blocking || !active_) break;
    record_->wait(1, kWaitMs);
  }
  return int32_t(done);
}

// AudioRecord::processAudioBuffer, once per signal.
void ClientRecord::run() {
  thread_id_ = GetCurrentThreadId();
  uint64_t seen = 0;
  bool retry = false, told_dead = false;
  for (;;) {
    {
      std::unique_lock<std::mutex> guard(signal_->lock);
      const auto due = [&] { return signal_->quit || signal_->count != seen; };
      if (retry) {
        signal_->changed.wait_for(guard, kRetry, due);
      } else {
        signal_->changed.wait(guard, due);
      }
      if (signal_->quit) return;
      seen = signal_->count;
    }
    for (const RecordEvent& event : record_->take_events()) {
      const auto& call = event.kind == RecordEvent::Kind::kMarker        ? callbacks_.marker
                         : event.kind == RecordEvent::Kind::kNewPosition ? callbacks_.new_position
                                                                         : callbacks_.overrun;
      if (call) call();
    }
    // Of a device that is gone, nothing more is to come.
    retry = callbacks_.more_data && !give() && !record_->dead();
    const bool dead = active_ && record_->dead();
    if (dead && !told_dead && callbacks_.dead) callbacks_.dead();
    told_dead = dead;
  }
}

// The periods that are there; false when the application takes nothing for now.
bool ClientRecord::give() {
  const size_t period = notification_frames_ * record_->frame_size();
  for (;;) {
    {
      std::lock_guard<std::mutex> guard(data_lock_);
      if (!active_) return true;
      if (held_recording_ != recording_) {  // what is left of another recording is dropped
        held_recording_ = recording_;
        taken_ = held_ = 0;
      }
      if (taken_ == held_) {
        if (record_->available() < notification_frames_) return true;
        held_ = record_->read(data_.get(), period);
        taken_ = 0;
        if (held_ == 0) return true;
      }
    }
    const size_t n = callbacks_.more_data(data_.get() + taken_, held_ - taken_);
    if (n == 0) return false;
    taken_ += std::min(n, held_ - taken_);
  }
}

}  // namespace aa::bridge::audio
