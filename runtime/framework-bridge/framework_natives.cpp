// Native methods of AOSP's framework.jar (G3) used by its basic services:
// logging, clocks, tracing, message queues (Looper), system properties,
// process and Binder calling identity. In Android they live in
// libandroid_runtime.so, libutils and liblog.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "bionic/bionic.h"
#include "common/clock.h"
#include "common/linux_net.h"
#include "common/log.h"
#include "common/text.h"
#include "common/thread_name.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/camera_metadata.h"
#include "framework-bridge/camera_pictures.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/motion_event.h"
#include "framework-bridge/sqlite_bridge.h"
#include "image/aosp.h"
#include "vfs/vfs.h"

#include <windows.h>

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;

using aa::clock::monotonic_nanos;

int64_t thread_cpu_nanos() {
  FILETIME created, exited, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0;
  auto ticks = [](const FILETIME& f) { return (int64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
  return (ticks(kernel) + ticks(user)) * 100;
}

int64_t process_cpu_millis() {
  FILETIME created, exited, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
  auto ticks = [](const FILETIME& f) { return (int64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
  return (ticks(kernel) + ticks(user)) / 10000;
}

// --- android.util.Log, android.os.Trace, SystemClock -------------------------------------------

std::optional<std::string> property(const std::string& key);

void register_log_clock_trace(rt::NativeRegistry& r) {
  const char* log = "Landroid/util/Log;";
  r.bind(log, "println_native", "(IILjava/lang/String;Ljava/lang/String;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    constexpr int32_t kLogIdMax = 8, kEPERM = 1;
    if (a.h(3) == kNull) rt.throw_new("Ljava/lang/NullPointerException;", "println needs a message");
    if (a.i32(0) < 0 || a.i32(0) >= kLogIdMax) rt.throw_new("Ljava/lang/NullPointerException;", "bad bufID");
    static const char levels[] = "??VDIWEA";
    int32_t prio = a.i32(1);
    std::string tag = a.h(2) ? rt.string_utf8(a.h(2)) : "";
    if (!bionic::log_is_loggable(prio, tag, 2 /* ANDROID_LOG_VERBOSE */, property)) return rt::ret_int(-kEPERM);
    char level = prio >= 0 && prio < 8 ? levels[prio] : '?';
    aa::log::write_standard(2, std::string(1, level) + "/" + tag + ": " + rt.string_utf8(a.h(3)) + "\n");
    return rt::ret_int(1);
  }, S::kPartial, "journal écrit sur la sortie d'erreur (format logcat)");
  r.bind(log, "isLoggable", "(Ljava/lang/String;I)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(a.h(0) != kNull && bionic::log_is_loggable(a.i32(1), rt.string_utf8(a.h(0)), 4 /* ANDROID_LOG_INFO */, property));
  });
  r.bind(log, "logger_entry_max_payload_native", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return 4068; });

  // EventLog: binary events (logcat -b events), kept in AnyAndroid's debug log
  // as "tag [values]"; the result is the size of liblog's binary encoding.
  const char* events = "Landroid/util/EventLog;";
  struct Event {
    std::string text;
    int32_t size = 4;  // the tag
    void add(const std::string& v, int32_t payload) {
      text += (text.empty() ? "" : ",") + v;
      size += 1 + payload;  // type byte and value
    }
  };
  auto write_event = [](int32_t tag, const Event& e, bool list) -> uint64_t {
    log::debug("eventlog", std::to_string(tag) + (list ? " [" : " ") + e.text + (list ? "]" : ""));
    return rt::ret_int(e.size + (list ? 2 : 0));
  };
  r.bind(events, "writeEvent", "(II)I", [write_event](Runtime&, NativeArgs& a) -> uint64_t {
    Event e;
    e.add(std::to_string(a.i32(1)), 4);
    return write_event(a.i32(0), e, false);
  }, S::kPartial, "événement tenu dans le journal de débogage");
  r.bind(events, "writeEvent", "(IJ)I", [write_event](Runtime&, NativeArgs& a) -> uint64_t {
    Event e;
    e.add(std::to_string(a.i64(1)), 8);
    return write_event(a.i32(0), e, false);
  }, S::kPartial, "événement tenu dans le journal de débogage");
  r.bind(events, "writeEvent", "(IF)I", [write_event](Runtime&, NativeArgs& a) -> uint64_t {
    Event e;
    e.add(std::to_string(a.f32(1)), 4);
    return write_event(a.i32(0), e, false);
  }, S::kPartial, "événement tenu dans le journal de débogage");
  r.bind(events, "writeEvent", "(ILjava/lang/String;)I", [write_event](Runtime& rt, NativeArgs& a) -> uint64_t {
    Event e;
    std::string s = a.h(1) ? rt.string_utf8(a.h(1)) : "NULL";
    e.add(s, 4 + int32_t(s.size()));
    return write_event(a.i32(0), e, false);
  }, S::kPartial, "événement tenu dans le journal de débogage");
  r.bind(events, "writeEvent", "(I[Ljava/lang/Object;)I", [write_event](Runtime& rt, NativeArgs& a) -> uint64_t {
    Event e;
    if (a.h(1) != kNull) {
      rt::ArrayObject& arr = rt.array(a.h(1), "Object[]");
      for (uint32_t i = 0; i < arr.length; ++i) {
        Handle v;
        std::memcpy(&v, &arr.data[size_t(i) * 4], 4);
        rt::Object* o = rt.object(v);
        std::string cls = o ? o->klass->java_name() : "";
        rt::Field* value = o ? find_field(o->klass, "value", cls == "java.lang.Long" ? "J" : cls == "java.lang.Float" ? "F" : "I") : nullptr;
        if (!o) {
          e.add("NULL", 8);
        } else if (cls == "java.lang.String") {
          std::string s = rt.string_utf8(v);
          e.add(s, 4 + int32_t(s.size()));
        } else if (cls == "java.lang.Integer" && value) {
          e.add(std::to_string(int32_t(o->fields.at(value->slot))), 4);
        } else if (cls == "java.lang.Long" && value) {
          e.add(std::to_string(int64_t(uint64_t(o->fields.at(value->slot)) | uint64_t(o->fields.at(value->slot + 1)) << 32)), 8);
        } else if (cls == "java.lang.Float" && value) {
          float f;
          uint32_t bits = o->fields.at(value->slot);
          std::memcpy(&f, &bits, 4);
          e.add(std::to_string(f), 4);
        } else {
          e.add("(" + cls + ")", 4);  // liblog writes other objects as their toString
        }
      }
    }
    return write_event(a.i32(0), e, true);
  }, S::kPartial, "événement tenu dans le journal de débogage");

  // DebugStore: the crash-diagnostics ring buffer of framework events, kept in
  // AnyAndroid's debug log (the attribute lists are not copied).
  const char* store = "Lcom/android/internal/os/DebugStore;";
  static std::atomic<int64_t> next_event{1};
  r.bind(store, "recordEventNative", "(Ljava/lang/String;Ljava/util/List;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    log::debug("debugstore", a.h(0) ? rt.string_utf8(a.h(0)) : "?");
    return 0;
  }, S::kPartial, "événement tenu dans le journal de débogage");
  r.bind(store, "beginEventNative", "(Ljava/lang/String;Ljava/util/List;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t id = next_event++;
    log::debug("debugstore", "début " + std::to_string(id) + " " + (a.h(0) ? rt.string_utf8(a.h(0)) : "?"));
    return rt::ret_long(id);
  }, S::kPartial, "événement tenu dans le journal de débogage");
  r.bind(store, "endEventNative", "(JLjava/util/List;)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    log::debug("debugstore", "fin " + std::to_string(a.i64(0)));
    return 0;
  }, S::kPartial, "événement tenu dans le journal de débogage");

  const char* stats = "Landroid/util/StatsLog;";
  r.bind(stats, "writeImpl", "([BII)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; }, S::kStub,
         "écriture des métriques StatsLog ignorée");

  const char* clock = "Landroid/os/SystemClock;";
  r.bind(clock, "uptimeMillis", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(monotonic_nanos() / 1000000); });
  r.bind(clock, "uptimeNanos", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(monotonic_nanos()); });
  r.bind(clock, "elapsedRealtime", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(monotonic_nanos() / 1000000); });
  r.bind(clock, "elapsedRealtimeNanos", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(monotonic_nanos()); });
  r.bind(clock, "currentThreadTimeMillis", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(thread_cpu_nanos() / 1000000); });
  r.bind(clock, "currentThreadTimeMicro", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(thread_cpu_nanos() / 1000); });
  r.bind(clock, "currentTimeMicro", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    auto now = std::chrono::system_clock::now().time_since_epoch();
    return rt::ret_long(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
  });

  // Perfetto data sources (ProtoLog, window tracing...): there is no tracing
  // service, so a data source registers but never gets an instance to write
  // to; its trace loop never runs.
  const char* ds = "Landroid/tracing/perfetto/DataSource;";
  static auto* sources = new HandleTable<std::string>(0x1113);  // never destroyed
  static const int64_t source_free = register_free_function([](int64_t h) { sources->remove(h); });
  r.bind(ds, "nativeCreate", "(Landroid/tracing/perfetto/DataSource;Ljava/lang/String;)J",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           std::string name = a.h(1) ? rt.string_utf8(a.h(1)) : "";
           return rt::ret_long(sources->add(std::make_shared<std::string>(std::move(name))));
         }, S::kPartial, "pas de service de traçage : jamais d'instance active");
  r.bind(ds, "nativeGetFinalizer", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(source_free); });
  r.bind(ds, "nativeRegisterDataSource", "(JIZZZ[B)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; }, S::kPartial,
         "pas de service de traçage : jamais d'instance active");
  r.bind(ds, "nativePerfettoDsTraceIterateBegin", "(J)Z", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(ds, "nativeFlushAll", "(J)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind("Landroid/tracing/perfetto/Producer;", "nativePerfettoProducerInit", "(II)V",
         [](Runtime&, NativeArgs&) -> uint64_t { return 0; }, S::kPartial, "pas de service de traçage");

  // Tracing (Perfetto/atrace) is not available: tags are never enabled.
  const char* trace = "Landroid/os/Trace;";
  auto noop = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  for (const auto& [name, sig] : std::initializer_list<std::pair<const char*, const char*>>{
           {"nativeAsyncTraceBegin", "(JLjava/lang/String;I)V"}, {"nativeAsyncTraceEnd", "(JLjava/lang/String;I)V"},
           {"nativeAsyncTraceForTrackBegin", "(JLjava/lang/String;Ljava/lang/String;I)V"},
           {"nativeAsyncTraceForTrackEnd", "(JLjava/lang/String;I)V"}, {"nativeInstant", "(JLjava/lang/String;)V"},
           {"nativeInstantForTrack", "(JLjava/lang/String;Ljava/lang/String;)V"}, {"nativeIsTagEnabled", "(J)Z"},
           {"nativeRegisterWithPerfetto", "()V"}, {"nativeSetAppTracingAllowed", "(Z)V"},
           {"nativeSetTracingEnabled", "(Z)V"}, {"nativeTraceBegin", "(JLjava/lang/String;)V"},
           {"nativeTraceCounter", "(JLjava/lang/String;J)V"}, {"nativeTraceEnd", "(J)V"}}) {
    r.bind(trace, name, sig, noop, S::kPartial, "traçage désactivé");
  }
}

