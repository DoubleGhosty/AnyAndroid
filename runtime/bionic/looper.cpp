// libandroid's ALooper (android/looper.h) on the threads' Java Loopers.
//
// On Android an ALooper is the native Looper behind a thread's MessageQueue: a descriptor added by
// ALooper_addFd is watched by the epoll of MessageQueue.nativePollOnce, and its callback runs on
// the Looper's thread, between messages. Here a thread's MessageQueue is the bridge's
// (Process::current_looper), and one watcher thread waits in WSAPoll on the descriptors every
// ALooper watches (sockets, pipes, eventfds: their host_socket()); when one is ready, its
// callback is handed to the queue's thread (Process::post_to_looper), which runs it from its
// poll. A descriptor waits for its callback to return before it is watched again; a callback
// that returns 0 is removed, as Looper::pollInner does. ALOOPER_EVENT_ERROR and _HANGUP are
// always reported.
//
// A thread without a Java Looper (android_native_app_glue's) polls its looper itself:
// ALooper_pollOnce and ALooper_pollAll wait in WSAPoll on the looper's own descriptors, run their
// callbacks or return the identifier of one added without a callback, as Looper::pollOnce does.
// Not done: the Java messages of a thread that has a Java Looper do not end its ALooper_pollOnce.
#include <winsock2.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "bionic/internal.h"
#include "common/clock.h"
#include "common/linux_net.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

// android/looper.h.
constexpr int kPrepareAllowNonCallbacks = 1;
constexpr int kPollWake = -1, kPollCallback = -2, kPollTimeout = -3, kPollError = -4;
constexpr int kEventInput = 1, kEventOutput = 2, kEventError = 4, kEventHangup = 8, kEventInvalid = 16;

using Callback = int(AA_SYSV*)(int fd, int events, void* data);

struct Looper {
  intptr_t queue = 0;  // the bridge's MessageQueue; 0 for a looper of a thread without one
  bool allow_non_callbacks = false;
  std::atomic<int> refs{1};
  // ALooper_pollOnce: a byte in `wake` ends its wait, to return ALOOPER_POLL_WAKE when `woken` or
  // to look again at the descriptors. `ready` (used by the polling thread) holds the ones without
  // a callback that the last wait found ready, returned one by one.
  std::atomic<bool> woken{false};
  uintptr_t wake[2] = {uintptr_t(INVALID_SOCKET), uintptr_t(INVALID_SOCKET)};  // made under g_lock
  struct Ready {
    int ident, fd, events;
    void* data;
  };
  std::deque<Ready> ready;
  // run_on_looper: work by its due time, under g_lock (a looper without a Java queue).
  std::multimap<int64_t, std::function<void()>> timed;
};

struct Registration {
  Looper* looper;
  int fd;
  int ident;
  int events;
  Callback callback;
  void* data;
  uint64_t serial;
  std::weak_ptr<vfs::OpenFile> file;
  bool in_flight = false;  // its callback was handed to the looper's thread and has not returned
};

std::mutex g_lock;
std::map<intptr_t, Looper*> g_queue_loopers;  // loopers live as long as the process
std::map<std::pair<Looper*, int>, Registration> g_registrations;
uint64_t g_next_serial = 1;
uintptr_t g_wake[2] = {uintptr_t(INVALID_SOCKET), uintptr_t(INVALID_SOCKET)};
bool g_watcher_started = false;
thread_local Looper* t_native_looper = nullptr;

void wake_watcher() {
  char one = 1;
  if (g_wake[1] != uintptr_t(INVALID_SOCKET)) ::send(SOCKET(g_wake[1]), &one, 1, 0);
}

// The thread in ALooper_pollOnce on `l` looks again at what it waits for.
void wake_poll(Looper* l) {
  char one = 1;
  if (l->wake[1] != uintptr_t(INVALID_SOCKET)) ::send(SOCKET(l->wake[1]), &one, 1, 0);
}

short poll_events(int events) {
  return short(((events & kEventInput) ? POLLRDNORM : 0) | ((events & kEventOutput) ? POLLWRNORM : 0));
}

// The ALOOPER_EVENT_* of what WSAPoll found, among those `wanted`; errors are always reported.
int looper_events(short r, int wanted) {
  return ((r & (POLLRDNORM | POLLRDBAND)) && (wanted & kEventInput) ? kEventInput : 0) |
         ((r & POLLWRNORM) && (wanted & kEventOutput) ? kEventOutput : 0) | ((r & POLLERR) ? kEventError : 0) |
         ((r & POLLHUP) ? kEventHangup : 0) | ((r & POLLNVAL) ? kEventInvalid : 0);
}

