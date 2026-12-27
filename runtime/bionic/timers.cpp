// Timers whose expirations are signals: timer_create and its kin (posix_timers.cpp at
// android-17.0.0_r1 over the kernel's posix-timers.c), setitimer and alarm. A timer of Windows' thread
// pool counts the time; the signal goes through signals.cpp, one at a time for each timer: those that
// expire while it is pending are its overrun. A SIGEV_THREAD timer calls its function on a thread of its
// own, "POSIX timer <n>", with its creator's mask and SIGRTMIN blocked, as bionic does. The clocks of CPU
// time are looked at again when the time left could have passed on every processor.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "common/clock.h"
#include "internal.h"

namespace aa::bionic {

namespace {

constexpr int64_t kSecond = 1000000000;
constexpr int kNsig = 64;
constexpr int kSigAlrm = 14, kSigVtalrm = 26, kSigProf = 27;
constexpr int32_t kSiTimer = -2, kSiKernel = 0x80;

struct Itimerspec {
  int64_t interval_sec, interval_nsec, value_sec, value_nsec;
};
struct Itimerval {
  int64_t interval_sec, interval_usec, value_sec, value_usec;
};
struct Sigevent {  // LP64
  uint64_t value;
  int32_t signo, notify;
  union {
    int32_t tid;
    struct {
      void(AA_SYSV* function)(uint64_t);
      const void* attributes;
    } thread;
    int32_t pad[12];
  };
};
static_assert(sizeof(Sigevent) == 64);
constexpr int kSigevSignal = 0, kSigevNone = 1, kSigevThread = 2, kSigevThreadId = 4;

int64_t filetime(const FILETIME& t) { return int64_t(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) * 100; }
int64_t user_nanos() {
  FILETIME c, e, k, u;
  return GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u) ? filetime(u) : -1;
}

// What a timer counts: a wall or monotonic clock, or a CPU clock by its id.
struct Clock {
  enum Kind { kReal, kMonotonic, kCpu, kUser } kind = kMonotonic;
  int id = 0;
  bool of_thread = false;

  int64_t now() const {
    switch (kind) {
      case kReal: return clock::unix_millis() * 1000000;
      case kMonotonic: return clock::monotonic_nanos();
      case kUser: return user_nanos();
      case kCpu: break;
    }
    return cpu_clock_nanos(id);
  }
  // When to look, `left` before the expiration.
  int64_t delay(int64_t left) const {
    if (kind == kReal || kind == kMonotonic) return left;
    static const int64_t processors = std::max<int64_t>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    return std::max<int64_t>(left / (of_thread ? 1 : processors), 1000000);
  }
};

// The thread of ours that has used the most CPU time since the last call: the one the kernel would find
// running when a timer of the process's CPU time expires.
uint32_t busiest_thread() {
  static std::mutex lock;
  static std::map<uint32_t, int64_t> before;
  std::lock_guard<std::mutex> guard(lock);
  std::map<uint32_t, int64_t> now;
  uint32_t best = 0;
  int64_t most = -1;
  for (const uint32_t tid : signal_threads()) {
    const int64_t used = cpu_clock_nanos(int(~tid << 3 | 6));  // its clock (time.cpp)
    if (used < 0) continue;
    now[tid] = used;
    const auto it = before.find(tid);
    const int64_t spent = used - (it == before.end() ? 0 : it->second);
    if (spent > most) best = tid, most = spent;
  }
  before = std::move(now);
  return best;
}

class Timer {
 public:
  // `expire` is called with the number of expirations, from the pool's thread.
  Timer(Clock clock, std::function<void(int64_t)> expire) : clock_(clock), expire_(std::move(expire)) {
    timer_ = CreateThreadpoolTimer(&Timer::look, this, nullptr);
  }
  ~Timer() {
    if (!timer_) return;
    stop();
    CloseThreadpoolTimer(timer_);
  }
  Timer(const Timer&) = delete;
  Timer& operator=(const Timer&) = delete;
  bool ok() const { return timer_ != nullptr; }

  // The time left (1 ns for one that is due) and the interval.
  std::pair<int64_t, int64_t> get() {
    SignalsDeferred deferred;
    std::lock_guard<std::mutex> guard(lock_);
    return left();
  }
  std::pair<int64_t, int64_t> set(int64_t value, int64_t interval, bool absolute) {
    SignalsDeferred deferred;
    std::lock_guard<std::mutex> one(set_lock_);
    stop();
    std::lock_guard<std::mutex> guard(lock_);
    const auto before = left();
    interval_ = interval;
    next_ = value == 0 ? 0 : absolute ? value : later(clock_.now(), value);
    if (next_) arm(clock_.now());
    return before;
  }