// --- android.os.MessageQueue (Looper) -------------------------------------------------------------
//
// ART's NativeMessageQueue waits on epoll with an eventfd for nativeWake().
// Here a queue remembers the thread polling it; the wait is a LockSupport-
// style park of that thread (the GIL is released), nativeWake() unparks it.

// A native callback that pollOnce runs once its deadline passes, as
// Looper::pollOnce runs the callbacks of the descriptors it watches (the
// vsync of DisplayEventReceiver).
struct NativeTimer {
  int64_t deadline;  // monotonic nanoseconds
  std::function<void(Runtime&)> fire;
};

struct NativeQueue {
  std::mutex lock;
  Handle poller = kNull;  // java.lang.Thread blocked in nativePollOnce
  bool polling = false;
  bool woken = false;  // wake requested before or during the poll
  std::vector<NativeTimer> timers;
  // MessageQueue.addOnFileDescriptorEventListener: the descriptors the Looper watches, with their
  // MessageQueue event mask (EVENT_INPUT 1, EVENT_OUTPUT 2, EVENT_ERROR 4).
  std::map<int32_t, int32_t> fd_events;
};

// The queue the calling OS thread made (nativeInit runs in Looper.prepare, on the Looper's
// thread), as Looper::getForThread: what libandroid's ALooper_prepare and ALooper_forThread find.
thread_local int64_t t_thread_queue = 0;

std::vector<std::unique_ptr<NativeQueue>>& queues() {
  static std::vector<std::unique_ptr<NativeQueue>> table;
  return table;
}

NativeQueue& queue(Runtime& rt, int64_t ptr) {
  auto& t = queues();
  if (ptr <= 0 || uint64_t(ptr) > t.size() || !t[size_t(ptr - 1)]) {
    rt.throw_new("Ljava/lang/IllegalStateException;", "file de messages native invalide");
  }
  return *t[size_t(ptr - 1)];
}

// Runs the timers of q whose deadline has passed, in deadline order; true if any ran.
bool run_due_timers(Runtime& rt, NativeQueue& q) {
  std::vector<NativeTimer> due;
  int64_t now = monotonic_nanos();
  {
    std::lock_guard<std::mutex> guard(q.lock);
    for (auto it = q.timers.begin(); it != q.timers.end();) {
      if (it->deadline <= now) {
        due.push_back(std::move(*it));
        it = q.timers.erase(it);
      } else {
        ++it;
      }
    }
  }
  std::stable_sort(due.begin(), due.end(), [](const auto& a, const auto& b) { return a.deadline < b.deadline; });
  for (auto& t : due) t.fire(rt);  // may call into Java (and post messages)
  return !due.empty();
}

int64_t next_timer(NativeQueue& q) {
  std::lock_guard<std::mutex> guard(q.lock);
  int64_t next = INT64_MAX;
  for (const auto& t : q.timers) next = std::min(next, t.deadline);
  return next;
}

}  // namespace

int64_t current_message_queue() { return t_thread_queue; }

void post_queue_callback(rt::Runtime& rt, int64_t queue_ptr, int64_t deadline, std::function<void(rt::Runtime&)> fn) {
  NativeQueue& q = queue(rt, queue_ptr);
  Handle poller = kNull;
  bool polling = false;
  {
    std::lock_guard<std::mutex> guard(q.lock);
    q.timers.push_back({deadline, std::move(fn)});
    polling = q.polling;
    poller = q.poller;
  }
  if (polling && poller != kNull) rt.unpark(poller);  // to wait for the new deadline
}