void drain(uintptr_t socket) {
  char bytes[64];
  while (::recv(SOCKET(socket), bytes, sizeof bytes, 0) > 0) {
  }
}

void watch();

// Called with g_lock held.
bool start_watcher() {
  if (g_watcher_started) return true;
  if (!loopback_socket_pair(g_wake)) return false;
  u_long on = 1;
  ioctlsocket(SOCKET(g_wake[0]), FIONBIO, &on);
  g_watcher_started = true;
  std::thread(watch).detach();
  return true;
}

// The callback of a ready descriptor, on its looper's thread.
void dispatch(Looper* looper, int fd, uint64_t serial, int events) {
  Callback callback = nullptr;
  void* data = nullptr;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    auto it = g_registrations.find({looper, fd});
    if (it == g_registrations.end() || it->second.serial != serial) return;
    callback = it->second.callback;
    data = it->second.data;
  }
  int keep = callback(fd, events, data);
  {
    std::lock_guard<std::mutex> guard(g_lock);
    auto it = g_registrations.find({looper, fd});
    if (it != g_registrations.end() && it->second.serial == serial) {
      if (keep == 0) g_registrations.erase(it);
      else it->second.in_flight = false;
    }
  }
  wake_watcher();
}

void watch() {
  for (;;) {
    struct Watched {
      Looper* looper;
      int fd;
      uint64_t serial;
      int events;
      std::shared_ptr<vfs::OpenFile> file;
    };
    std::vector<Watched> watched;
    std::vector<WSAPOLLFD> fds;
    {
      std::lock_guard<std::mutex> guard(g_lock);
      for (auto it = g_registrations.begin(); it != g_registrations.end();) {
        auto file = it->second.file.lock();
        if (!file) {  // its descriptor was closed: epoll forgets it on Android
          it = g_registrations.erase(it);
          continue;
        }
        Registration& r = it->second;
        if (!r.in_flight && r.looper->queue != 0) {
          WSAPOLLFD p{};
          p.fd = SOCKET(file->host_socket());
          p.events = poll_events(r.events);
          fds.push_back(p);
          watched.push_back(Watched{r.looper, r.fd, r.serial, r.events, std::move(file)});
        }
        ++it;
      }
    }
    WSAPOLLFD wake{};
    wake.fd = SOCKET(g_wake[0]);
    wake.events = POLLRDNORM;
    fds.push_back(wake);
    // A bounded wait: a descriptor closed meanwhile is noticed within it.
    if (WSAPoll(fds.data(), ULONG(fds.size()), 500) <= 0) continue;
    if (fds.back().revents) drain(g_wake[0]);
    for (size_t i = 0; i < watched.size(); ++i) {
      short r = fds[i].revents;
      if (!r) continue;
      int events = looper_events(r, watched[i].events);
      if (!events) continue;
      {
        std::lock_guard<std::mutex> guard(g_lock);
        auto it = g_registrations.find({watched[i].looper, watched[i].fd});
        if (it == g_registrations.end() || it->second.serial != watched[i].serial || it->second.in_flight) continue;
        it->second.in_flight = true;
      }
      Looper* looper = watched[i].looper;
      int fd = watched[i].fd;
      uint64_t serial = watched[i].serial;
      bool posted = process().post_to_looper &&
                    process().post_to_looper(looper->queue, 0, [=] { dispatch(looper, fd, serial, events); });
      if (!posted) {  // the Looper quit: its descriptors go with it
        std::lock_guard<std::mutex> guard(g_lock);
        auto it = g_registrations.find({looper, fd});
        if (it != g_registrations.end() && it->second.serial == serial) g_registrations.erase(it);
      }
    }
  }
}

Looper* AA_SYSV bi_alooper_for_thread() {
  intptr_t queue = process().current_looper ? process().current_looper() : 0;
  if (queue == 0) return t_native_looper;
  std::lock_guard<std::mutex> guard(g_lock);
  Looper*& l = g_queue_loopers[queue];
  if (!l) {
    l = new Looper;
    l->queue = queue;
  }
  return l;
}

