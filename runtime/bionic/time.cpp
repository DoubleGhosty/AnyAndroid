// time.h and sys/time.h on the runtime's clocks (common/clock.h): the .so sees the same wall
// clock as System.currentTimeMillis (anyandroid exec --wall-clock included) and the same
// monotonic clock as System.nanoTime. time_t, long and the fields of timespec and timeval are 64
// bits for the .so.

#include <windows.h>

#include <cstdint>
#include <cstring>

#include "bionic/internal.h"
#include "common/clock.h"

namespace aa::bionic {

namespace {

struct Timespec {
  int64_t tv_sec, tv_nsec;
};
struct Timeval {
  int64_t tv_sec, tv_usec;
};

// Linux clock ids (time.h).
enum : int {
  kRealtime = 0, kMonotonic = 1, kProcessCpu = 2, kThreadCpu = 3, kMonotonicRaw = 4,
  kRealtimeCoarse = 5, kMonotonicCoarse = 6, kBoottime = 7,
};

int64_t filetime_nanos(const FILETIME& a, const FILETIME& b) {  // kernel + user, 100 ns units
  ULARGE_INTEGER x{}, y{};
  x.LowPart = a.dwLowDateTime, x.HighPart = a.dwHighDateTime;
  y.LowPart = b.dwLowDateTime, y.HighPart = b.dwHighDateTime;
  return int64_t(x.QuadPart + y.QuadPart) * 100;
}

int64_t process_cpu_nanos() {
  FILETIME c, e, k, u;
  return GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u) ? filetime_nanos(k, u) : 0;
}
int64_t thread_cpu_nanos() {
  FILETIME c, e, k, u;
  return GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u) ? filetime_nanos(k, u) : 0;
}
// The clocks of pthread_getcpuclockid and clock_getcpuclockid: the id of a thread or process of ours
// (0: the caller), negated, above three bits: 4 for a thread, then 2 (CPUCLOCK_SCHED; 0 and 1, the
// kernel's profiling clocks, count the same time here). -1 when it is gone.
int64_t dynamic_cpu_nanos(int id) {
  const DWORD who = DWORD(~(id >> 3));
  if ((id & 3) == 3) return -1;
  if (!(id & 4)) return who == 0 || who == GetCurrentProcessId() ? process_cpu_nanos() : -1;
  if (who == 0) return thread_cpu_nanos();
  const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, who);
  if (!thread) return -1;
  FILETIME c, e, k, u;
  const bool ours = GetProcessIdOfThread(thread) == GetCurrentProcessId() && GetThreadTimes(thread, &c, &e, &k, &u);
  CloseHandle(thread);
  return ours ? filetime_nanos(k, u) : -1;
}

// A wait of the clocks: what a signal handler left of it (EINTR), in `rem` too.
int sleep_nanos(int64_t ns, Timespec* rem) {
  const int64_t left = ns > 0 ? interruptible_sleep(ns) : 0;
  if (rem) *rem = {left / 1000000000, left % 1000000000};
  return left ? kEINTR : 0;
}
int64_t nanos_of(const Timespec& t) {  // a time too far to count: as late as can be
  return t.tv_sec > INT64_MAX / 1000000000 - 1 ? INT64_MAX : t.tv_sec * 1000000000 + t.tv_nsec;
}

int AA_SYSV bi_clock_gettime(int id, Timespec* ts) {
  int64_t ns;
  if (id < 0) {
    ns = dynamic_cpu_nanos(id);
    if (ns < 0) return fail(kEINVAL);
  } else
  switch (id) {
    case kRealtime:
    case kRealtimeCoarse: ns = clock::unix_millis() * 1000000; break;
    case kMonotonic:
    case kMonotonicRaw:
    case kMonotonicCoarse:
    case kBoottime: ns = clock::monotonic_nanos(); break;
    case kProcessCpu: ns = process_cpu_nanos(); break;
    case kThreadCpu: ns = thread_cpu_nanos(); break;
    default: return fail(kEINVAL);
  }
  ts->tv_sec = ns / 1000000000;
  ts->tv_nsec = ns % 1000000000;
  return 0;
}

int AA_SYSV bi_clock_getres(int id, Timespec* ts) {
  if (id > kBoottime || (id < 0 && dynamic_cpu_nanos(id) < 0)) return fail(kEINVAL);
  if (ts) {
    ts->tv_sec = 0;
    ts->tv_nsec = (id == kRealtime || id == kRealtimeCoarse) ? 1000000 : 100;  // wall clock: ms
  }
  return 0;
}

int AA_SYSV bi_gettimeofday(Timeval* tv, void*) {
  if (tv) {
    int64_t ms = clock::unix_millis();
    tv->tv_sec = ms / 1000;
    tv->tv_usec = (ms % 1000) * 1000;
  }
  return 0;
}