 private:
  static int64_t later(int64_t t, int64_t by) { return by > INT64_MAX - t ? INT64_MAX : t + by; }
  std::pair<int64_t, int64_t> left() const {
    return {next_ ? std::max<int64_t>(1, next_ - clock_.now()) : 0, interval_};
  }
  void stop() {  // without lock_: a look under way ends first
    SetThreadpoolTimer(timer_, nullptr, 0, 0);
    WaitForThreadpoolTimerCallbacks(timer_, TRUE);
  }
  void arm(int64_t now) {
    const int64_t wait = std::max<int64_t>(0, clock_.delay(next_ - now));
    ULARGE_INTEGER due;
    due.QuadPart = uint64_t(-((wait + 99) / 100));
    FILETIME ft{due.LowPart, due.HighPart};
    SetThreadpoolTimer(timer_, &ft, 0, 0);
  }
  static void CALLBACK look(PTP_CALLBACK_INSTANCE, void* self, PTP_TIMER) {
    auto* t = static_cast<Timer*>(self);
    int64_t count = 1;
    {
      std::lock_guard<std::mutex> guard(t->lock_);
      if (t->next_ == 0) return;
      const int64_t now = t->clock_.now();
      if (now < 0) {  // the clock's thread has ended
        t->next_ = 0;
        return;
      }
      if (now < t->next_) return t->arm(now);
      if (t->interval_ > 0) {
        count += (now - t->next_) / t->interval_;
        t->next_ = later(t->next_, count * t->interval_);
        t->arm(now);
      } else {
        t->next_ = 0;
      }
    }
    t->expire_(count);
  }

