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

int AA_SYSV bi_clock_gettime(int id, Timespec* ts) {
  int64_t ns;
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
  if (id < kRealtime || id > kBoottime) return fail(kEINVAL);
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

void sleep_nanos(int64_t ns) {
  if (ns <= 0) return;
  if (!clock::precise_sleep(ns)) Sleep(DWORD((ns + 999999) / 1000000));
}

int AA_SYSV bi_nanosleep(const Timespec* req, Timespec* rem) {
  if (!req || req->tv_nsec < 0 || req->tv_nsec >= 1000000000 || req->tv_sec < 0) return fail(kEINVAL);
  sleep_nanos(req->tv_sec * 1000000000 + req->tv_nsec);
  if (rem) *rem = {0, 0};  // never interrupted: no signals here
  return 0;
}
int AA_SYSV bi_usleep(uint32_t us) {
  sleep_nanos(int64_t(us) * 1000);
  return 0;
}
unsigned AA_SYSV bi_sleep(unsigned s) {
  sleep_nanos(int64_t(s) * 1000000000);
  return 0;
}
int64_t AA_SYSV bi_clock() { return process_cpu_nanos() / 1000; }  // CLOCKS_PER_SEC is 1000000

double AA_SYSV bi_difftime(int64_t a, int64_t b) { return double(a - b); }
// The base of timespec_get is the clock's id plus one (TIME_UTC is 1).
int AA_SYSV bi_timespec_get(Timespec* ts, int base) { return bi_clock_gettime(base - 1, ts) ? 0 : base; }
int AA_SYSV bi_timespec_getres(Timespec* ts, int base) { return bi_clock_getres(base - 1, ts) ? 0 : base; }

}  // namespace

void add_time(Table& t) {
  t["clock_gettime"] = addr(&bi_clock_gettime);
  t["clock_getres"] = addr(&bi_clock_getres);
  t["gettimeofday"] = addr(&bi_gettimeofday);
  t["time"] = addr(&bi_time);
  t["nanosleep"] = addr(&bi_nanosleep);
  t["usleep"] = addr(&bi_usleep);
  t["sleep"] = addr(&bi_sleep);
  t["clock"] = addr(&bi_clock);
  t["difftime"] = addr(&bi_difftime);
  t["timespec_get"] = addr(&bi_timespec_get);
  t["timespec_getres"] = addr(&bi_timespec_getres);
}

}  // namespace aa::bionic
