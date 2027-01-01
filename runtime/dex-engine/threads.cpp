// Java threads on Windows threads, serialised by a global interpreter lock.
//
// Invariants:
//  - Java code, the heap and the class linker are only touched by the thread
//    that holds `gil_` (Runtime::running_).
//  - A thread releases the GIL only through park() or at the end of its
//    outermost Scope. Before parking it records its stack position and spills
//    its registers so that the collector can scan its stack conservatively.

#include <algorithm>
#include <chrono>
#include <csetjmp>
#include <exception>
#include <functional>

#include "common/clock.h"
#include "common/log.h"
#include "common/text.h"
#include "common/thread_name.h"
#include "dex-engine/runtime.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace aa::rt {

namespace {

std::atomic<uint64_t> g_next_instance{1};

// Per OS thread: the VmThread it is attached as, for each live runtime.
// Plain arrays on purpose: thread_local objects with destructors are fragile
// with statically linked MinGW runtimes (destructors run at thread exit).
constexpr int kMaxAttachments = 16;
struct Attachment {
  uint64_t instance;
  VmThread* thread;
};
thread_local Attachment t_attached[kMaxAttachments];
thread_local int t_attached_count = 0;

VmThread* find_attached(uint64_t instance) {
  for (int i = 0; i < t_attached_count; ++i) {
    if (t_attached[i].instance == instance) return t_attached[i].thread;
  }
  return nullptr;
}

void remember_attached(uint64_t instance, VmThread* t) {
  if (t_attached_count == kMaxAttachments) throw std::runtime_error("trop de runtimes attachés à ce thread");
  t_attached[t_attached_count++] = {instance, t};
}

void forget_attached(uint64_t instance) {
  for (int i = 0; i < t_attached_count; ++i) {
    if (t_attached[i].instance == instance) {
      t_attached[i] = t_attached[--t_attached_count];
      return;
    }
  }
}

const char* current_stack_high() {
#ifdef _WIN32
  ULONG_PTR low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  return reinterpret_cast<const char*>(high);
#else
  static thread_local char base_marker;
  return &base_marker + 4096;
#endif
}

uint32_t current_os_tid() {
#ifdef _WIN32
  return uint32_t(GetCurrentThreadId());
#else
  return 0;
#endif
}

}  // namespace

// --- Scopes and the GIL ----------------------------------------------------------

Runtime::Scope::Scope(Runtime& rt, const char* thread_name) : rt_(rt) {
  if (rt.instance_id_ == 0) rt.instance_id_ = g_next_instance++;
  VmThread* t = find_attached(rt.instance_id_);
  if (!t) {
    t = rt.attach_current_thread(thread_name);  // returns with the GIL held
  } else if (t->scope_depth == 0) {
    rt.acquire_gil(t);
  }
  thread_ = t;
  t->scope_depth++;
}

Runtime::Scope::~Scope() {
  if (--thread_->scope_depth == 0) rt_.release_gil(thread_);
}

VmThread* Runtime::attach_current_thread(const std::string& name) {
  auto vt = std::make_unique<VmThread>();
  vt->rt = this;
  vt->name = name;
  vt->attached = true;
  vt->stack_high = current_stack_high();
  vt->os_tid = current_os_tid();
  vt->gil = std::unique_lock<std::mutex>(gil_, std::defer_lock);
  VmThread* t = vt.get();
  acquire_gil(t);
  t->id = next_thread_id_++;
  threads_.push_back(std::move(vt));
  remember_attached(instance_id_, t);
  return t;
}

void Runtime::acquire_gil(VmThread* t) {
  gil_waiters_++;
  t->gil.lock();
  gil_waiters_--;
  gil_generation_++;
  gil_handoff_.notify_all();
  running_ = t;
  t->in_vm = true;
  t->parked_sp = nullptr;
}

void Runtime::release_gil(VmThread* t) {
  t->in_vm = false;
  if (running_ == t) running_ = nullptr;
  t->gil.unlock();
}

void Runtime::lock_gil_counted(VmThread* t) {
  gil_waiters_++;
  t->gil.lock();
  gil_waiters_--;
  gil_generation_++;
  gil_handoff_.notify_all();
}