namespace {

namespace lx = ::aa::linuxnet::lx;

// NativeMessageQueue::handleEvent for the ready watched descriptors of the queue, on its looper
// thread: MessageQueue.dispatchEvents(fd, events) with the Looper's events folded as AOSP does
// (input, output; error, hang-up and invalid as EVENT_ERROR), then its answer as the new mask (0:
// removed). A descriptor epoll would refuse is dropped, as Looper::addFd fails. True if any ran.
bool dispatch_fd_events(Runtime& rt, int64_t ptr, Handle message_queue) {
  std::vector<std::pair<int32_t, int16_t>> watched;
  {
    NativeQueue& q = queue(rt, ptr);
    std::lock_guard<std::mutex> guard(q.lock);
    for (const auto& [fd, ev] : q.fd_events) {
      int16_t poll = int16_t(((ev & 1) ? lx::kPollIn : 0) | ((ev & 2) ? lx::kPollOut : 0));
      watched.emplace_back(fd, poll);
    }
  }
  if (watched.empty() || message_queue == kNull) return false;
  std::vector<int32_t> revents;
  rt.run_blocking([&] { revents = poll_watched_now(watched); });
  bool ran = false;
  for (size_t i = 0; i < watched.size(); ++i) {
    int32_t fd = watched[i].first, re = revents[i];
    if (re < 0) {
      aa::log::print_error("E/MessageQueue: Error adding epoll events for fd %d: Operation not permitted\n", fd);
      NativeQueue& q = queue(rt, ptr);
      std::lock_guard<std::mutex> guard(q.lock);
      q.fd_events.erase(fd);
      continue;
    }
    int32_t events = ((re & lx::kPollIn) ? 1 : 0) | ((re & lx::kPollOut) ? 2 : 0) |
                     ((re & (lx::kPollErr | lx::kPollHup | lx::kPollNval)) ? 4 : 0);
    if (events == 0) continue;
    int32_t next = int32_t(rt.call_virtual(message_queue, "dispatchEvents", "(II)I", {uint32_t(fd), uint32_t(events)}));
    ran = true;
    NativeQueue& q = queue(rt, ptr);
    std::lock_guard<std::mutex> guard(q.lock);
    // Unchanged if the listener changed it meanwhile (setFileDescriptorEvents from dispatchEvents).
    if (next == 0) {
      q.fd_events.erase(fd);
    } else {
      q.fd_events[fd] = next;
    }
  }
  return ran;
}

bool has_watched_fds(Runtime& rt, int64_t ptr) {
  NativeQueue& q = queue(rt, ptr);
  std::lock_guard<std::mutex> guard(q.lock);
  return !q.fd_events.empty();
}

void register_message_queue(rt::NativeRegistry& r) {
  const char* mq = "Landroid/os/MessageQueue;";
  r.bind(mq, "nativeInit", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    queues().push_back(std::make_unique<NativeQueue>());
    t_thread_queue = int64_t(queues().size());
    return uint64_t(queues().size());
  });
  r.bind(mq, "nativeDestroy", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    int64_t ptr = a.i64(0);
    if (ptr > 0 && uint64_t(ptr) <= queues().size()) queues()[size_t(ptr - 1)].reset();
    if (t_thread_queue == ptr) t_thread_queue = 0;
    return 0;
  });
  // Instance method: argument 0 is the MessageQueue.
  // Waits for a wake, the timeout, or the deadline of a native callback, which
  // it then runs; returns so that MessageQueue.next looks at its messages.
  r.bind(mq, "nativePollOnce", "(JI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t ptr = a.i64(1);
    int32_t timeout = a.i32(3);
    {
      NativeQueue& q = queue(rt, ptr);
      bool was_woken = false;
      {
        std::lock_guard<std::mutex> guard(q.lock);
        was_woken = q.woken;
        if (was_woken) q.woken = false;
      }
      if (was_woken) {
        run_due_timers(rt, q);
        return 0;
      }
      if (run_due_timers(rt, q)) return 0;
    }
    if (dispatch_fd_events(rt, ptr, a.h(0)) || timeout == 0) return 0;
    const int64_t deadline = timeout < 0 ? INT64_MAX : monotonic_nanos() + int64_t(timeout) * 1000000;
    while (true) {
      NativeQueue& q = queue(rt, ptr);  // again: callbacks may create queues
      int64_t wake_at = std::min(deadline, next_timer(q));
      // Watched descriptors are looked at every 10 ms (no epoll over Winsock and the VFS).
      bool watching = has_watched_fds(rt, ptr);
      if (watching) wake_at = std::min(wake_at, monotonic_nanos() + 10'000'000);
      int64_t remaining = wake_at == INT64_MAX ? 0 : wake_at - monotonic_nanos();
      if (wake_at != INT64_MAX && remaining <= 0) {
        run_due_timers(rt, q);
        break;
      }
      {
        std::lock_guard<std::mutex> guard(q.lock);
        q.poller = rt.current_thread_peer();
        q.polling = true;
      }
      rt.park_current(false, remaining);  // relative nanoseconds, 0 = until unparked
      NativeQueue& after = queue(rt, ptr);
      bool after_woken = false;
      {
        std::lock_guard<std::mutex> guard(after.lock);
        after.polling = false;
        after_woken = after.woken;
        if (after_woken) after.woken = false;
      }
      if (after_woken) {
        run_due_timers(rt, after);
        break;
      }
      if (run_due_timers(rt, after)) break;
      if (watching && dispatch_fd_events(rt, ptr, a.h(0))) break;
      if (monotonic_nanos() >= deadline) break;
    }
    return 0;
  }, S::kPartial, "rappels natifs à échéance (vsync) ; descripteurs surveillés toutes les 10 ms");
  r.bind(mq, "nativeWake", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    NativeQueue& q = queue(rt, a.i64(0));
    Handle poller = kNull;
    bool polling = false;
    {
      std::lock_guard<std::mutex> guard(q.lock);
      q.woken = true;
      polling = q.polling;
      poller = q.poller;
    }
    if (polling && poller != kNull) rt.unpark(poller);
    return 0;
  });
  r.bind(mq, "nativeIsPolling", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    NativeQueue& q = queue(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(q.lock);
    return rt::ret_bool(q.polling);
  });
  // NativeMessageQueue::setFileDescriptorEvents: the Looper watches the descriptor for these
  // events (0: no longer), looked at by nativePollOnce, which is woken to take it into account.
  r.bind(mq, "nativeSetFileDescriptorEvents", "(JII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    NativeQueue& q = queue(rt, a.i64(0));
    int32_t fd = a.i32(2), events = a.i32(3);
    Handle poller = kNull;
    bool polling = false;
    {
      std::lock_guard<std::mutex> guard(q.lock);
      if (events == 0) {
        q.fd_events.erase(fd);
      } else {
        q.fd_events[fd] = events;
      }
      polling = q.polling;
      poller = q.poller;
    }
    if (polling && poller != kNull) rt.unpark(poller);
    return 0;
  }, S::kPartial, "descripteurs surveillés toutes les 10 ms (sockets et tubes)");
  r.bind(mq, "nativeSetSkipEpollWaitForZeroTimeout", "(J)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
}

// --- android.os.SystemProperties ---------------------------------------------------------------------
//
// Read from the build.prop files of the system image (through the VFS), plus
// an honest identity for the emulated device: AnyAndroid never presents
// itself as a certified device (ADR-002 guardrails).

struct PropertyStore {
  bool loaded = false;
  std::map<std::string, std::string> values;
  std::vector<std::string> keys;  // handles returned by native_find (index + 1)
};

PropertyStore& properties() {
  static PropertyStore store;
  if (!store.loaded) {
    store.loaded = true;
    for (const char* file : {"/system/etc/prop.default", "/system/build.prop", "/system_ext/etc/build.prop",
                             "/product/etc/build.prop", "/vendor/build.prop", "/odm/etc/build.prop"}) {
      try {
        auto data = libcore_vfs().read_file(file, 4u << 20);
        for (auto& [k, v] : image::parse_build_prop(data)) {
          if (!text::starts_with(k, "import")) store.values[k] = v;
        }
      } catch (const vfs::VfsError&) {
        // absent from this image
      }
    }
    // With the AArch64 translator (ADR-013), arm64-v8a after x86_64, as on an x86_64 device with a
    // native bridge (Build.SUPPORTED_64_BIT_ABIS).
#ifdef AA_HAVE_ARM64
    constexpr const char* kAbiList = "x86_64,arm64-v8a";
#else
    constexpr const char* kAbiList = "x86_64";
#endif
    const std::pair<const char*, const char*> device[] = {
        {"ro.product.manufacturer", "AnyAndroid"}, {"ro.product.brand", "anyandroid"},
        {"ro.product.model", "AnyAndroid (Windows)"}, {"ro.product.device", "anyandroid_x86_64"},
        {"ro.product.name", "anyandroid_x86_64"}, {"ro.hardware", "anyandroid"},
        {"ro.product.cpu.abi", "x86_64"}, {"ro.product.cpu.abilist", kAbiList},
        {"ro.product.cpu.abilist64", kAbiList}, {"ro.product.cpu.abilist32", ""},
        {"ro.debuggable", "0"}, {"ro.secure", "1"}, {"ro.boot.hardware", "anyandroid"},
        {"ro.serialno", "unknown"}, {"ro.build.characteristics", "default"},
        // PackageInstaller.Session writes into the descriptor openWrite returns (as with
        // fw.revocable_fd), not through a FileBridge socket: see PackageInstallerService.
        {"fw.revocable_fd", "true"},
        // What the vendor of a phone with 6 GB or more says (phone-xhdpi-6144-dalvik-heap.mk): ActivityManager.getMemoryClass,
        // from which applications size their caches, is 16 MB without.
        {"dalvik.vm.heapstartsize", "16m"}, {"dalvik.vm.heapgrowthlimit", "256m"}, {"dalvik.vm.heapsize", "512m"},
        {"dalvik.vm.heaptargetutilization", "0.5"}, {"dalvik.vm.heapminfree", "8m"}, {"dalvik.vm.heapmaxfree", "32m"}};
    for (const auto& [k, v] : device) store.values[k] = v;  // the device is AnyAndroid, whatever the image says
    // The display's density, as a device's vendor properties give it (DisplayMetrics.DENSITY_DEVICE).
    store.values["ro.sf.lcd_density"] = std::to_string(kDisplayDensityDpi);
    // Generic values from the system partition when the global ones are absent.
    for (const char* k : {"version.sdk", "version.release", "version.codename", "version.incremental", "id",
                          "type", "tags", "fingerprint", "display.id", "version.security_patch"}) {
      std::string global = std::string("ro.build.") + k, sys = std::string("ro.system.build.") + k;
      if (!store.values.count(global) && store.values.count(sys)) store.values[global] = store.values[sys];
    }
    if (const std::string& zone = libcore_config().time_zone; !zone.empty()) store.values["persist.sys.timezone"] = zone;
    if (const std::string& locale = libcore_config().locale; !locale.empty()) store.values["persist.sys.locale"] = locale;
    // AA_SETPROP="key=value;key=value": what `adb shell setprop` would set before the application
    // starts (log.tag.<TAG> for a component's verbose logs, for one). Read-only (ro.) keys refused.
    if (const char* set = std::getenv("AA_SETPROP")) {
      std::string all(set);
      size_t start = 0;
      while (start <= all.size()) {
        size_t end = all.find(';', start);
        std::string item = all.substr(start, end == std::string::npos ? std::string::npos : end - start);
        size_t eq = item.find('=');
        if (eq != std::string::npos && !text::starts_with(item, "ro.")) store.values[item.substr(0, eq)] = item.substr(eq + 1);
        if (end == std::string::npos) break;
        start = end + 1;
      }
    }
  }
  return store;
}

std::optional<std::string> property(const std::string& key) {
  auto& p = properties();
  auto it = p.values.find(key);
  if (it == p.values.end()) return std::nullopt;
  return it->second;
}

std::optional<std::string> property_by_handle(int64_t h) {
  auto& p = properties();
  if (h <= 0 || uint64_t(h) > p.keys.size()) return std::nullopt;
  return property(p.keys[size_t(h - 1)]);
}

