#pragma once
// The ALooper of an NDK library: calls the application back, in order, on a thread of its own, which is one of the shims'
// since what it runs is native code. Without the runtime's lock.
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "bionic/bionic.h"
#include "common/log.h"
#include "elf/elf_loader.h"  // AA_SYSV

namespace aa::bridge {

class CallbackThread : public std::enable_shared_from_this<CallbackThread> {
 public:
  void post(std::function<void()> event) {
    std::lock_guard<std::mutex> guard(lock_);
    if (quit_) return;
    events_.push_back(std::move(event));
    if (!started_) {
      using Start = void* AA_SYSV(void*);
      auto* self = new std::shared_ptr<CallbackThread>(shared_from_this());
      auto* create = reinterpret_cast<int(AA_SYSV*)(int64_t*, const void*, Start*, void*)>(bionic::lookup("pthread_create"));
      started_ = create && create(&thread_, nullptr, &run, self) == 0;
      if (!started_) {
        delete self;
        events_.clear();
        log::error("ALooper", "Failed to start the looper");
        return;
      }
    }
    changed_.notify_all();
  }

  // No callback once it returns, other than the one it is called from.
  void stop() {
    std::deque<std::function<void()>> dropped;  // ends without the lock: what it holds may be the last of its kind
    bool own = false;
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (quit_) return;
      quit_ = true;
      dropped.swap(events_);
      if (!started_) return;
      own = id_ == std::this_thread::get_id();
    }
    changed_.notify_all();
    if (own) {
      if (auto* detach = reinterpret_cast<int(AA_SYSV*)(int64_t)>(bionic::lookup("pthread_detach"))) detach(thread_);
    } else if (auto* join = reinterpret_cast<int(AA_SYSV*)(int64_t, void**)>(bionic::lookup("pthread_join"))) {
      join(thread_, nullptr);
    }
  }

 private:
  static void* AA_SYSV run(void* data) {
    std::unique_ptr<std::shared_ptr<CallbackThread>> given(static_cast<std::shared_ptr<CallbackThread>*>(data));
    const std::shared_ptr<CallbackThread> self = *given;
    given.reset();
    std::unique_lock<std::mutex> guard(self->lock_);
    self->id_ = std::this_thread::get_id();
    for (;;) {
      self->changed_.wait(guard, [&] { return self->quit_ || !self->events_.empty(); });
      if (self->quit_) return nullptr;
      auto event = std::move(self->events_.front());
      self->events_.pop_front();
      guard.unlock();
      event();
      event = nullptr;
      guard.lock();
    }
  }

  std::mutex lock_;
  std::condition_variable changed_;
  std::deque<std::function<void()>> events_;
  bool started_ = false, quit_ = false;
  int64_t thread_ = 0;  // its pthread_t
  std::thread::id id_;
};

}  // namespace aa::bridge