  const Clock clock_;
  const std::function<void(int64_t)> expire_;
  std::mutex set_lock_, lock_;
  int64_t next_ = 0, interval_ = 0;  // nanoseconds of the clock; next_ 0: not armed
  PTP_TIMER timer_ = nullptr;
};

// One expiration more of a timer that has a signal: sent, or counted while the last is pending.
void send(const std::shared_ptr<TimerEvent>& event, int64_t count, const std::function<void()>& signal) {
  const auto add = [&](int64_t n) {
    int now = event->overrun.load();
    while (!event->overrun.compare_exchange_weak(now, int(std::min<int64_t>(INT32_MAX, now + n)))) {
    }
  };
  if (event->queued.exchange(true)) return add(count);
  add(count - 1);
  signal();
}

// --- timer_create -------------------------------------------------------------------------------

// The thread of a SIGEV_THREAD timer, which outlives timer_delete when that is called from its function.
struct Caller {
  void(AA_SYSV* function)(uint64_t);
  uint64_t value;
  std::shared_ptr<TimerEvent> event;
  std::string name;
  std::mutex lock;
  std::condition_variable changed;
  bool deleted = false;
};
void* AA_SYSV call_function(void* p) {
  const std::unique_ptr<std::shared_ptr<Caller>> own(static_cast<std::shared_ptr<Caller>*>(p));
  Caller& c = **own;
  const std::wstring name(c.name.begin(), c.name.end());
  SetThreadDescription(GetCurrentThread(), name.c_str());
  for (;;) {
    {
      std::unique_lock<std::mutex> guard(c.lock);
      c.changed.wait(guard, [&] { return c.deleted || c.event->queued.load(); });
      if (c.deleted) return nullptr;
      c.event->queued = false;
      c.event->last_overrun = c.event->overrun.exchange(0);
    }
    c.function(c.value);
  }
}

struct PosixTimer {
  std::shared_ptr<TimerEvent> event = std::make_shared<TimerEvent>();
  std::shared_ptr<Caller> caller;
  std::unique_ptr<Timer> timer;
};

std::mutex g_lock;
std::map<void*, std::shared_ptr<PosixTimer>>& timers() {
  static auto* m = new std::map<void*, std::shared_ptr<PosixTimer>>;
  return *m;
}
std::shared_ptr<PosixTimer> timer_of(void* id) {
  SignalsDeferred deferred;
  std::lock_guard<std::mutex> guard(g_lock);
  const auto it = timers().find(id);
  if (it == timers().end()) set_errno(kEINVAL);
  return it == timers().end() ? nullptr : it->second;
}

// The clock of an id, or the error the kernel gives (posix_timer_create).
int clock_of(int id, Clock& clock) {
  switch (id) {
    case 0: clock.kind = Clock::kReal; return 0;
    case 1:
    case 7: clock.kind = Clock::kMonotonic; return 0;  // CLOCK_BOOTTIME: no suspension here
    case 4:
    case 5:
    case 6: return 95;  // EOPNOTSUPP: CLOCK_MONOTONIC_RAW, the coarse ones
    case 8:
    case 9: return kEPERM;  // the alarms: CAP_WAKE_ALARM
    case 11: return kEINVAL;  // CLOCK_TAI: not a clock here
    default: break;
  }
  if (id > 3) return kEINVAL;
  clock.kind = Clock::kCpu;
  clock.id = id == 3 ? int(~signal_self() << 3 | 6) : id;
  clock.of_thread = id == 3 || (id < 0 && (id & 4));
  return cpu_clock_nanos(clock.id) < 0 ? kEINVAL : 0;
}

int AA_SYSV bi_timer_create(int clock_id, const Sigevent* asked, void** out) {
  Clock clock;
  if (const int e = clock_of(clock_id, clock)) return fail(e);
  static std::atomic<int> next_id{0};
  auto t = std::make_shared<PosixTimer>();
  Sigevent event{};
  if (asked) event = *asked;
  else event.signo = kSigAlrm;
  if (event.notify == kSigevThread) {
    if (!event.thread.function) return fail(kEINVAL);
  } else if (event.notify != kSigevNone) {
    if (event.notify != kSigevSignal && event.notify != (kSigevSignal | kSigevThreadId)) return fail(kEINVAL);
    if (event.signo < 1 || event.signo > kNsig) return fail(kEINVAL);
  }
  t->event->id = next_id++;
  if (!asked) event.value = uint64_t(uint32_t(t->event->id));
  std::function<void(int64_t)> expire;
  const std::shared_ptr<TimerEvent> e = t->event;
  if (event.notify == kSigevThread) {
    t->caller = std::make_shared<Caller>();
    t->caller->function = event.thread.function;
    t->caller->value = event.value;
    t->caller->event = e;
    t->caller->name = "POSIX timer " + std::to_string(e->id);
    expire = [e, caller = t->caller](int64_t count) {
      send(e, count, [&] {
        std::lock_guard<std::mutex> guard(caller->lock);
        caller->changed.notify_one();
      });
    };
  } else if (event.notify == kSigevNone) {
    expire = [](int64_t) {};
  } else {
    const uint32_t creator = signal_self();
    const uint32_t tid = event.notify & kSigevThreadId ? uint32_t(event.tid) : 0;
    if (tid && cpu_clock_nanos(int(~tid << 3 | 6)) < 0) return fail(kEINVAL);  // not a thread of ours
    expire = [e, tid, creator, sig = event.signo, value = event.value](int64_t count) {
      send(e, count, [&] {
        if (signal_from_kernel(tid, creator, sig, kSiTimer, value, e) != 0) e->queued = false;
      });
    };
  }
  t->timer = std::make_unique<Timer>(clock, std::move(expire));
  if (!t->timer->ok()) return fail(kEAGAIN);
  if (t->caller) {
    const uint64_t mask = signal_mask();
    set_signal_mask(mask | uint64_t(1) << 31);  // SIGRTMIN, which bionic's thread waits for
    auto own = std::make_unique<std::shared_ptr<Caller>>(t->caller);
    const int error = start_detached_thread(event.thread.attributes, &call_function, own.get());
    set_signal_mask(mask);
    if (error) return fail(error);
    own.release();
  }
  SignalsDeferred deferred;
  std::lock_guard<std::mutex> guard(g_lock);
  timers()[t.get()] = t;
  *out = t.get();
  return 0;
}

int AA_SYSV bi_timer_delete(void* id) {
  SignalsDeferred deferred;
  std::shared_ptr<PosixTimer> t;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    const auto it = timers().find(id);
    if (it == timers().end()) return fail(kEINVAL);
    t = it->second;
    timers().erase(it);
  }
  t->timer->set(0, 0, false);
  if (t->caller) {
    std::lock_guard<std::mutex> guard(t->caller->lock);
    t->caller->deleted = true;
    t->caller->changed.notify_one();
  }
  return 0;
}

