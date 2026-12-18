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
// Not done: ALooper_pollOnce and ALooper_pollAll (a looper of a thread without a Java Looper,
// made by ALooper_prepare, accepts descriptors whose callbacks never run), the identifiers of
// descriptors added without a callback (refused, as by a Java Looper: it does not allow them).
#include <winsock2.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "bionic/internal.h"
#include "common/linux_net.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

// android/looper.h.
constexpr int kPrepareAllowNonCallbacks = 1;
constexpr int kEventInput = 1, kEventOutput = 2, kEventError = 4, kEventHangup = 8, kEventInvalid = 16;

using Callback = int(AA_SYSV*)(int fd, int events, void* data);

struct Looper {
  intptr_t queue = 0;  // the bridge's MessageQueue; 0 for a looper of a thread without one
  bool allow_non_callbacks = false;
  std::atomic<int> refs{1};
};

struct Registration {
  Looper* looper;
  int fd;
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
          p.events = short(((r.events & kEventInput) ? POLLRDNORM : 0) | ((r.events & kEventOutput) ? POLLWRNORM : 0));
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
    if (fds.back().revents) {
      char drain[64];
      while (::recv(SOCKET(g_wake[0]), drain, sizeof drain, 0) > 0) {
      }
    }
    for (size_t i = 0; i < watched.size(); ++i) {
      short r = fds[i].revents;
      if (!r) continue;
      int events = ((r & (POLLRDNORM | POLLRDBAND)) && (watched[i].events & kEventInput) ? kEventInput : 0) |
                   ((r & POLLWRNORM) && (watched[i].events & kEventOutput) ? kEventOutput : 0) |
                   ((r & POLLERR) ? kEventError : 0) | ((r & POLLHUP) ? kEventHangup : 0) |
                   ((r & POLLNVAL) ? kEventInvalid : 0);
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
                    process().post_to_looper(looper->queue, [=] { dispatch(looper, fd, serial, events); });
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
  Registration r{l, fd, events, callback, data, g_next_serial++, file};
  g_registrations.insert_or_assign({l, fd}, r);
  wake_watcher();
  return 1;
}

// ALooper_removeFd: 1 when the descriptor was watched, 0 otherwise.
int AA_SYSV bi_alooper_remove_fd(Looper* l, int fd) {
  if (!l) return -1;
  std::lock_guard<std::mutex> guard(g_lock);
  if (g_registrations.erase({l, fd}) == 0) return 0;
  wake_watcher();
  return 1;
}

// ALooper_wake: the Looper's thread returns from its poll (a callback that does nothing).
void AA_SYSV bi_alooper_wake(Looper* l) {
  if (l && l->queue && process().post_to_looper) process().post_to_looper(l->queue, [] {});
}

}  // namespace

void add_looper(Table& t) {
  t["ALooper_forThread"] = addr(&bi_alooper_for_thread);
  t["ALooper_prepare"] = addr(&bi_alooper_prepare);
  t["ALooper_acquire"] = addr(&bi_alooper_acquire);
  t["ALooper_release"] = addr(&bi_alooper_release);
  t["ALooper_addFd"] = addr(&bi_alooper_add_fd);
  t["ALooper_removeFd"] = addr(&bi_alooper_remove_fd);
  t["ALooper_wake"] = addr(&bi_alooper_wake);
}

}  // namespace aa::bionic
