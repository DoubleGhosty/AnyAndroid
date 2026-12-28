// android::AudioTrack for native code: see opensles_track.h.
#include "framework-bridge/opensles_track.h"

#include <algorithm>
#include <cstdio>
#include <utility>
#include <vector>

#include <windows.h>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"  // AA_SYSV

namespace aa::bridge::audio {

namespace {

using Start = void* AA_SYSV(void*);

template <typename Fn>
Fn* shim(const char* name) {
  return reinterpret_cast<Fn*>(bionic::lookup(name));
}

void* AA_SYSV run_body(void* data) {
  const std::unique_ptr<std::function<void()>> body(static_cast<std::function<void()>*>(data));
  (*body)();
  return nullptr;
}

bool create_thread(int64_t* thread, std::function<void()> body) {
  auto data = std::make_unique<std::function<void()>>(std::move(body));
  if (shim<int AA_SYSV(int64_t*, const void*, Start*, void*)>("pthread_create")(thread, nullptr, &run_body, data.get()) != 0) {
    return false;
  }
  data.release();
  return true;
}

}  // namespace

void log_native(int priority, const char* tag, const char* format, va_list args) {
  char line[512];
  std::vsnprintf(line, sizeof line, format, args);
  shim<int AA_SYSV(int, const char*, const char*)>("__android_log_write")(priority, tag, line);
}

bool run_native_thread(const char* name, std::function<void()> body) {
  // It names itself: once started, it may end before this function goes on.
  auto named = [name, body = std::move(body)] {
    shim<int AA_SYSV(int64_t, const char*)>("pthread_setname_np")(shim<int64_t AA_SYSV()>("pthread_self")(), name);
    body();
  };
  int64_t thread = 0;
  if (!create_thread(&thread, std::move(named))) return false;
  shim<int AA_SYSV(int64_t)>("pthread_detach")(thread);
  return true;
}

int64_t start_native_thread(const char* name, std::function<void()> body) {
  int64_t thread = 0;
  if (!create_thread(&thread, std::move(body))) return 0;
  shim<int AA_SYSV(int64_t, const char*)>("pthread_setname_np")(thread, name);
  return thread;
}

void end_native_thread(int64_t thread, bool own) {
  if (own) {
    shim<int AA_SYSV(int64_t)>("pthread_detach")(thread);
  } else {
    shim<int AA_SYSV(int64_t, void**)>("pthread_join")(thread, nullptr);
  }
}

void ClientSignal::notify() {
  {
    std::lock_guard<std::mutex> guard(lock);
    count++;
  }
  changed.notify_all();
}

std::shared_ptr<ClientTrack> ClientTrack::create(const TrackParams& params, size_t notification_frames,
                                                 Callbacks callbacks, std::shared_ptr<void> owner) {
  auto client = std::make_shared<ClientTrack>();
  client->track_ = create_track(params);
  client->callbacks_ = std::move(callbacks);
  client->notification_frames_ = std::max<size_t>(1, notification_frames);
  client->track_->set_notify_free(client->callbacks_.more_data ? client->notification_frames_ : 1);
  client->track_->set_event_listener([signal = client->signal_] { signal->notify(); });
  if (client->callbacks_.more_data) {
    client->thread_ = start_native_thread("AudioTrack", [client, owner = std::move(owner)] { client->run(); });
    if (!client->thread_) {
      client->destroy();
      return nullptr;
    }
  }
  return client;
}

bool ClientTrack::on_callback_thread() const { return thread_id_ == GetCurrentThreadId(); }

void ClientTrack::destroy() {
  int64_t thread;
  {
    std::lock_guard<std::mutex> guard(lock_);
    if (destroyed_) return;
    destroyed_ = true;
    state_ = State::kStopped;
    thread = std::exchange(thread_, 0);
  }
  release_track(track_);
  {
    std::lock_guard<std::mutex> guard(signal_->lock);
    signal_->quit = true;
  }
  signal_->notify();
  if (thread) end_native_thread(thread, on_callback_thread());
}

// AudioTrack::processAudioBuffer, once per signal.
void ClientTrack::run() {
  thread_id_ = GetCurrentThreadId();
  std::vector<uint8_t> data(notification_frames_ * track_->frame_size());
  uint64_t seen = 0;
  uint32_t underruns = 0;
  for (;;) {
    {
      std::unique_lock<std::mutex> guard(signal_->lock);
      signal_->changed.wait(guard, [&] { return signal_->quit || signal_->count != seen; });
      if (signal_->quit) return;
      seen = signal_->count;
    }
    for (const TrackEvent& event : track_->take_events()) {
      const auto& call = event.kind == TrackEvent::Kind::kMarker ? callbacks_.marker : callbacks_.new_position;
      if (event.kind != TrackEvent::Kind::kBufferEnd && call) call();
    }
    if (const uint32_t now = track_->underrun_events(); now != underruns) {
      underruns = now;
      if (callbacks_.underrun) callbacks_.underrun();
    }
    while (track_->free_frames() >= notification_frames_ && pull(data.data())) {
    }
  }
}

// One notification period of data, in as many calls as the owner wants; false when it has no more.
bool ClientTrack::pull(uint8_t* data) {
  const size_t frame_size = track_->frame_size();
  for (size_t missing = notification_frames_; missing > 0;) {
    uint64_t epoch;
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (state_ != State::kActive) return false;
      epoch = epoch_;
    }
    const size_t frames = std::min(callbacks_.more_data(data, missing * frame_size) / frame_size, missing);
    if (frames == 0) return false;
    std::lock_guard<std::mutex> guard(lock_);
    if (destroyed_) return false;
    if (epoch == epoch_) track_->write(data, frames * frame_size);
    missing -= frames;
  }
  return true;
}