bool valid(int64_t seconds, int64_t part, int64_t most) { return seconds >= 0 && part >= 0 && part < most; }
int64_t nanos(int64_t seconds, int64_t ns) { return seconds > INT64_MAX / kSecond - 1 ? INT64_MAX : seconds * kSecond + ns; }
Itimerspec to_spec(std::pair<int64_t, int64_t> t) {
  return {t.second / kSecond, t.second % kSecond, t.first / kSecond, t.first % kSecond};
}

int AA_SYSV bi_timer_settime(void* id, int flags, const Itimerspec* value, Itimerspec* old) {
  const auto t = timer_of(id);
  if (!t) return -1;
  if (!value || !valid(value->value_sec, value->value_nsec, kSecond) || !valid(value->interval_sec, value->interval_nsec, kSecond)) {
    return fail(kEINVAL);
  }
  const auto before = t->timer->set(nanos(value->value_sec, value->value_nsec),
                                    nanos(value->interval_sec, value->interval_nsec), flags & 1 /* TIMER_ABSTIME */);
  if (old) *old = to_spec(before);
  return 0;
}
int AA_SYSV bi_timer_gettime(void* id, Itimerspec* out) {
  const auto t = timer_of(id);
  if (!t) return -1;
  *out = to_spec(t->timer->get());
  return 0;
}
int AA_SYSV bi_timer_getoverrun(void* id) {
  const auto t = timer_of(id);
  return t ? t->event->last_overrun.load() : -1;
}

// --- setitimer, alarm -----------------------------------------------------------------------------

// ITIMER_REAL, ITIMER_VIRTUAL (the process's own code) and ITIMER_PROF (with the kernel's for it). The
// signal of the first asks the thread that set it, that of the others the thread that ran the most.
std::atomic<uint32_t> g_real_owner{0};
Timer& interval_timer(int which) {
  static const auto make = [](int w) {
    Clock clock;
    if (w == 1) clock.kind = Clock::kUser;
    if (w == 2) clock.kind = Clock::kCpu, clock.id = 2;
    return new Timer(clock, [w](int64_t) {
      const int sig = w == 0 ? kSigAlrm : w == 1 ? kSigVtalrm : kSigProf;
      signal_from_kernel(0, w ? busiest_thread() : g_real_owner.load(), sig, kSiKernel, 0, nullptr);
    });
  };
  static Timer* const all[3] = {make(0), make(1), make(2)};
  return *all[which];
}
Itimerval to_val(std::pair<int64_t, int64_t> t) {
  const auto up = [](int64_t ns) { return ns / 1000 + (ns % 1000 ? 1 : 0); };
  const int64_t value = up(t.first), interval = up(t.second);
  return {interval / 1000000, interval % 1000000, value / 1000000, value % 1000000};
}

int AA_SYSV bi_getitimer(int which, Itimerval* out) {
  if (which < 0 || which > 2) return fail(kEINVAL);
  if (!out) return fail(kEFAULT);
  *out = to_val(interval_timer(which).get());
  return 0;
}
int AA_SYSV bi_setitimer(int which, const Itimerval* value, Itimerval* old) {
  const Itimerval v = value ? *value : Itimerval{};  // as the kernel, which stops the timer without one
  if (!valid(v.value_sec, v.value_usec, 1000000) || !valid(v.interval_sec, v.interval_usec, 1000000)) return fail(kEINVAL);
  if (which < 0 || which > 2) return fail(kEINVAL);
  if (which == 0) g_real_owner = signal_self();
  const auto before = interval_timer(which).set(nanos(v.value_sec, v.value_usec * 1000),
                                                nanos(v.interval_sec, v.interval_usec * 1000), false);
  if (old) *old = to_val(before);
  return 0;
}
unsigned AA_SYSV bi_alarm(unsigned seconds) {  // alarm.c
  const Itimerval v{0, 0, seconds, 0};
  Itimerval old{};
  if (bi_setitimer(0, &v, &old) == -1) return unsigned(-1);
  return unsigned(old.value_sec + (old.value_usec ? 1 : 0));
}

}  // namespace

void add_timers(Table& t) {
  t["timer_create"] = addr(&bi_timer_create);
  t["timer_delete"] = addr(&bi_timer_delete);
  t["timer_settime"] = addr(&bi_timer_settime);
  t["timer_gettime"] = addr(&bi_timer_gettime);
  t["timer_getoverrun"] = addr(&bi_timer_getoverrun);
  t["setitimer"] = addr(&bi_setitimer);
  t["getitimer"] = addr(&bi_getitimer);
  t["alarm"] = addr(&bi_alarm);
}

}  // namespace aa::bionic