bool parse_bool(const std::string& v, bool def) {
  if (v == "1" || v == "y" || v == "yes" || v == "on" || v == "true") return true;
  if (v == "0" || v == "n" || v == "no" || v == "off" || v == "false") return false;
  return def;
}

int64_t parse_long(const std::string& v, int64_t def) {
  try {
    size_t used = 0;
    int64_t x = std::stoll(v, &used, 0);
    return used == v.size() ? x : def;
  } catch (...) {
    return def;
  }
}

void register_system_properties(rt::NativeRegistry& r) {
  const char* sp = "Landroid/os/SystemProperties;";
  r.bind(sp, "native_find", "(Ljava/lang/String;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string key = rt.string_utf8(a.h(0));
    if (!property(key)) return 0;
    auto& p = properties();
    auto it = std::find(p.keys.begin(), p.keys.end(), key);
    if (it != p.keys.end()) return uint64_t(it - p.keys.begin() + 1);
    p.keys.push_back(key);
    return uint64_t(p.keys.size());
  });
  r.bind(sp, "native_get", "(J)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt.new_string_utf8(property_by_handle(a.i64(0)).value_or(""));
  });
  r.bind(sp, "native_get", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto v = property(rt.string_utf8(a.h(0)));
    if (v && !v->empty()) return rt.new_string_utf8(*v);
    return a.h(1);
  });
  r.bind(sp, "native_get_int", "(Ljava/lang/String;I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto v = property(rt.string_utf8(a.h(0)));
    return rt::ret_int(int32_t(v ? parse_long(*v, a.i32(1)) : a.i32(1)));
  });
  r.bind(sp, "native_get_int", "(JI)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    auto v = property_by_handle(a.i64(0));
    return rt::ret_int(int32_t(v ? parse_long(*v, a.i32(2)) : a.i32(2)));
  });
  r.bind(sp, "native_get_long", "(Ljava/lang/String;J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto v = property(rt.string_utf8(a.h(0)));
    return rt::ret_long(v ? parse_long(*v, a.i64(1)) : a.i64(1));
  });
  r.bind(sp, "native_get_long", "(JJ)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    auto v = property_by_handle(a.i64(0));
    return rt::ret_long(v ? parse_long(*v, a.i64(2)) : a.i64(2));
  });
  r.bind(sp, "native_get_boolean", "(Ljava/lang/String;Z)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto v = property(rt.string_utf8(a.h(0)));
    return rt::ret_bool(v ? parse_bool(*v, a.z(1)) : a.z(1));
  });
  r.bind(sp, "native_get_boolean", "(JZ)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    auto v = property_by_handle(a.i64(0));
    return rt::ret_bool(v ? parse_bool(*v, a.z(2)) : a.z(2));
  });
  r.bind(sp, "native_set", "(Ljava/lang/String;Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string key = rt.string_utf8(a.h(0));
    std::string value = a.h(1) ? rt.string_utf8(a.h(1)) : "";
    if (text::starts_with(key, "ro.") && property(key)) {
      rt.throw_new("Ljava/lang/RuntimeException;", "failed to set system property \"" + key + "\" (ro.* déjà défini)");
    }
    properties().values[key] = value;  // process-local
    return 0;
  }, S::kPartial, "propriétés locales au processus");
  r.bind(sp, "native_add_change_callback", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(sp, "native_report_sysprop_change", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
}

// --- android.os.Process, android.os.Binder calling identity ----------------------------------------

// The application's uid (libcore_config: u0_a0, or its manifest's system shared user).
int32_t app_uid() { return libcore_config().uid; }

// Binder calling identity (IPCThreadState). Calls between the application, the host's services
// and the providers of system packages are direct Java calls in one process, so the identity a
// transaction would carry is read from the Java stack: the nearest binder boundary (a method of
// a host service, aa.host.services, or of ContentProvider$Transport), then the code that called
// across it, whose uid is its class loader's (a system package's loader, registered by the
// host's PackageService; any other application code is the application's). Boot classes and
// host classes are transparent. Without a boundary, the uid of the code running (as the
// thread's own identity outside a transaction). clearCallingIdentity sets the thread's identity
// to that code's own uid until restoreCallingIdentity, for the frames of that transaction only:
// a boundary crossed later (above the depth of the clear) starts again from its caller, as a
// new transaction does. Not in system_server alone (ADR-012): its services call each other there,
// without a transaction, and the host code that cleared the identity stays the system.
// The Looper of the thread that is a system package's main thread (never freed: those threads
// live as long as the process).
thread_local rt::GlobalRef* t_process_main_looper = nullptr;
std::mutex g_code_uid_lock;
std::map<Handle, int32_t> g_code_uids;  // class loader -> uid
std::vector<rt::GlobalRef>* g_code_loaders = nullptr;
thread_local int32_t t_cleared_uid = -1;  // -1: not cleared
thread_local uint32_t t_cleared_depth = 0;  // frames on the stack when it was cleared
// What clearCallingIdentity replaced, for restoreCallingIdentity in the same method: one cleared inside another gives back the
// outer one, whose frames go on.
struct Replaced {
  int32_t uid;
  uint32_t depth;
  int64_t token;
  uint32_t cleared_at;  // frames on the stack then
};
thread_local std::vector<Replaced> t_replaced;
thread_local size_t t_replaced_first = 0;  // the earlier ones are those of an interrupted transaction

// Forgets what methods that have returned cleared and never restored.
void settle_identity(size_t frames) {
  while (t_replaced.size() > t_replaced_first && t_replaced.back().cleared_at > frames) {
    t_cleared_uid = t_replaced.back().uid;
    t_cleared_depth = t_replaced.back().depth;
    t_replaced.pop_back();
  }
}

int32_t frame_owner(const rt::Frame& f) {
  const rt::Class* c = f.method ? f.method->owner : nullptr;
  if (!c || c->boot || c->framework || c->host) return -1;
  Handle loader = c->dex_cache ? c->dex_cache->loader : kNull;
  std::lock_guard<std::mutex> guard(g_code_uid_lock);
  auto it = g_code_uids.find(loader);
  return it == g_code_uids.end() ? app_uid() : it->second;
}

bool frame_is_boundary(const rt::Frame& f) {
  const rt::Class* c = f.method ? f.method->owner : nullptr;
  if (!c) return false;
  return c->descriptor.rfind("Laa/host/services/", 0) == 0 || c->descriptor == "Landroid/content/ContentProvider$Transport;";
}

// The uid of the code running at the top of the stack (`from` frames down); below all of it, on
// a binder thread of this process executing a transaction of another process (ADR-011), its
// sender; otherwise this process's: the system's in system_server alone, else the application's.
// `own` asks for that one whatever the thread executes (as clearCallingIdentity sets it).
bool is_system_server() { return libcore_config().is_system_server; }

int32_t running_uid(const std::vector<rt::Frame>& frames, size_t from, bool own = false) {
  for (size_t i = from; i-- > 0;) {
    int32_t owner = frame_owner(frames[i]);
    if (owner >= 0) return owner;
  }
  if (!own && remote_calling_uid() >= 0) return remote_calling_uid();
  return is_system_server() ? 1000 /* Process.SYSTEM_UID */ : app_uid();
}

// Whether only the host's and the framework's code runs above the `depth` first frames.
bool only_system_above(const std::vector<rt::Frame>& frames, size_t depth) {
  return std::none_of(frames.begin() + std::ptrdiff_t(depth), frames.end(), [](const rt::Frame& f) { return frame_owner(f) >= 0; });
}

// The uid a transaction sent to another process carries (ADR-011): the sender process's, as the
// binder driver gives it. The first process is also system_server: a transaction its system
// services send (host code first on the stack, before any application code) is system's.
int32_t outgoing_uid_of(Runtime& rt) {
  rt::VmThread* t = rt.current_thread();
  if (!t || !libcore_config().binder_pipe.empty()) return app_uid();
  for (size_t i = t->frames.size(); i-- > 0;) {
    int32_t owner = frame_owner(t->frames[i]);
    if (owner >= 0) return owner;
    const rt::Class* c = t->frames[i].method ? t->frames[i].method->owner : nullptr;
    if (c && c->host) return 1000;  // Process.SYSTEM_UID
  }
  return app_uid();
}

int32_t calling_uid(Runtime& rt) {
  rt::VmThread* t = rt.current_thread();
  if (!t) return t_cleared_uid >= 0 ? t_cleared_uid : app_uid();
  const std::vector<rt::Frame>& frames = t->frames;
  settle_identity(frames.size());
  size_t boundary = frames.size();
  for (size_t i = frames.size(); i-- > 0;) {
    if (frame_is_boundary(frames[i])) {
      boundary = i;
      break;
    }
  }
  bool in_transaction = boundary < frames.size();
  // A cleared identity holds in the frames of the one that cleared it, below any later boundary.
  if (t_cleared_uid >= 0 && frames.size() >= t_cleared_depth &&
      (!in_transaction || boundary < t_cleared_depth || (is_system_server() && only_system_above(frames, t_cleared_depth)))) {
    return t_cleared_uid;
  }
  // On a binder thread executing another process's transaction (ADR-011), the caller is its
  // sender, whatever code of this process runs since: Binder.transact on a local binder keeps the
  // calling identity (GmsCore relays its authenticator's transactions through its own binders).
  if (!in_transaction && remote_calling_uid() >= 0) return remote_calling_uid();
  return in_transaction ? running_uid(frames, boundary) : running_uid(frames, frames.size());
}

// ADR-006: the process's service manager is AnyAndroid's host object
// aa.host.services.LocalServiceManager, created once. ServiceManager reaches it
// through BinderInternal.getContextObject / ServiceManagerProxy.getNativeServiceManager,
// then IServiceManager.Stub.asInterface finds it as a local interface: calls are
// direct Java calls, without Parcel.
Handle local_service_manager(Runtime& rt) {
  auto& cache = rt.object_cache();
  if (auto it = cache.find("host:servicemanager"); it != cache.end()) return it->second;
  constexpr const char* kClass = "Laa/host/services/LocalServiceManager;";
  rt::Class* c = rt.lookup_class(kClass);
  if (!c || !c->host) {  // never a class of the application's own DEX
    rt.throw_new("Ljava/lang/IllegalStateException;",
                 "[AnyAndroid] services système indisponibles : DEX d'hôte absent (ADR-006, option --host-dex)");
  }
  Handle h = construct(rt, kClass, "()V", {});
  cache["host:servicemanager"] = h;
  return h;
}

// android_util_Process.cpp parseProcLineArray: the fields of `text` from `at` on, each described by
// a mode of `format` (Process.PROC_*): its terminator, whether it is in parentheses or quotes, and
// where its value goes. False when the text ends before the fields. `text` changes as there: the
// bytes of a string that cannot be printed become '?'.
bool parse_proc_fields(Runtime& rt, std::string& text, size_t at, Handle format, Handle strings, Handle longs, Handle floats) {
  constexpr int32_t kTerm = 0xff, kCombine = 0x100, kParens = 0x200, kQuotes = 0x400, kChar = 0x800, kOutString = 0x1000,
                    kOutLong = 0x2000, kOutFloat = 0x4000;
  auto length = [&](Handle h, const char* what) { return h == kNull ? 0u : rt.array(h, what).length; };
  const uint32_t string_count = length(strings, "String[]"), long_count = length(longs, "long[]"),
                 float_count = length(floats, "float[]");
  std::vector<int32_t> modes(rt.array(format, "int[]").length);
  if (!modes.empty()) std::memcpy(modes.data(), rt.array(format, "int[]").data.data(), modes.size() * 4);
  const size_t end_of_text = text.size();
  uint32_t out = 0;
  size_t i = at;
  for (int32_t mode : modes) {
    if (mode & kParens) {
      ++i;
    } else if (mode & kQuotes) {
      if (i < end_of_text && text[i] == '"') {
        ++i;
      } else {
        mode &= ~kQuotes;
      }
    }
    const char term = char(mode & kTerm);
    const size_t start = i;
    if (i >= end_of_text) return false;
    size_t end = std::string::npos;
    if (mode & (kParens | kQuotes)) {
      const char close = mode & kParens ? ')' : '"';
      while (i < end_of_text && text[i] != close) ++i;
      end = i++;
    }
    while (i < end_of_text && text[i] != term) ++i;
    if (end == std::string::npos) end = i;
    if (i < end_of_text) {
      ++i;
      if (mode & kCombine) {
        while (i < end_of_text && text[i] == term) ++i;
      }
    }
    if (!(mode & (kOutFloat | kOutLong | kOutString))) continue;
    // As a C string: up to its first NUL.
    std::string field = text.substr(start, end - start);
    if ((mode & kOutFloat) && out < float_count) {
      const float v = std::strtof(field.c_str(), nullptr);
      std::memcpy(rt.array(floats, "float[]").data.data() + size_t(out) * 4, &v, 4);
    }
    if ((mode & kOutLong) && out < long_count) {
      const int64_t v = mode & kChar ? int64_t(field.empty() ? 0 : field[0]) : std::strtoll(field.c_str(), nullptr, 10);
      std::memcpy(rt.array(longs, "long[]").data.data() + size_t(out) * 8, &v, 8);
    }
    if ((mode & kOutString) && out < string_count) {
      for (char& c : field) {
        if (c < 0x20 || c > 0x7e) c = '?';
      }
      text.replace(start, field.size(), field);
      const Handle s = rt.new_string_utf8(field);
      std::memcpy(rt.array(strings, "String[]").data.data() + size_t(out) * 4, &s, 4);
    }
    ++out;
  }
  return true;
}

void register_process_binder(rt::NativeRegistry& r) {
  const char* proc = "Landroid/os/Process;";
  r.bind(proc, "getElapsedCpuTime", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(process_cpu_millis()); });
  r.bind(proc, "setThreadPriorityNative", "(II)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; }, S::kStub,
         "priorités Linux sans effet");
  r.bind(proc, "getThreadPriority", "(I)I", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(proc, "getThreadScheduler", "(I)I", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // No cgroup here: get_sched_policy says SP_FOREGROUND (1) of a thread that is in the root one.
  r.bind(proc, "getProcessGroup", "(I)I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(1); });
  // Process.setArgV0: the process's name for native code (__progname of the bionic shims).
  r.bind(proc, "setArgV0Native", "(Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull) return 0;
    const std::string name = rt.string_utf8(a.h(0));
    bionic::set_program_name(name);
    // Zygote's SetThreadName, which has named the process before: its 15 last characters (the first ones without a dot
    // or with an '@') are the tag of the native lines that have none.
    bionic::set_default_log_tag(short_thread_name(name));
    vfs::set_process_name(name);  // and the main thread's
    return 0;
  });
  r.bind(proc, "getUidForName", "(Ljava/lang/String;)I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(-1); });
  r.bind(proc, "getGidForName", "(Ljava/lang/String;)I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(-1); });
  r.bind(proc, "getTotalMemory", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(int64_t(4) << 30); },
         S::kPartial, "valeur fixe");
  r.bind(proc, "getFreeMemory", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(int64_t(2) << 30); },
         S::kPartial, "valeur fixe");
  // android_util_Process.cpp readProcLines: the number after each requested field at the start
  // of a line of the file (its first 4095 bytes), through the VFS. When the file opens, every
  // value is first cleared; when it does not, they are left as they are (ProcfsMemoryUtil
  // prefills -1 and reads that as "no snapshot").
  r.bind(proc, "readProcLines", "(Ljava/lang/String;[Ljava/lang/String;[J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull || a.h(1) == kNull || a.h(2) == kNull) rt.throw_npe({});
    std::string path = rt.string_utf8(a.h(0));
    uint32_t count = rt.array(a.h(1), "String[]").length;
    if (count > rt.array(a.h(2), "long[]").length) rt.throw_new("Ljava/lang/IllegalArgumentException;", "Array lengths differ");
    std::vector<std::string> fields;
    for (uint32_t i = 0; i < count; ++i) {
      Handle f;
      std::memcpy(&f, &rt.array(a.h(1), "String[]").data[size_t(i) * 4], 4);
      if (f == kNull) rt.throw_npe("Element in reqFields");
      fields.push_back(rt.string_utf8(f));
    }
    vfs::Vfs& fs = libcore_vfs();
    int32_t fd = -1;
    try {
      fd = fs.open(path, vfs::kO_RDONLY, 0);
    } catch (const vfs::VfsError&) {
      log::warn("ProcessJni", "Unable to open " + path);
      return 0;
    }
    std::vector<uint8_t> bytes(4095);
    size_t len = 0;
    try {
      len = fs.read(fd, std::span(bytes));
    } catch (const vfs::VfsError&) {
      log::warn("ProcessJni", "Unable to read " + path);
      len = 0;
    }
    fs.close(fd);
    std::vector<int64_t> sizes(count, 0);
    std::string buffer(bytes.begin(), bytes.begin() + std::ptrdiff_t(len));
    buffer = buffer.substr(0, buffer.find(char(0)));
    size_t p = 0;
    uint32_t found = 0;
    while (p < buffer.size() && found < count) {
      bool skip_to_eol = true;
      for (uint32_t i = 0; i < count; ++i) {
        const std::string& field = fields[i];
        if (buffer.compare(p, field.size(), field) == 0) {
          p += field.size();
          while (p < buffer.size() && (buffer[p] == ' ' || buffer[p] == '\t')) ++p;
          size_t num = p;
          while (p < buffer.size() && buffer[p] >= '0' && buffer[p] <= '9') ++p;
          skip_to_eol = p < buffer.size() && buffer[p] != '\n';
          std::string digits = buffer.substr(num, p - num);
          if (p < buffer.size()) ++p;
          sizes[i] = std::strtoll(digits.c_str(), nullptr, 10);
          ++found;
          break;
        }
      }
      if (skip_to_eol) {
        while (p < buffer.size() && buffer[p] != '\n') ++p;
        if (p < buffer.size()) ++p;
      }
    }
    std::memcpy(rt.array(a.h(2), "long[]").data.data(), sizes.data(), sizes.size() * sizeof(int64_t));
    return 0;
  });
  // The fields of a whole file (/proc/<pid>/stat, oom_score_adj...); false when it cannot be read.
  r.bind(proc, "readProcFile", "(Ljava/lang/String;[I[Ljava/lang/String;[J[F)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull || a.h(1) == kNull) rt.throw_npe({});
    std::string text;
    try {
      const std::vector<uint8_t> bytes = libcore_vfs().read_file(rt.string_utf8(a.h(0)), uint64_t(64) << 20);
      text.assign(bytes.begin(), bytes.end());
    } catch (const vfs::VfsError&) {
      return 0;
    }
    return parse_proc_fields(rt, text, 0, a.h(1), a.h(2), a.h(3), a.h(4)) ? 1 : 0;
  });
  r.bind(proc, "parseProcLine", "([BII[I[Ljava/lang/String;[J[F)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull || a.h(3) == kNull) rt.throw_npe({});
    const int32_t start = a.i32(1), end = a.i32(2);
    if (start < 0 || end < start || uint32_t(end) > rt.array(a.h(0), "byte[]").length) {
      rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "parseProcLine : de " + std::to_string(start) + " à " + std::to_string(end));
    }
    const uint8_t* line = rt.array(a.h(0), "byte[]").data.data();
    std::string text(line, line + end);
    const bool all = parse_proc_fields(rt, text, size_t(start), a.h(3), a.h(4), a.h(5), a.h(6));
    if (end > 0) std::memcpy(rt.array(a.h(0), "byte[]").data.data(), text.data(), size_t(end));
    return all ? 1 : 0;
  });
  // Signals: only the process's own death (Process.killProcess(myPid())) has an effect.
  auto send = [](Runtime&, NativeArgs& a) -> uint64_t {
    if (a.i32(0) == int32_t(GetCurrentProcessId()) && a.i32(1) == 9) throw rt::ExitRequest{137};
    return 0;
  };
  for (const char* name : {"sendSignal", "sendSignalQuiet", "sendSignalThrows"}) {
    r.bind(proc, name, "(II)V", send, S::kPartial, "seul l'arrêt du processus courant est pris en compte");
  }
  // android_app_ActivityThread.cpp: mallopt(M_PURGE) after an activity is
  // destroyed (PurgeIdler), and heap profiling of a zygote child.
  const char* thread = "Landroid/app/ActivityThread;";
  r.bind(thread, "nPurgePendingResources", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; }, S::kStub,
         "le tas natif n'est pas rendu au système (pas de mallopt)");
  r.bind(thread, "nInitZygoteChildHeapProfiling", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; },
         S::kStub, "pas de profilage du tas natif");

  const char* binder = "Landroid/os/Binder;";
  r.bind(binder, "getCallingUid", "()I", [](Runtime& rt, NativeArgs&) -> uint64_t { return rt::ret_int(calling_uid(rt)); });
  r.bind(binder, "getCallingPid", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    int32_t remote = remote_calling_pid();
    return rt::ret_int(remote >= 0 ? remote : int32_t(GetCurrentProcessId()));
  });
  // The token is the identity in force, (uid << 32) | pid, as IPCThreadState's: clearing twice
  // without a change gives the same token (Looper compares them). restoreCallingIdentity puts
  // that identity back for the frames of its caller.
  r.bind(binder, "clearCallingIdentity", "()J", [](Runtime& rt, NativeArgs&) -> uint64_t {
    const int32_t before = calling_uid(rt);
    const int64_t token = (int64_t(before) << 32) | int64_t(GetCurrentProcessId());
    rt::VmThread* t = rt.current_thread();
    const int32_t uid = t ? running_uid(t->frames, t->frames.size(), true) : app_uid();
    const uint32_t depth = t ? uint32_t(t->frames.size()) : 0;
    // Nothing to do when it already is (Looper.loop, after each message).
    if (t_cleared_uid != uid || before != uid || t_cleared_depth > depth) {
      t_replaced.push_back({t_cleared_uid, t_cleared_depth, token, depth});
      t_cleared_uid = uid;
      t_cleared_depth = depth;
    }
    return rt::ret_long(token);
  });
  r.bind(binder, "restoreCallingIdentity", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    rt::VmThread* t = rt.current_thread();
    const uint32_t depth = t ? uint32_t(t->frames.size()) : 0;
    const int64_t token = a.i64(0);
    const int32_t uid = int32_t(uint64_t(token) >> 32);
    settle_identity(depth);
    for (size_t i = t_replaced.size(); i-- > t_replaced_first && t_replaced[i].cleared_at == depth;) {
      if (t_replaced[i].token != token) continue;
      t_cleared_uid = t_replaced[i].uid;
      t_cleared_depth = t_replaced[i].depth;
      t_replaced.resize(i);
      return 0;
    }
    if (calling_uid(rt) != uid) {  // that of another method, or one made up
      t_cleared_uid = uid;
      t_cleared_depth = depth;
    }
    return 0;
  });
  // Diagnostics of the host's launcher: AA_STACKS_AFTER_MS of the host's environment (an
  // application never sees the host's environment; this native is the host code's only).
  static auto env_ms = [](const char* name) -> int64_t {
    const char* v = std::getenv(name);
    if (!v || !*v) return -1;
    char* end = nullptr;
    long long ms = std::strtoll(v, &end, 10);
    return end && *end == 0 && ms >= 0 ? int64_t(ms) : -1;
  };
  r.bind("Laa/host/ProcessLauncher;", "nativeStacksAfterMs", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(env_ms("AA_STACKS_AFTER_MS"));
  });
  r.bind("Laa/host/ProcessLauncher;", "nativeStacksEveryMs", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(env_ms("AA_STACKS_EVERY_MS"));
  });
  // The main thread of a system package's process (ActivityService.onPackageThread): there,
  // Looper.getMainLooper() is that thread's Looper, as in the package's own process, where the
  // main thread is the one that runs its Application and providers (code that checks it is on
  // the main thread compares with getMainLooper().getThread()). Elsewhere, sMainLooper.
  r.bind("Laa/host/services/ActivityService;", "nativeSetProcessMainLooper", "(Landroid/os/Looper;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) rt.throw_npe("looper");
           if (!t_process_main_looper) t_process_main_looper = new rt::GlobalRef(rt, a.h(0));  // the thread's life
           return 0;
         });
  r.intrinsic("Landroid/os/Looper;", "getMainLooper", "()Landroid/os/Looper;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    if (t_process_main_looper) return rt::ret_obj(t_process_main_looper->get());
    rt::Class* looper = rt.find_class("Landroid/os/Looper;");
    rt.ensure_initialized(looper);
    rt::Field* main = find_field(looper, "sMainLooper", "Landroid/os/Looper;");
    if (!main || !main->is_static()) rt.throw_new("Ljava/lang/IllegalStateException;", "Looper.sMainLooper introuvable");
    return rt::ret_obj(looper->statics.at(main->slot));
  }, "Looper principal du processus du paquet système sur son fil principal");
  // The process-wide security settings (the provider list, Security properties, the default
  // SSLContext and HTTPS socket factory) belong to each process on a phone. A system package
  // whose code runs here (a service or provider of another application) would change them for
  // the application too: Google Photos' Application puts its own provider first, then GmsCore's
  // HTTPS connections go through Photos' socket factory and fail. Its changes are ignored; the
  // application's own code changes them as the original methods do.
  static auto foreign_code = [](Runtime& rt) -> int32_t {
    rt::VmThread* t = rt.current_thread();
    if (!t) return -1;
    int32_t uid = running_uid(t->frames, t->frames.size());
    return uid == app_uid() ? -1 : uid;
  };
  static auto original = [](Runtime& rt) -> uint64_t {
    const rt::Frame& f = rt.current_thread()->frames.back();
    return rt.invoke_bytecode(f.method, f.regs, f.nregs);
  };
  struct SecurityGuard {
    const char* cls;
    const char* name;
    const char* sig;
    uint64_t ignored;  // what the ignored call answers
  };
  static const SecurityGuard guards[] = {
      {"Ljava/security/Security;", "insertProviderAt", "(Ljava/security/Provider;I)I", 0},  // the position asked (below)
      {"Ljava/security/Security;", "removeProvider", "(Ljava/lang/String;)V", 0},
      {"Ljava/security/Security;", "setProperty", "(Ljava/lang/String;Ljava/lang/String;)V", 0},
      {"Ljavax/net/ssl/SSLContext;", "setDefault", "(Ljavax/net/ssl/SSLContext;)V", 0},
      {"Ljavax/net/ssl/HttpsURLConnection;", "setDefaultSSLSocketFactory", "(Ljavax/net/ssl/SSLSocketFactory;)V", 0},
      {"Ljavax/net/ssl/HttpsURLConnection;", "setDefaultHostnameVerifier", "(Ljavax/net/ssl/HostnameVerifier;)V", 0},
  };
  for (const SecurityGuard& g : guards) {
    std::string api = std::string(g.cls) + "->" + g.name;
    uint64_t ignored = g.ignored;
    bool insert = std::string_view(g.name) == "insertProviderAt";
    r.intrinsic(g.cls, g.name, g.sig, [api, ignored, insert](Runtime& rt, NativeArgs& a) -> uint64_t {
      int32_t uid = foreign_code(rt);
      if (uid < 0) return original(rt);
      static std::mutex lock;
      static std::set<std::string> told;
      std::string key = api + "#" + std::to_string(uid);
      {
        std::lock_guard<std::mutex> guard(lock);
        if (told.insert(key).second) {
          aa::log::print_error("W/AnyAndroid: %s par le code de l'uid %d ignoré (réglage de sécurité de son propre processus)\n",
                               api.c_str(), int(uid));
        }
      }
      // The package's own code sees its provider where it asked for it (Photos refuses to
      // start without its SslGuard first), as in its own process.
      if (insert) return rt::ret_int(std::max(a.i32(1), 1));
      return ignored;
    }, "réglage de sécurité du processus : ignoré pour le code d'un autre paquet");
  }
  // The host's PackageService: the class loader of a system package whose code runs here.
  r.bind("Laa/host/services/PackageService;", "nativeRegisterCodeUid", "(Ljava/lang/ClassLoader;I)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) rt.throw_npe("loader");
           std::lock_guard<std::mutex> guard(g_code_uid_lock);
           if (!g_code_loaders) g_code_loaders = new std::vector<rt::GlobalRef>();
           g_code_loaders->emplace_back(rt, a.h(0));  // kept for the process's life
           g_code_uids[a.h(0)] = a.i32(1);
           return 0;
         });
  r.bind(binder, "hasExplicitIdentity", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(binder, "getCallingWorkSourceUid", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(-1); });
  r.bind(binder, "clearCallingWorkSource", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(binder, "restoreCallingWorkSource", "(J)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(binder, "setCallingWorkSourceUid", "(I)J", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(binder, "getThreadStrictModePolicy", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(binder, "setThreadStrictModePolicy", "(I)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(binder, "flushPendingCommands", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // IPCThreadState::isServingCall: a binder thread executing a transaction of another process
  // (ADR-011), whatever identity it cleared since.
  r.bind(binder, "isDirectlyHandlingTransactionNative", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_bool(remote_calling_uid() >= 0);
  });

  // Local Binder objects. Binder.transact calls onTransact in Java and
  // Parcel keeps the objects themselves, so the native holder (BBinder in
  // Android) is only an identity: a counter, freed by a no-op.
  static std::atomic<int64_t> holders{0};
  int64_t finalizer = register_free_function([](int64_t) {});
  r.bind(binder, "getNativeBBinderHolder", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(++holders); });
  r.bind(binder, "getNativeFinalizer", "()J", [finalizer](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(finalizer); });
  auto noop = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  r.bind(binder, "blockUntilThreadAvailable", "()V", noop);
  r.bind(binder, "setGlobalInheritRt", "(Z)V", noop);
  r.bind(binder, "setInheritRt", "(Z)V", noop);
  r.bind(binder, "markVintfStability", "()V", noop);
  r.bind(binder, "forceDowngradeToSystemStability", "()V", noop);
  r.bind(binder, "setExtensionNative", "(Landroid/os/IBinder;)V", noop, S::kStub, "extensions de Binder ignorées");

  // In a child process (ADR-011), the parent's service manager through Binder.
  auto service_manager = [](Runtime& rt, NativeArgs&) -> uint64_t {
    Handle parent = child_context_object(rt);
    return parent != kNull ? parent : local_service_manager(rt);
  };
  r.bind("Lcom/android/internal/os/BinderInternal;", "getContextObject", "()Landroid/os/IBinder;", service_manager,
         S::kPartial, "gestionnaire de services local d'AnyAndroid (ADR-006)");
  r.bind("Landroid/os/ServiceManagerProxy;", "getNativeServiceManager", "()Landroid/os/IBinder;", service_manager,
         S::kPartial, "gestionnaire de services local d'AnyAndroid (ADR-006)");
  // Called by BinderInternal.GcWatcher.finalize after each collection: android_util_Binder.cpp
  // only resets its counters of references created since the last collection (gNumRefsCreated,
  // gCollectedAtRefs), which the local Binder does not keep.
  r.bind("Lcom/android/internal/os/BinderInternal;", "handleGc", "()V", noop);
}