bool Runtime::park(VmThread* t, std::condition_variable_any& cv, const std::function<bool()>& pred, int64_t timeout_ms) {
  if (shutting_down_ && !t->attached) throw ThreadKill{};
  if (pred()) return true;
  // Spill callee-saved registers and record the stack top for the collector.
  setjmp(t->parked_regs);
  volatile char marker = 0;
  t->parked_sp = const_cast<char*>(&marker);
  running_ = nullptr;
  // The condition variables give the GIL back through this lock: a woken thread
  // (notified, or its timeout passed) is then counted among the GIL's waiters,
  // so that a thread running without parking (a busy UI thread) hands the GIL
  // off at its next safepoints instead of keeping it until it parks itself.
  struct CountedGil {
    Runtime* rt;
    VmThread* t;
    void lock() { rt->lock_gil_counted(t); }
    void unlock() { t->gil.unlock(); }
  } gil{this, t};
  bool ok;
  auto wake = [&] { return shutting_down_.load() || pred(); };
  if (timeout_ms > 0) {
    // The condition variable's timed wait ends on a system tick (~15.6 ms on
    // Windows, whatever timeBeginPeriod asked). It covers all but the last
    // tick; the rest goes by 1 ms high-resolution sleeps, the lock released,
    // the predicate checked between them (a wakeup is seen within 1 ms).
    constexpr int64_t kTickNanos = 16000000, kStepNanos = 1000000;
    constexpr int64_t kDayMs = int64_t(24) * 3600 * 1000;
    const int64_t deadline = clock::monotonic_nanos() + std::min(timeout_ms, kDayMs) * 1000000;
    ok = false;
    while (!(ok = wake())) {
      int64_t left = deadline - clock::monotonic_nanos();
      if (left <= 0) break;
      if (left > 2 * kTickNanos) {
        cv.wait_for(gil, std::chrono::nanoseconds(left - kTickNanos), wake);
        continue;
      }
      gil.unlock();
      bool slept = clock::precise_sleep(std::min(left, kStepNanos));
      gil.lock();
      if (!slept) {  // no high-resolution timer: the tick it is
        ok = cv.wait_until(gil, std::chrono::steady_clock::now() + std::chrono::nanoseconds(left), wake);
        break;
      }
    }
    // A day at most per call: the callers' loops resume longer waits.
  } else {
    cv.wait(gil, wake);
    ok = true;
  }
  running_ = t;
  t->parked_sp = nullptr;
  if (shutting_down_ && !t->attached) throw ThreadKill{};
  return ok && pred();
}

void Runtime::yield_thread() {
  VmThread* t = running_;
  if (!t || gil_waiters_ == 0) return;
  uint64_t generation = gil_generation_;
  park(t, gil_handoff_, [&] { return gil_generation_ != generation || gil_waiters_ == 0; }, 0);
}

std::vector<VmThread*> Runtime::live_threads() const {
  std::vector<VmThread*> out;
  for (const auto& t : threads_) {
    if (t->alive) out.push_back(t.get());
  }
  return out;
}

void Runtime::run_blocking(const std::function<void()>& fn) {
  VmThread* t = running_;
  if (!t) {
    fn();
    return;
  }
  // Spill callee-saved registers and record the stack top for the collector.
  setjmp(t->parked_regs);
  volatile char marker = 0;
  t->parked_sp = const_cast<char*>(&marker);
  running_ = nullptr;
  t->gil.unlock();
  std::exception_ptr error;
  try {
    fn();
  } catch (...) {
    error = std::current_exception();
  }
  gil_waiters_++;
  t->gil.lock();
  gil_waiters_--;
  gil_generation_++;
  gil_handoff_.notify_all();
  running_ = t;
  t->parked_sp = nullptr;
  if (error) std::rethrow_exception(error);
  if (shutting_down_ && !t->attached) throw ThreadKill{};
}

void Runtime::safepoint() {
  VmThread* t = running_;
  if (!t) return;
  if (shutting_down_ && !t->attached) throw ThreadKill{};
  if (gc_requested_ && !in_gc_) collect_garbage();
  if (!cleared_references_.empty() && !in_gc_) deliver_cleared_references();
  if (gil_waiters_ > 0 && ++t->poll_count >= 1000) {
    t->poll_count = 0;
    yield_thread();
  }
}

// --- Thread lifecycle --------------------------------------------------------------

Handle Runtime::current_thread_peer() {
  VmThread* t = running_;
  if (t && t->current_peer != kNull) return t->current_peer;
  return carrier_thread_peer();
}

void Runtime::set_current_thread_peer(Handle thread) {
  VmThread* t = running_;
  if (!t) return;
  t->current_peer = thread == carrier_thread_peer() ? kNull : thread;
}