// ALooper_prepare: the thread's looper (its Java Looper's), or a new one for a thread without.
Looper* AA_SYSV bi_alooper_prepare(int opts) {
  if (Looper* l = bi_alooper_for_thread()) return l;
  t_native_looper = new Looper;
  t_native_looper->allow_non_callbacks = (opts & kPrepareAllowNonCallbacks) != 0;
  return t_native_looper;
}

void AA_SYSV bi_alooper_acquire(Looper* l) {
  if (l) l->refs.fetch_add(1);
}
void AA_SYSV bi_alooper_release(Looper* l) {
  if (l) l->refs.fetch_sub(1);  // kept: a Looper outlives its references while its thread lives
}

// ALooper_addFd: 1, or -1 for a descriptor that cannot be watched or a missing callback.
int AA_SYSV bi_alooper_add_fd(Looper* l, int fd, int ident, int events, Callback callback, void* data) {
  if (!l || fd < 0) return -1;
  if (!callback && (!l->allow_non_callbacks || ident < 0)) return -1;
  int saved = error_number();
  auto file = on_vfs<std::shared_ptr<vfs::OpenFile>>(nullptr, [&](vfs::Vfs& v) { return v.open_file(fd); });
  error_number() = saved;
  if (!file || file->host_socket() < 0) return -1;  // epoll_ctl would refuse it (EPERM)
  std::lock_guard<std::mutex> guard(g_lock);
  if (!start_watcher()) return -1;
  Registration r{l, fd, callback ? kPollCallback : ident, events, callback, data, g_next_serial++, file};
  g_registrations.insert_or_assign({l, fd}, r);
  wake_watcher();
  wake_poll(l);
  return 1;
}

// ALooper_removeFd: 1 when the descriptor was watched, 0 otherwise.
int AA_SYSV bi_alooper_remove_fd(Looper* l, int fd) {
  if (!l) return -1;
  std::lock_guard<std::mutex> guard(g_lock);
  if (g_registrations.erase({l, fd}) == 0) return 0;
  wake_watcher();
  wake_poll(l);
  return 1;
}

// ALooper_wake: the Looper's thread returns from its poll (a callback that does nothing).
void AA_SYSV bi_alooper_wake(Looper* l) {
  if (!l) return;
  if (l->queue && process().post_to_looper) process().post_to_looper(l->queue, 0, [] {});
  l->woken = true;
  std::lock_guard<std::mutex> guard(g_lock);
  wake_poll(l);
}

// Looper::pollInner: waits up to `timeout` ms (negative: for ever), runs the callbacks of the ready
// descriptors, keeps the others in l->ready.
int poll_inner(Looper* l, int timeout) {
  using Clock = std::chrono::steady_clock;
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeout < 0 ? 0 : timeout);
  l->ready.clear();
  for (;;) {
    int64_t next_timed = INT64_MAX;
    std::vector<Registration> watched;
    std::vector<std::shared_ptr<vfs::OpenFile>> files;
    std::vector<WSAPOLLFD> fds;
    {
      std::lock_guard<std::mutex> guard(g_lock);
      if (l->wake[0] == uintptr_t(INVALID_SOCKET)) {
        if (!loopback_socket_pair(l->wake)) return kPollError;
        u_long on = 1;
        ioctlsocket(SOCKET(l->wake[0]), FIONBIO, &on);
      }
      if (!l->timed.empty()) next_timed = l->timed.begin()->first;
      for (auto it = g_registrations.lower_bound({l, 0}); it != g_registrations.end() && it->first.first == l;) {
        auto file = it->second.file.lock();
        if (!file) {  // closed: epoll forgets it
          it = g_registrations.erase(it);
          continue;
        }
        if (!it->second.in_flight) {
          WSAPOLLFD p{};
          p.fd = SOCKET(file->host_socket());
          p.events = poll_events(it->second.events);
          fds.push_back(p);
          watched.push_back(it->second);
          files.push_back(std::move(file));
        }
        ++it;
      }
    }
    WSAPOLLFD wake{};
    wake.fd = SOCKET(l->wake[0]);
    wake.events = POLLRDNORM;
    fds.push_back(wake);
    // A bounded wait: a descriptor closed meanwhile is noticed within it.
    int64_t wait = 500;
    if (l->woken) {
      wait = 0;
    } else if (timeout >= 0) {
      const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
      wait = left < 0 ? 0 : left < wait ? left : wait;
    }
    if (next_timed != INT64_MAX) {  // rounded up: not before it is due
      const int64_t left = (next_timed - clock::monotonic_nanos() + 999999) / 1000000;
      wait = left < 0 ? 0 : left < wait ? left : wait;
    }
    if (WSAPoll(fds.data(), ULONG(fds.size()), INT(wait)) < 0) return kPollError;
    if (fds.back().revents) drain(l->wake[0]);
    int result = l->woken.exchange(false) ? kPollWake : 0;
    std::vector<std::function<void()>> due;
    {
      std::lock_guard<std::mutex> guard(g_lock);
      const auto end = l->timed.upper_bound(clock::monotonic_nanos());
      for (auto it = l->timed.begin(); it != end; it = l->timed.erase(it)) due.push_back(std::move(it->second));
    }
    for (const auto& work : due) work();
    if (!due.empty()) result = kPollCallback;
    for (size_t i = 0; i < watched.size(); ++i) {
      const Registration& r = watched[i];
      const int events = fds[i].revents ? looper_events(fds[i].revents, r.events) : 0;
      if (!events) continue;
      if (!r.callback) {
        l->ready.push_back({r.ident, r.fd, events, r.data});
        if (result == 0) result = kPollWake;
        continue;
      }
      {
        std::lock_guard<std::mutex> guard(g_lock);
        auto it = g_registrations.find({l, r.fd});
        if (it == g_registrations.end() || it->second.serial != r.serial || it->second.in_flight) continue;
        it->second.in_flight = true;
      }
      dispatch(l, r.fd, r.serial, events);
      result = kPollCallback;
    }
    if (result != 0) return result;
    if (timeout >= 0 && Clock::now() >= deadline) return kPollTimeout;
  }
}