int64_t AA_SYSV bi_time(int64_t* out) {
  int64_t s = clock::unix_millis() / 1000;
  if (out) *out = s;
  return s;
}

int AA_SYSV bi_nanosleep(const Timespec* req, Timespec* rem) {
  if (!req || req->tv_nsec < 0 || req->tv_nsec >= 1000000000 || req->tv_sec < 0) return fail(kEINVAL);
  Timespec left;
  if (!sleep_nanos(nanos_of(*req), &left)) return 0;
  if (rem) *rem = left;
  return fail(kEINTR);
}
// clock_nanosleep: the error is the result. With TIMER_ABSTIME (1) the time is the clock's own.
int AA_SYSV bi_clock_nanosleep(int id, int flags, const Timespec* req, Timespec* rem) {
  if (id == kThreadCpu || id < 0 || id > kBoottime) return kEINVAL;
  if (id == kProcessCpu || id == kRealtimeCoarse || id == kMonotonicCoarse) return 95;  // EOPNOTSUPP
  if (!req) return kEFAULT;
  if (req->tv_nsec < 0 || req->tv_nsec >= 1000000000 || req->tv_sec < 0) return kEINVAL;
  int64_t ns = nanos_of(*req);
  const bool until = flags & 1;
  if (until) ns -= id == kRealtime ? clock::unix_millis() * 1000000 : clock::monotonic_nanos();
  Timespec left;
  if (!sleep_nanos(ns, &left)) return 0;
  if (rem && !until) *rem = left;
  return kEINTR;
}
int AA_SYSV bi_clock_getcpuclockid(int pid, int* clock) {
  const int id = int((~uint32_t(pid) << 3) | 2);
  if (dynamic_cpu_nanos(id) < 0) return kESRCH;
  *clock = id;
  return 0;
}
int AA_SYSV bi_thrd_sleep(const Timespec* duration, Timespec* rem) {  // threads.cpp: -1 for a signal
  return bi_nanosleep(duration, rem) == 0 ? 0 : error_number() == kEINTR ? -1 : -2;
}
// Setting the clocks needs CAP_SYS_TIME, which no application has.
int AA_SYSV bi_clock_settime(int id, const Timespec* ts) {
  if (id != kRealtime || !ts || ts->tv_nsec < 0 || ts->tv_nsec >= 1000000000) return fail(kEINVAL);
  return fail(kEPERM);
}
int AA_SYSV bi_settimeofday(const Timeval*, const void*) { return fail(kEPERM); }
int AA_SYSV bi_usleep(uint32_t us) {
  return sleep_nanos(int64_t(us) * 1000, nullptr) ? fail(kEINTR) : 0;
}
// sleep.cpp: the whole seconds left.
unsigned AA_SYSV bi_sleep(unsigned s) {
  Timespec left;
  if (!sleep_nanos(int64_t(s) * 1000000000, &left)) return 0;
  set_errno(kEINTR);
  return unsigned(left.tv_sec);
}
int64_t AA_SYSV bi_clock() { return process_cpu_nanos() / 1000; }  // CLOCKS_PER_SEC is 1000000

double AA_SYSV bi_difftime(int64_t a, int64_t b) { return double(a - b); }
// The base of timespec_get is the clock's id plus one (TIME_UTC is 1).
int AA_SYSV bi_timespec_get(Timespec* ts, int base) { return bi_clock_gettime(base - 1, ts) ? 0 : base; }
int AA_SYSV bi_timespec_getres(Timespec* ts, int base) { return bi_clock_getres(base - 1, ts) ? 0 : base; }

}  // namespace

int64_t cpu_clock_nanos(int id) {
  return id < 0 ? dynamic_cpu_nanos(id) : id == kProcessCpu ? process_cpu_nanos() : id == kThreadCpu ? thread_cpu_nanos() : -1;
}

void add_time(Table& t) {
  t["clock_gettime"] = addr(&bi_clock_gettime);
  t["clock_getres"] = addr(&bi_clock_getres);
  t["gettimeofday"] = addr(&bi_gettimeofday);
  t["time"] = addr(&bi_time);
  t["nanosleep"] = addr(&bi_nanosleep);
  t["clock_nanosleep"] = addr(&bi_clock_nanosleep);
  t["clock_getcpuclockid"] = addr(&bi_clock_getcpuclockid);
  t["clock_settime"] = addr(&bi_clock_settime);
  t["settimeofday"] = addr(&bi_settimeofday);
  t["thrd_sleep"] = addr(&bi_thrd_sleep);
  t["usleep"] = addr(&bi_usleep);
  t["sleep"] = addr(&bi_sleep);
  t["clock"] = addr(&bi_clock);
  t["difftime"] = addr(&bi_difftime);
  t["timespec_get"] = addr(&bi_timespec_get);
  t["timespec_getres"] = addr(&bi_timespec_getres);
}

}  // namespace aa::bionic