Handle Runtime::carrier_thread_peer() {
  VmThread* t = running_;
  if (!t) return kNull;
  if (t->peer == kNull) {
    Handle h = alloc(find_class("Ljava/lang/Thread;"));
    auto p = std::make_unique<ThreadPeer>();
    p->vm = t;
    p->started = true;
    object(h)->peer = std::move(p);
    t->peer = h;
    init_thread_object(*this, h);
  }
  return t->peer;
}

VmThread* Runtime::start_thread(Handle peer, const std::string& name, bool daemon) {
  auto vt = std::make_unique<VmThread>();
  vt->rt = this;
  vt->id = next_thread_id_++;
  vt->name = name;
  vt->peer = peer;
  vt->daemon = daemon;
  vt->gil = std::unique_lock<std::mutex>(gil_, std::defer_lock);
  VmThread* t = vt.get();
  threads_.push_back(std::move(vt));
  try {
    t->os = std::thread([this, t] { thread_main(t); });
  } catch (const std::system_error&) {
    t->alive = false;
    throw_new("Ljava/lang/OutOfMemoryError;", "unable to create new native thread");
  }
  stats_.threads_started++;
  log::debug("threads", "thread démarré : " + name);
  return t;
}

bool Runtime::dispatch_uncaught_exception(VmThread* t, Handle exception) {
  Class* thread_class = find_class("Ljava/lang/Thread;");
  if (t->peer && thread_class->declared_method("dispatchUncaughtException", "(Ljava/lang/Throwable;)V")) {
    died_of_exception_ = true;
    call_virtual(t->peer, "dispatchUncaughtException", "(Ljava/lang/Throwable;)V", {exception});
    died_of_exception_ = false;  // its handler did not end the process
    return true;
  }
  constexpr std::string_view kHandler = "Ljava/lang/Thread$UncaughtExceptionHandler;";
  Handle handler = kNull;
  if (Field* f = thread_class->declared_field("uncaughtExceptionHandler", kHandler); f && t->peer) {
    handler = nonnull(t->peer, "Thread").fields.at(f->slot);
  }
  if (!handler) {
    if (auto it = object_cache_.find("thread:default_handler"); it != object_cache_.end()) handler = it->second;
  }
  if (handler) {
    call_virtual(handler, "uncaughtException", "(Ljava/lang/Thread;Ljava/lang/Throwable;)V", {t->peer, exception});
    return true;
  }
  if (!on_uncaught_exception) return false;
  on_uncaught_exception(t, exception);
  return true;
}

void Runtime::thread_main(VmThread* t) {
  if (instance_id_ == 0) instance_id_ = g_next_instance++;
  remember_attached(instance_id_, t);
  t->stack_high = current_stack_high();
  t->os_tid = current_os_tid();
  acquire_gil(t);
  set_thread_name(0, short_thread_name(t->name));  // Thread::CreateCallback
  t->scope_depth = 1;
  try {
    try {
      call_virtual(t->peer, "run", "()V");
    } catch (const JavaThrow& e) {
      if (!dispatch_uncaught_exception(t, e.exception)) {
        log::error("threads", "Exception in thread \"" + t->name + "\" " + describe_throwable(e.exception));
      }
    }
  } catch (const JavaThrow& e) {
    log::error("threads", "exception dans le gestionnaire d'exceptions du thread " + t->name);
  } catch (const ThreadKill&) {
  } catch (const ExitRequest& e) {
    if (on_exit_request) on_exit_request(e.code);
  } catch (const std::exception& e) {
    log::error("threads", "erreur interne dans le thread " + t->name + " : " + e.what());
  }
  // Thread::Destroy: RemoveFromThreadGroup while the thread is still alive,
  // then nativePeer cleared and the joiners waiting on Thread.lock notified.
  if (!shutting_down_) {
    try {
      call_thread_group(*this, t->peer, "threadTerminated", "(Ljava/lang/Thread;)V");
    } catch (const JavaThrow&) {
    } catch (const ThreadKill&) {
    }
    try {
      thread_destroyed(*this, t->peer);
    } catch (const JavaThrow&) {
    } catch (const ThreadKill&) {
    }
  }
  t->alive = false;
  t->frames.clear();
  t->scope_depth = 0;
  threads_cv_.notify_all();
  release_gil(t);
  forget_attached(instance_id_);
}