// ALooper_pollOnce: ALOOPER_POLL_WAKE, _CALLBACK, _TIMEOUT, _ERROR, or the identifier (>= 0) of a
// ready descriptor added without a callback, with its number, events and data.
int AA_SYSV bi_alooper_poll_once(int timeout, int* out_fd, int* out_events, void** out_data) {
  Looper* l = bi_alooper_for_thread();
  if (!l) fatal("ALooper_pollOnce: no looper for this thread");  // Android dereferences a null Looper
  int result = 0;
  for (;;) {
    if (!l->ready.empty()) {
      const Looper::Ready r = l->ready.front();
      l->ready.pop_front();
      if (out_fd) *out_fd = r.fd;
      if (out_events) *out_events = r.events;
      if (out_data) *out_data = r.data;
      return r.ident;
    }
    if (result != 0) {
      if (out_fd) *out_fd = 0;
      if (out_events) *out_events = 0;
      if (out_data) *out_data = nullptr;
      return result;
    }
    result = poll_inner(l, timeout);
  }
}

// ALooper_pollAll: the same until something other than callbacks ends the wait.
int AA_SYSV bi_alooper_poll_all(int timeout, int* out_fd, int* out_events, void** out_data) {
  using Clock = std::chrono::steady_clock;
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeout < 0 ? 0 : timeout);
  for (;;) {
    int result = bi_alooper_poll_once(timeout, out_fd, out_events, out_data);
    if (result != kPollCallback) return result;
    if (timeout > 0) {
      const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
      if (left <= 0) return kPollTimeout;
      timeout = int(left);
    } else if (timeout == 0) {
      return kPollTimeout;
    }
  }
}

}  // namespace

void* looper_for_thread() { return bi_alooper_for_thread(); }

bool run_on_looper(void* looper, int64_t due, std::function<void()> work) {
  auto* l = static_cast<Looper*>(looper);
  if (l->queue) return process().post_to_looper && process().post_to_looper(l->queue, due, std::move(work));
  std::lock_guard<std::mutex> guard(g_lock);
  l->timed.emplace(due, std::move(work));
  wake_poll(l);
  return true;
}

void add_looper(Table& t) {
  t["ALooper_forThread"] = addr(&bi_alooper_for_thread);
  t["ALooper_prepare"] = addr(&bi_alooper_prepare);
  t["ALooper_acquire"] = addr(&bi_alooper_acquire);
  t["ALooper_release"] = addr(&bi_alooper_release);
  t["ALooper_addFd"] = addr(&bi_alooper_add_fd);
  t["ALooper_removeFd"] = addr(&bi_alooper_remove_fd);
  t["ALooper_wake"] = addr(&bi_alooper_wake);
  t["ALooper_pollOnce"] = addr(&bi_alooper_poll_once);
  t["ALooper_pollAll"] = addr(&bi_alooper_poll_all);
}

}  // namespace aa::bionic