// --- android.net.NetworkUtils (libframework-connectivity-jni) and TrafficStats' tags -----------------

// As their JNI does on a phone, they call libandroid's functions (bionic/multinetwork.cpp): Java and
// native code share the process's network and the tags of its sockets.
template <typename R, typename... A>
R ndk(Runtime& rt, const char* function, A... args) {
  attach_native_libraries(rt);
  return reinterpret_cast<R(AA_SYSV*)(A...)>(bionic::lookup(function))(args...);
}

constexpr size_t kMaxDnsMessage = 8 * 1024;  // MAXPACKETSIZE

// The FileDescriptor of a descriptor that was closed (jniSetFileDescriptorOfFD, -1).
void close_descriptor(Runtime& rt, rt::Handle java_fd) {
  rt.object(java_fd)->fields.at(find_field(rt.class_of(java_fd), "descriptor", "I")->slot) = ~0u;
}

void register_network_utils(rt::NativeRegistry& r) {
  const char* nu = "Landroid/net/NetworkUtils;";
  r.bind(nu, "getBoundNetworkHandleForProcess", "()J", [](Runtime& rt, NativeArgs&) -> uint64_t {
    uint64_t network = 0;
    ndk<int>(rt, "android_getprocnetwork", &network);
    return rt::ret_long(int64_t(network));
  });
  r.bind(nu, "bindProcessToNetworkHandle", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(ndk<int>(rt, "android_setprocnetwork", uint64_t(a.i64(0))) == 0);
  }, S::kPartial, "un seul réseau (l'Ethernet du service connectivity), sans netd");
  // 0 or -1: Network.bindSocket takes -1 for an errno.
  r.bind(nu, "bindSocketToNetworkHandle", "(Ljava/io/FileDescriptor;J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull) rt.throw_npe({});
    return rt::ret_int(ndk<int>(rt, "android_setsocknetwork", uint64_t(a.i64(1)), fd_of(rt, a.h(0))));
  }, S::kPartial, "un seul réseau (l'Ethernet du service connectivity), sans netd");
  // It throws the errno -1 whatever the failure: the original keeps the result of a comparison.
  r.bind(nu, "getDnsNetwork", "()Landroid/net/Network;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    uint64_t network = 0;
    if (ndk<int>(rt, "android_getprocdns", &network) < 0) throw_errno(rt, "getDnsNetwork", -1);
    return rt.call_static("Landroid/net/Network;", "fromNetworkHandle", "(J)Landroid/net/Network;",
                          {uint32_t(network), uint32_t(network >> 32)});
  });
  // Raw DNS queries (android.net.DnsResolver): a descriptor that is readable once the answer is there.
  r.bind(nu, "resNetworkQuery", "(JLjava/lang/String;III)Ljava/io/FileDescriptor;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(2) == kNull) rt.throw_npe({});
    const std::string name = rt.string_utf8(a.h(2));
    const int fd = ndk<int>(rt, "android_res_nquery", uint64_t(a.i64(0)), name.c_str(), a.i32(3), a.i32(4), uint32_t(a.i32(5)));
    if (fd < 0) throw_errno(rt, "resNetworkQuery", -fd);
    return rt::ret_obj(new_file_descriptor(rt, fd));
  }, S::kPartial, "serveurs DNS de Windows, sans cache ni DNS privé");
  r.bind(nu, "resNetworkSend", "(J[BII)Ljava/io/FileDescriptor;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(2) == kNull) rt.throw_npe({});
    const auto& data = rt.array(a.h(2), "byte[]").data;
    std::vector<uint8_t> message(size_t(std::max(a.i32(3), 0)));  // zeros where the array is shorter
    std::memcpy(message.data(), data.data(), std::min(message.size(), data.size()));
    const int fd = ndk<int>(rt, "android_res_nsend", uint64_t(a.i64(0)), static_cast<const uint8_t*>(message.data()),
                            message.size(), uint32_t(a.i32(4)));
    if (fd < 0) throw_errno(rt, "resNetworkSend", -fd);
    return rt::ret_obj(new_file_descriptor(rt, fd));
  }, S::kPartial, "serveurs DNS de Windows, sans cache ni DNS privé");
  r.bind(nu, "resNetworkResult", "(Ljava/io/FileDescriptor;)Landroid/net/DnsResolver$DnsResponse;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull) rt.throw_npe({});
    const int32_t fd = fd_of(rt, a.h(0));
    std::vector<uint8_t> answer(kMaxDnsMessage);
    int code = 0, size = 0;
    attach_native_libraries(rt);
    rt.run_blocking([&] { size = ndk<int>(rt, "android_res_nresult", fd, &code, answer.data(), answer.size()); });
    close_descriptor(rt, a.h(0));
    if (size < 0) throw_errno(rt, "resNetworkResult", -size);
    const rt::Handle bytes = rt.new_array("[B", size);
    std::memcpy(rt.array(bytes, "byte[]").data.data(), answer.data(), size_t(size));
    return rt::ret_obj(construct(rt, "Landroid/net/DnsResolver$DnsResponse;", "([BI)V", {bytes, uint32_t(code)}));
  });
  r.bind(nu, "resNetworkCancel", "(Ljava/io/FileDescriptor;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull) rt.throw_npe({});
    ndk<void>(rt, "android_res_cancel", fd_of(rt, a.h(0)));
    close_descriptor(rt, a.h(0));
    return 0;
  });
  const char* stats = "Landroid/net/TrafficStats;";
  r.bind(stats, "native_tagSocketFd", "(Ljava/io/FileDescriptor;II)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(ndk<int>(rt, "android_tag_socket_with_uid", fd_of(rt, a.h(0)), uint32_t(a.i32(1)), uint32_t(a.i32(2))));
  }, S::kPartial, "étiquette acceptée, octets non comptés par étiquette");
  r.bind(stats, "native_untagSocketFd", "(Ljava/io/FileDescriptor;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(ndk<int>(rt, "android_untag_socket", fd_of(rt, a.h(0))));
  }, S::kPartial, "étiquette acceptée, octets non comptés par étiquette");
  r.bind(nu, "bindProcessToNetworkForHostResolution", "(I)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(a.i32(0) == 0);
  }, S::kPartial, "aucun réseau de netd : seul le retrait de la liaison (0) réussit");
  // The system image is an x86_64 GSI: the "kernel" AnyAndroid stands for is 64-bit x86.
  r.bind(nu, "isKernel64Bit", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(nu, "isKernelX86", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
}

// --- The display's rotation, for aa.host.services.DisplayService ----------------------------------

std::atomic<int32_t> g_display_rotation{0};
std::atomic<int32_t> g_requested_rotation{-1};

void register_display_rotation(rt::NativeRegistry& r) {
  const char* ds = "Laa/host/services/DisplayService;";
  r.bind(ds, "nativeSetRotation", "(I)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    g_display_rotation.store(a.i32(0) & 3);
    return 0;
  });
  // The next rotation the host asked for, or -1 after a short wait without one.
  r.bind(ds, "nativeNextRotationRequest", "()I", [](Runtime& rt, NativeArgs&) -> uint64_t {
    for (int i = 0; i < 10; i++) {
      int32_t requested = g_requested_rotation.exchange(-1);
      if (requested >= 0) return uint64_t(uint32_t(requested));
      rt.park_current(false, 20'000'000);  // 20 ms
    }
    return uint64_t(uint32_t(-1));
  });
}