void ClientTrack::restart_position_locked(uint32_t base) {
  base_ = base;
  track_->set_marker(marker_ ? base_ + marker_ : 0);
  track_->set_update_period(period_);
}

void ClientTrack::start() {
  {
    std::lock_guard<std::mutex> guard(lock_);
    if (destroyed_ || state_ == State::kActive) return;
    if (state_ != State::kPaused) restart_position_locked(track_->position());
    state_ = State::kActive;
    track_->start();
  }
  signal_->notify();
}

void ClientTrack::stop() {
  {
    std::lock_guard<std::mutex> guard(lock_);
    if (destroyed_ || (state_ != State::kActive && state_ != State::kPaused)) return;
    track_->stop();
    if (state_ == State::kPaused) {
      track_->flush();
      epoch_++;
    }
    state_ = State::kStopped;
  }
  signal_->notify();
}

void ClientTrack::pause() {
  {
    std::lock_guard<std::mutex> guard(lock_);
    if (destroyed_ || state_ != State::kActive) return;
    track_->pause();
    state_ = State::kPaused;
  }
  signal_->notify();
}

void ClientTrack::flush() {
  std::lock_guard<std::mutex> guard(lock_);
  if (destroyed_ || state_ == State::kActive) return;
  track_->flush(true);
  epoch_++;
  state_ = State::kFlushed;
}

ClientTrack::State ClientTrack::state() const {
  std::lock_guard<std::mutex> guard(lock_);
  return state_;
}

uint32_t ClientTrack::position() const {
  std::lock_guard<std::mutex> guard(lock_);
  if (state_ == State::kStopped || state_ == State::kFlushed) return 0;
  return track_->position() - base_;
}

bool ClientTrack::timestamp(uint32_t& position, int64_t& when) const {
  std::lock_guard<std::mutex> guard(lock_);
  if (state_ == State::kStopped || state_ == State::kFlushed || !track_->timestamp(position, when)) return false;
  position -= base_;
  return position != 0;
}

size_t ClientTrack::write(const uint8_t* data, size_t frames, bool blocking) {
  const size_t frame_size = track_->frame_size();
  size_t done = 0;
  for (;;) {
    uint64_t seen;
    {
      std::lock_guard<std::mutex> guard(signal_->lock);
      seen = signal_->count;
    }
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (destroyed_) return done;
      done += track_->write(data + done * frame_size, (frames - done) * frame_size) / frame_size;
      if (done == frames || !blocking || state_ != State::kActive) return done;
    }
    std::unique_lock<std::mutex> guard(signal_->lock);
    signal_->changed.wait(guard, [&] { return signal_->quit || signal_->count != seen; });
  }
}

void ClientTrack::set_marker(uint32_t frame) {
  std::lock_guard<std::mutex> guard(lock_);
  marker_ = frame;
  track_->set_marker(frame ? base_ + frame : 0);
}

void ClientTrack::set_update_period(uint32_t frames) {
  std::lock_guard<std::mutex> guard(lock_);
  period_ = frames;
  track_->set_update_period(frames);
}

}  // namespace aa::bridge::audio