VmThread* Runtime::attached_thread() {
  if (instance_id_ == 0) instance_id_ = g_next_instance++;
  return find_attached(instance_id_);
}

void Runtime::detach_current_thread() {
  if (VmThread* t = find_attached(instance_id_)) {
    t->alive = false;
    t->in_vm = false;
    forget_attached(instance_id_);
  }
}

namespace {

// The Thread.State a thread reports while it blocks (ART's ThreadState as
// Thread_nativeGetStatus maps it).
constexpr int32_t kJavaBlocked = 2, kJavaWaiting = 3, kJavaTimedWaiting = 4;

struct StateScope {
  VmThread* t;
  int32_t saved;
  StateScope(VmThread* thread, int32_t state) : t(thread), saved(thread->java_state) { t->java_state = state; }
  ~StateScope() { t->java_state = saved; }
};

}  // namespace

int32_t Runtime::thread_state(Handle thread_peer, bool started) {
  constexpr int32_t kJavaNew = 0, kJavaTerminated = 5;
  VmThread* t = thread_of_peer(thread_peer);
  if (!t || !t->alive) return started ? kJavaTerminated : kJavaNew;
  return t->java_state;
}

VmThread* Runtime::thread_of_peer(Handle peer) {
  for (const auto& t : threads_) {
    if (t->peer == peer) return t.get();
  }
  return nullptr;
}

void Runtime::check_interrupted(VmThread* t) {
  if (t->interrupted) {
    t->interrupted = false;
    throw_new("Ljava/lang/InterruptedException;");
  }
}

void Runtime::sleep(int64_t millis) {
  VmThread* t = running_;
  if (millis < 0) throw_new("Ljava/lang/IllegalArgumentException;", "timeout value is negative");
  check_interrupted(t);
  if (millis == 0) {
    yield_thread();
    return;
  }
  const int64_t start = clock::monotonic_nanos();
  const int64_t deadline = millis >= (INT64_MAX - start) / 1000000 ? INT64_MAX : start + millis * 1000000;
  StateScope state(t, kJavaTimedWaiting);  // kSleeping
  while (!t->interrupted) {
    int64_t left = deadline - clock::monotonic_nanos();
    if (left <= 0) break;
    park(t, t->sleep_cv, [t] { return t->interrupted; }, left / 1000000 + (left % 1000000 != 0));
  }
  check_interrupted(t);
}

void Runtime::park_current(bool absolute, int64_t time) {
  VmThread* t = running_;
  if (t->park_permit) {
    t->park_permit = false;
    return;
  }
  if (t->interrupted) return;
  int64_t ms = 0;  // 0: no timeout
  if (absolute) {
    ms = time - clock::unix_millis();
    if (ms <= 0) return;
  } else if (time < 0) {
    return;
  } else if (time > 0) {
    ms = std::max<int64_t>(1, time / 1000000 + (time % 1000000 != 0));
  }
  {
    StateScope state(t, ms > 0 ? kJavaTimedWaiting : kJavaWaiting);
    park(t, t->sleep_cv, [t] { return t->park_permit || t->interrupted; }, ms);
  }
  t->park_permit = false;
}

void Runtime::unpark(Handle thread_peer) {
  VmThread* t = thread_of_peer(thread_peer);
  if (!t) return;  // not started: no guarantee, as in Java
  t->park_permit = true;
  t->sleep_cv.notify_all();
}

void Runtime::interrupt(VmThread* target) {
  target->interrupted = true;
  target->sleep_cv.notify_all();
  if (target->waiting_on) {
    target->waiting_on->waitset.notify_all();
    target->waiting_on->entry.notify_all();
  }
}

bool Runtime::join(VmThread* target, int64_t millis) {
  VmThread* t = running_;
  if (target == t) {
    // Thread.join() on itself waits forever in Java; refuse explicitly.
    throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] un thread ne peut pas attendre sa propre fin");
  }
  check_interrupted(t);
  StateScope state(t, millis > 0 ? kJavaTimedWaiting : kJavaWaiting);
  bool done = park(t, threads_cv_, [&] { return !target->alive || t->interrupted; }, millis);
  check_interrupted(t);
  return done && !target->alive;
}

void Runtime::wait_for_non_daemon_threads() {
  VmThread* t = running_;
  park(t, threads_cv_, [&] {
    for (const auto& other : threads_) {
      if (!other->attached && !other->daemon && other->alive) return false;
    }
    return true;
  }, 0);
}

