// time.h and sys/time.h on the runtime's clocks (common/clock.h): the .so sees the same wall
// clock as System.currentTimeMillis (anyandroid exec --wall-clock included) and the same
// monotonic clock as System.nanoTime. time_t, long and the fields of timespec and timeval are 64
// bits for the .so.

#include <windows.h>

#include <cstdint>
#include <cstdio>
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

// Calendar conversions (gmtime_r, localtime_r, timegm, mktime) on bionic's struct tm of LP64.
// The device has no persist.sys.timezone, so bionic's local time zone is "GMT": local time is
// UTC here too.
struct Tm {
  int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
  int64_t tm_gmtoff;
  const char* tm_zone;
};
int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {  // proleptic Gregorian, 1970-01-01 = 0
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
Tm* to_tm(int64_t t, Tm* out) {
  int64_t days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
  int64_t secs = t - days * 86400;
  int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp + (mp < 10 ? 3 : -9);
  int64_t y = yoe + era * 400 + (m <= 2);
  if (y - 1900 > INT32_MAX || y - 1900 < INT32_MIN) return set_errno(kEOVERFLOW), nullptr;
  out->tm_year = int(y - 1900);
  out->tm_mon = int(m - 1);
  out->tm_mday = int(d);
  out->tm_hour = int(secs / 3600);
  out->tm_min = int(secs / 60 % 60);
  out->tm_sec = int(secs % 60);
  out->tm_wday = int(((days % 7) + 11) % 7);  // 1970-01-01 was a Thursday
  out->tm_yday = int(days - days_from_civil(y, 1, 1));
  out->tm_isdst = 0;
  out->tm_gmtoff = 0;
  out->tm_zone = "GMT";
  return out;
}
Tm* AA_SYSV bi_gmtime_r(const int64_t* t, Tm* out) { return to_tm(*t, out); }
Tm* AA_SYSV bi_gmtime(const int64_t* t) {
  thread_local Tm tm;
  return to_tm(*t, &tm);
}
// timegm and mktime normalize the fields (a day 32 is the next month's first) and fill tm_wday
// and tm_yday, as POSIX asks.
int64_t AA_SYSV bi_timegm(Tm* tm) {
  int64_t mon = tm->tm_mon, year = int64_t(tm->tm_year) + 1900;
  year += mon >= 0 ? mon / 12 : -((11 - mon) / 12);
  mon = ((mon % 12) + 12) % 12;
  int64_t t = days_from_civil(year, mon + 1, 1) * 86400 + (int64_t(tm->tm_mday) - 1) * 86400 +
              int64_t(tm->tm_hour) * 3600 + int64_t(tm->tm_min) * 60 + tm->tm_sec;
  to_tm(t, tm);
  return t;
}
// asctime_r and ctime_r (tzcode's asctime.c): "Thu Jan  1 00:00:00 1970\n", 26 bytes at least.
char* AA_SYSV bi_asctime_r(const Tm* tm, char* out) {
  if (!tm) return set_errno(kEINVAL), std::strcpy(out, "??? ??? ?? ??:??:?? ????\n");
  static const char days[] = "SunMonTueWedThuFriSat", months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char* day = tm->tm_wday >= 0 && tm->tm_wday < 7 ? days + 3 * tm->tm_wday : "???";
  const char* month = tm->tm_mon >= 0 && tm->tm_mon < 12 ? months + 3 * tm->tm_mon : "???";
  char text[80];
  const int n = std::snprintf(text, sizeof text, "%.3s %.3s%3d %.2d:%.2d:%.2d %lld\n", day, month, tm->tm_mday, tm->tm_hour,
                              tm->tm_min, tm->tm_sec, 1900ll + tm->tm_year);
  if (n >= 26) return set_errno(kEOVERFLOW), nullptr;  // more than the 26 bytes a caller must give
  return static_cast<char*>(std::memcpy(out, text, size_t(n) + 1));
}
char* AA_SYSV bi_asctime(const Tm* tm) {
  thread_local char text[32];
  return bi_asctime_r(tm, text);
}
char* AA_SYSV bi_ctime_r(const int64_t* t, char* out) {
  Tm tm;
  return to_tm(*t, &tm) ? bi_asctime_r(&tm, out) : nullptr;
}
char* AA_SYSV bi_ctime(const int64_t* t) {
  Tm tm;
  return to_tm(*t, &tm) ? bi_asctime(&tm) : nullptr;
}

}  // namespace

void add_time(Table& t) {
  t["gmtime_r"] = addr(&bi_gmtime_r);
  t["gmtime"] = addr(&bi_gmtime);
  t["localtime_r"] = addr(&bi_gmtime_r);
  t["localtime"] = addr(&bi_gmtime);
  t["timegm"] = addr(&bi_timegm);
  t["timegm64"] = addr(&bi_timegm);
  t["mktime"] = addr(&bi_timegm);
  t["asctime"] = addr(&bi_asctime);
  t["asctime_r"] = addr(&bi_asctime_r);
  t["ctime"] = addr(&bi_ctime);
  t["ctime_r"] = addr(&bi_ctime_r);
  t["clock_gettime"] = addr(&bi_clock_gettime);
  t["clock_getres"] = addr(&bi_clock_getres);
  t["gettimeofday"] = addr(&bi_gettimeofday);
  t["time"] = addr(&bi_time);
  t["nanosleep"] = addr(&bi_nanosleep);
  t["usleep"] = addr(&bi_usleep);
  t["sleep"] = addr(&bi_sleep);
  t["clock"] = addr(&bi_clock);
}

}  // namespace aa::bionic