// --- The host's power supply, for the "battery" of aa.host.services.SystemBroadcasts -----------------

void register_host_power(rt::NativeRegistry& r) {
  // GetSystemPowerStatus: {ACLineStatus (0 off, 1 on, 255 unknown), BatteryFlag (128 no battery,
  // 255 unknown, 8 charging, 4 critical, 2 low, 1 high), BatteryLifePercent (0-100, 255 unknown)}.
  r.bind("Laa/host/services/SystemBroadcasts;", "nativePowerStatus", "()[I", [](Runtime& rt, NativeArgs&) -> uint64_t {
    int32_t v[3] = {255, 255, 255};
    SYSTEM_POWER_STATUS status;
    if (GetSystemPowerStatus(&status)) {
      v[0] = status.ACLineStatus;
      v[1] = status.BatteryFlag;
      v[2] = status.BatteryLifePercent;
    }
    Handle out = rt.new_array("[I", 3);
    std::memcpy(rt.array(out, "int[]").data.data(), v, sizeof v);
    return out;
  });
}

// android.os.PerformanceHintManager on libandroid's performance hints (bionic/performance.cpp), as
// android_os_PerformanceHintManager.cpp does. No session is ever made (createHintSession returns null), so the
// natives of one are not reached.
void register_performance_hints(rt::NativeRegistry& r) {
  const char* hints = "Landroid/os/PerformanceHintManager;";
  static const auto manager = [] { return reinterpret_cast<void*(AA_SYSV*)()>(bionic::lookup("APerformanceHint_getManager"))(); };
  r.bind(hints, "nativeAcquireManager", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return reinterpret_cast<uintptr_t>(manager()); });
  r.bind(hints, "nativeGetPreferredUpdateRateNanos", "(J)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    using Rate = int64_t(AA_SYSV*)(void*);
    return uint64_t(reinterpret_cast<Rate>(bionic::lookup("APerformanceHint_getPreferredUpdateRateNanos"))(reinterpret_cast<void*>(a.i64(0))));
  });
  r.bind(hints, "nativeCreateSession", "(J[IJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!a.h(2)) return 0;
    const auto& tids = rt.array(a.h(2), "int[]");
    std::vector<int32_t> ids(tids.data.size() / sizeof(int32_t));
    std::memcpy(ids.data(), tids.data.data(), ids.size() * sizeof(int32_t));
    using Create = void*(AA_SYSV*)(void*, const int32_t*, size_t, int64_t);
    const auto create = reinterpret_cast<Create>(bionic::lookup("APerformanceHint_createSession"));
    return reinterpret_cast<uintptr_t>(create(reinterpret_cast<void*>(a.i64(0)), ids.data(), ids.size(), a.i64(3)));
  });
}

}  // namespace