void Runtime::shutdown_threads() {
  if (VmThread* self = find_attached(instance_id_)) {
    // The destroying thread must not hold the GIL while joining.
    if (self->scope_depth > 0) {
      self->scope_depth = 0;
      release_gil(self);
    }
  }
  shutting_down_ = true;
  {
    std::lock_guard<std::mutex> lock(gil_);
    gil_handoff_.notify_all();
    threads_cv_.notify_all();
    for (auto& t : threads_) {
      t->sleep_cv.notify_all();
      if (t->waiting_on) {
        t->waiting_on->waitset.notify_all();
        t->waiting_on->entry.notify_all();
      }
    }
  }
  for (auto& t : threads_) {
    if (t->os.joinable()) t->os.join();
  }
  forget_attached(instance_id_);
}

// --- Monitors ------------------------------------------------------------------------

Monitor& Runtime::monitor_of(Object& o) {
  if (!o.monitor) o.monitor = std::make_unique<Monitor>();
  return *o.monitor;
}

void Runtime::monitor_enter(Handle h) {
  VmThread* t = running_;
  Monitor& m = monitor_of(nonnull(h, "synchronized sur une référence null"));
  if (m.owner && m.owner != t) {
    t->waiting_on = &m;
    StateScope state(t, kJavaBlocked);
    try {
      park(t, m.entry, [&] { return m.owner == nullptr; }, 0);
    } catch (...) {
      t->waiting_on = nullptr;
      throw;
    }
    t->waiting_on = nullptr;
  }
  m.owner = t;
  m.count++;
}

void Runtime::monitor_exit(Handle h) {
  VmThread* t = running_;
  Object& o = nonnull(h, "fin de synchronized sur une référence null");
  if (!o.monitor || o.monitor->owner != t) {
    throw_new("Ljava/lang/IllegalMonitorStateException;", "monitor-exit sans possession du moniteur");
  }
  Monitor& m = *o.monitor;
  if (--m.count == 0) {
    m.owner = nullptr;
    m.entry.notify_one();
  }
}

bool Runtime::holds_lock(Handle h) {
  Object& o = nonnull(h, "holdsLock(null)");
  return o.monitor && o.monitor->owner == running_;
}

void Runtime::monitor_wait(Handle h, int64_t millis) {
  VmThread* t = running_;
  if (millis < 0) throw_new("Ljava/lang/IllegalArgumentException;", "timeout value is negative");
  Object& o = nonnull(h, "wait() sur une référence null");
  if (!o.monitor || o.monitor->owner != t) {
    throw_new("Ljava/lang/IllegalMonitorStateException;", "object not locked by thread before wait()");
  }
  check_interrupted(t);
  Monitor& m = *o.monitor;
  Monitor::Waiter w;
  m.waiters.push_back(&w);
  uint32_t saved = m.count;
  m.owner = nullptr;
  m.count = 0;
  m.entry.notify_one();
  t->waiting_on = &m;
  struct Cleanup {
    Monitor& m;
    Monitor::Waiter* w;
    VmThread* t;
    ~Cleanup() {
      std::erase(m.waiters, w);
      t->waiting_on = nullptr;
    }
  } cleanup{m, &w, t};
  {
    StateScope state(t, millis > 0 ? kJavaTimedWaiting : kJavaWaiting);
    park(t, m.waitset, [&] { return w.notified || t->interrupted; }, millis);
  }
  std::erase(m.waiters, &w);
  {
    StateScope state(t, kJavaBlocked);  // reacquiring the monitor
    park(t, m.entry, [&] { return m.owner == nullptr; }, 0);
  }
  m.owner = t;
  m.count = saved;
  check_interrupted(t);
}

void Runtime::monitor_notify(Handle h, bool all) {
  VmThread* t = running_;
  Object& o = nonnull(h, "notify() sur une référence null");
  if (!o.monitor || o.monitor->owner != t) {
    throw_new("Ljava/lang/IllegalMonitorStateException;", "object not locked by thread before notify()");
  }
  Monitor& m = *o.monitor;
  if (m.waiters.empty()) return;
  if (all) {
    for (Monitor::Waiter* w : m.waiters) w->notified = true;
    m.waiters.clear();
  } else {
    m.waiters.front()->notified = true;
    m.waiters.erase(m.waiters.begin());
  }
  m.waitset.notify_all();
}

}  // namespace aa::rt