int32_t display_rotation() { return g_display_rotation.load(); }
int32_t display_width() { return (g_display_rotation.load() & 1) ? kDisplayHeight : kDisplayWidth; }
int32_t display_height() { return (g_display_rotation.load() & 1) ? kDisplayWidth : kDisplayHeight; }
void request_display_rotation(int32_t rotation) { g_requested_rotation.store(rotation & 3); }

std::optional<std::string> system_property(const std::string& key) { return property(key); }
std::vector<std::string> system_property_names() {
  std::vector<std::string> names;
  for (const auto& [name, value] : properties().values) names.push_back(name);
  return names;
}
std::string device_locale() {
  for (const char* key : {"persist.sys.locale", "ro.product.locale"}) {
    if (const auto tag = property(key); tag && !tag->empty()) return *tag;
  }
  return "en-US";
}

void register_framework_natives(rt::NativeRegistry& r) {
  register_log_clock_trace(r);
  register_message_queue(r);
  register_system_properties(r);
  register_process_binder(r);
  register_network_utils(r);
  register_host_power(r);
  register_host_network(r);
  register_host_location(r);
  register_performance_hints(r);
  register_display_rotation(r);
  register_parcel_natives(r);
  register_framework_input(r);
  register_framework_packages(r);
  register_framework_debug(r);
  register_framework_jar(r);
  register_framework_drm(r);
  register_framework_sensors(r);
  register_framework_voices(r);
  register_framework_printers(r);
  register_framework_recognizers(r);
  register_framework_hello(r);
  register_framework_motion_event(r);
  register_resource_natives(r);
  register_framework_sqlite(r);
  register_framework_velocity_tracker(r);
  register_framework_media_player(r);
  register_framework_media_codec(r);
  register_framework_media_extractor(r);
  register_framework_media_retriever(r);
  register_framework_media_muxer(r);
  register_framework_media_recorder(r);
  register_framework_image_reader(r);
  register_framework_camera(r);
  register_framework_legacy_camera(r);
  register_framework_native_camera(r);
  register_framework_camera_info(r);
  register_framework_camera_metadata(r);
  register_framework_image_writer(r);
  register_framework_audio_record(r);
  register_framework_audio_input(r);
  register_framework_audio_track(r);
  register_framework_sound_pool(r);
  register_framework_tone_generator(r);
  register_android_webkit(r);
  register_framework_egl(r);
  register_framework_gles(r);
  register_framework_gles30(r);
  register_framework_glutils(r);
  register_framework_gles_others(r);
  register_framework_native_activity(r);
}

// The first process's service manager (process_ipc.cpp exports it as node 0, ADR-011).
rt::Handle host_service_manager(Runtime& rt) { return local_service_manager(rt); }
int32_t outgoing_uid(Runtime& rt) { return outgoing_uid_of(rt); }

// IPCThreadState::executeCommand: a transaction starts with the sender's identity, whatever an
// earlier one on this thread cleared or restored (clearCallingIdentity, restoreCallingIdentity);
// the thread's own identity comes back after it.
SavedIdentity begin_transaction_identity() {
  SavedIdentity saved{t_cleared_uid, t_cleared_depth, t_replaced_first};
  t_replaced_first = t_replaced.size();
  t_cleared_uid = -1;
  t_cleared_depth = 0;
  return saved;
}

void end_transaction_identity(const SavedIdentity& saved) {
  t_replaced.resize(t_replaced_first);
  t_replaced_first = saved.first;
  t_cleared_uid = saved.uid;
  t_cleared_depth = saved.depth;
}

}  // namespace aa::bridge
