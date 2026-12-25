// time.h (test_bionic.cpp, test_arm64.cpp), called as a library of the NDK calls it, on x86_64 and
// on arm64: time zones, conversions, strftime and strptime. Declarations and expected results are
// bionic's (android-17.0.0_r1). The test gives a tzdata of its own, with the zone Test/Paris:
// CET-1CEST by rule from 1997, after the changes of 1906, 1995 and 1996. Each function returns 0, or
// the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { ENOENT = 2, EINVAL = 22, ERANGE = 34, EOVERFLOW = 75 };

struct tm {
  int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
  long tm_gmtoff;
  const char* tm_zone;
};
typedef struct zone* timezone_t;
extern int* __errno(void);
#define errno (*__errno())
extern int strcmp(const char*, const char*), setenv(const char*, const char*, int), unsetenv(const char*);
extern void* memset(void*, int, size_t);
extern struct tm *localtime(const long*), *localtime_r(const long*, struct tm*), *gmtime_r(const long*, struct tm*);
extern struct tm *gmtime(const long*), *localtime_rz(timezone_t, const long*, struct tm*);
extern long mktime(struct tm*), timegm(struct tm*), timelocal(struct tm*), mktime_z(timezone_t, struct tm*);
extern timezone_t tzalloc(const char*);
extern void tzfree(timezone_t), tzset(void);
extern char* tzname[2];
extern long timezone;
extern int daylight;
extern size_t strftime(char*, size_t, const char*, const struct tm*), wcsftime(wchar_t*, size_t, const wchar_t*, const struct tm*);
extern char *strptime(const char*, const char*, struct tm*), *ctime_r(const long*, char*), *asctime_r(const struct tm*, char*);

static int is(const struct tm* t, int year, int month, int day, int hour, int minute, int second, int dst, long offset, const char* zone) {
  return t && t->tm_year == year - 1900 && t->tm_mon == month - 1 && t->tm_mday == day && t->tm_hour == hour &&
         t->tm_min == minute && t->tm_sec == second && t->tm_isdst == dst && t->tm_gmtoff == offset && !strcmp(t->tm_zone, zone);
}
static struct tm at(int year, int month, int day, int hour, int minute, int second, int dst) {
  struct tm t;
  memset(&t, 0, sizeof t);
  t.tm_year = year - 1900, t.tm_mon = month - 1, t.tm_mday = day;
  t.tm_hour = hour, t.tm_min = minute, t.tm_sec = second, t.tm_isdst = dst;
  return t;
}

int utc_times(void) {
  struct tm t;
  long s = 0;
  CHECK(is(gmtime_r(&s, &t), 1970, 1, 1, 0, 0, 0, 0, 0, "UTC") && t.tm_wday == 4 && t.tm_yday == 0);
  s = -1;
  CHECK(is(gmtime(&s), 1969, 12, 31, 23, 59, 59, 0, 0, "UTC") && gmtime(&s)->tm_yday == 364 && gmtime(&s)->tm_wday == 3);
  s = 951782400;
  CHECK(is(gmtime_r(&s, &t), 2000, 2, 29, 0, 0, 0, 0, 0, "UTC") && t.tm_yday == 59 && t.tm_wday == 2);
  s = 67768036191676799L;  // the last second whose year fits in tm_year
  CHECK(gmtime_r(&s, &t) && t.tm_year == 0x7fffffff && t.tm_mon == 11 && t.tm_mday == 31 && t.tm_hour == 23 && t.tm_sec == 59);
  s += 1;
  errno = 0;
  CHECK(!gmtime_r(&s, &t) && errno == EOVERFLOW);
  t = at(2024, 14, 32, 25, 61, 61, 0);  // February 2025, the 32nd, 25:61:61
  CHECK(timegm(&t) == 1741140121 && is(&t, 2025, 3, 5, 2, 2, 1, 0, 0, "UTC"));
  return 0;
}

int local_times(void) {
  struct tm t;
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  long s = 1782907200;  // 2026-07-01T12:00:00Z
  CHECK(is(localtime_r(&s, &t), 2026, 7, 1, 14, 0, 0, 1, 7200, "CEST") && t.tm_wday == 3 && t.tm_yday == 181);
  CHECK(!strcmp(tzname[0], "CET") && !strcmp(tzname[1], "CEST") && timezone == -3600 && daylight == 1);
  CHECK(mktime(&t) == s);
  s = 1798113600;  // 2026-12-24T12:00:00Z
  CHECK(is(localtime(&s), 2026, 12, 24, 13, 0, 0, 0, 3600, "CET"));
  // The change of March 29th 2026, 01:00 UTC, and that of October 25th.
  s = 1774745999;
  CHECK(is(localtime(&s), 2026, 3, 29, 1, 59, 59, 0, 3600, "CET") && (++s, is(localtime(&s), 2026, 3, 29, 3, 0, 0, 1, 7200, "CEST")));
  t = at(2026, 10, 25, 2, 30, 0, 1);
  CHECK(mktime(&t) == 1792888200 && t.tm_gmtoff == 7200 && t.tm_wday == 0);
  t = at(2026, 10, 25, 2, 30, 0, 0);
  CHECK(mktime(&t) == 1792891800 && t.tm_gmtoff == 3600);
  t = at(2026, 7, 1, 12, 0, 0, 0);  // standard time asked for in summer: an hour later on the clock
  CHECK(mktime(&t) == 1782903600 && is(&t, 2026, 7, 1, 13, 0, 0, 1, 7200, "CEST"));
  t = at(2026, 7, 1, 12, 0, 0, 0);
  CHECK(timelocal(&t) == 1782900000 && t.tm_isdst == 1);
  // The rule goes on for ever, both ways.
  s = 7258161600;  // 2200-01-01T12:00:00Z
  CHECK(is(localtime(&s), 2200, 1, 1, 13, 0, 0, 0, 3600, "CET"));
  s = 253394395200;  // 9999-10-01T12:00:00Z
  CHECK(is(localtime(&s), 9999, 10, 1, 14, 0, 0, 1, 7200, "CEST") && (t = *localtime(&s), mktime(&t)) == s);
  setenv("TZ", "AEST-10AEDT,M10.1.0,M4.1.0/3", 1);  // the southern summer
  s = 1767225600;                                    // 2026-01-01T00:00:00Z
  CHECK(is(localtime(&s), 2026, 1, 1, 11, 0, 0, 1, 39600, "AEDT"));
  setenv("TZ", "<+0530>-5:30", 1);
  CHECK(is(localtime(&s), 2026, 1, 1, 5, 30, 0, 0, 19800, "+0530") && timezone == -19800 && daylight == 0);
  setenv("TZ", "EST5EDT", 1);  // the United States' rule
  s = 1782907200;
  CHECK(is(localtime(&s), 2026, 7, 1, 8, 0, 0, 1, -14400, "EDT"));
  setenv("TZ", "Nulle/Part", 1);
  CHECK(is(localtime(&s), 2026, 7, 1, 12, 0, 0, 0, 0, "UTC") && timezone == 0);
  unsetenv("TZ");
  return 0;
}

int named_zones(void) {
  struct tm t;
  long s = 804168000;  // 1995-06-26T12:00:00Z
  timezone_t z = tzalloc("Test/Paris");
  CHECK(z && is(localtime_rz(z, &s, &t), 1995, 6, 26, 14, 0, 0, 1, 7200, "CEST") && mktime_z(z, &t) == s);
  s = 0;
  CHECK(is(localtime_rz(z, &s, &t), 1970, 1, 1, 1, 0, 0, 0, 3600, "CET"));
  s = -2000000001;  // before the first change
  CHECK(is(localtime_rz(z, &s, &t), 1906, 8, 16, 20, 36, 0, 0, 561, "LMT") && mktime_z(z, &t) == s);
  s = 1782907200;
  CHECK(is(localtime_rz(z, &s, &t), 2026, 7, 1, 14, 0, 0, 1, 7200, "CEST"));
  s = 48038788800;  // 3492-04-15T12:00:00Z
  CHECK(is(localtime_rz(z, &s, &t), 3492, 4, 15, 14, 0, 0, 1, 7200, "CEST") && mktime_z(z, &t) == s);
  tzfree(z);
  errno = 0;
  CHECK(!tzalloc("Nulle/Part") && errno == ENOENT);
  setenv("TZ", "Test/Paris", 1);
  tzset();
  CHECK(!strcmp(tzname[0], "CET") && !strcmp(tzname[1], "CEST") && timezone == -3600 && daylight);
  char b[32];
  CHECK(ctime_r(&s, b) && !strcmp(b, "Fri Apr 15 14:00:00 3492\n"));
  unsetenv("TZ");
  return 0;
}
// persist.sys.timezone, that the test gives.
int device_zone(void) {
  long s = 1782907200;
  CHECK(is(localtime(&s), 2026, 7, 1, 14, 0, 0, 1, 7200, "CEST"));
  return 0;
}

static char g_text[128];
static int says(const struct tm* t, const char* format, const char* expected) {
  return strftime(g_text, sizeof g_text, format, t) > 0 && !strcmp(g_text, expected);
}
int formatted_dates(void) {
  long s = 1767589445;  // 2026-01-05T05:04:05Z, a Monday
  struct tm t;
  gmtime_r(&s, &t);
  CHECK(says(&t, "%Y-%m-%d %H:%M:%S %Z %z|%%", "2026-01-05 05:04:05 UTC +0000|%"));
  CHECK(says(&t, "%A %a %B %b %h", "Monday Mon January Jan Jan") && says(&t, "%^A %#a %^b %#p %P", "MONDAY mON JAN am am"));
  CHECK(says(&t, "%c|%x|%X|%D|%F|%T|%R|%r", "Mon Jan  5 05:04:05 2026|01/05/26|05:04:05|01/05/26|2026-01-05|05:04:05|05:04|05:04:05 AM"));
  CHECK(says(&t, "%e|%k|%l|%_d|%-d|%0e|%-H|%_j|%j|%-j", " 5| 5| 5| 5|5|05|5|  5|005|5"));
  CHECK(says(&t, "%C|%y|%G|%g|%V|%u|%w|%U|%W|%I", "20|26|2026|26|02|1|1|01|01|05"));
  CHECK(says(&t, "%v|%+|%EY|%Od|%Q", " 5-Jan-2026|Mon Jan  5 05:04:05 UTC 2026|2026|05|Q"));
  setenv("TZ", "UTC0", 1);  // %s reads the fields as local time
  CHECK(says(&t, "%s", "1767589445") && setenv("TZ", "CET-1", 1) == 0 && says(&t, "%s", "1767585845"));
  unsetenv("TZ");
  s = 1735603200;  // 2024-12-31, in the first ISO week of 2025
  CHECK(gmtime_r(&s, &t) && says(&t, "%G-W%V-%u %U %W", "2025-W01-2 52 53"));
  t.tm_year = -1905;
  CHECK(says(&t, "%Y|%C|%y", "-005|-0|05"));
  t.tm_gmtoff = -12600;
  t.tm_wday = 9;
  CHECK(says(&t, "%z %a", "-0330 ?"));
  errno = 0;
  CHECK(strftime(g_text, 4, "%Y", &t) == 0 && errno == ERANGE && strftime(g_text, 5, "abcd", &t) == 4);
  wchar_t wide[16];
  CHECK(wcsftime(wide, 16, L"%d\u00e9", &t) == 3 && wide[2] == 0xe9);
  return 0;
}

int parsed_dates(void) {
  struct tm t;
  memset(&t, 0, sizeof t);
  const char* s = "2026-12-25T18:30:15+01:00!";
  CHECK(strptime(s, "%Y-%m-%dT%H:%M:%S%z", &t) == s + 25 && is(&(struct tm){.tm_sec = t.tm_sec, .tm_min = t.tm_min,
        .tm_hour = t.tm_hour, .tm_mday = t.tm_mday, .tm_mon = t.tm_mon, .tm_year = t.tm_year, .tm_gmtoff = t.tm_gmtoff,
        .tm_zone = ""}, 2026, 12, 25, 18, 30, 15, 0, 3600, "") && !t.tm_zone && t.tm_wday == 5 && t.tm_yday == 358);
  CHECK(strptime("friday, 5 FEBRUARY 99 11:07:08 pm", "%A, %d %B %y %I:%M:%S %p", &t) && t.tm_year == 99 && t.tm_mon == 1);
  CHECK(t.tm_mday == 5 && t.tm_hour == 23 && t.tm_wday == 5 && t.tm_yday == 35);
  CHECK(strptime("68 69", "%y", &t) && t.tm_year == 168 && strptime("69", "%y", &t) && t.tm_year == 69);
  CHECK(strptime("1968", "%C%y", &t) && t.tm_year == 168 && strptime("2168", "%C%y", &t) && t.tm_year == 268);
  CHECK(strptime("2024 060", "%Y %j", &t) && t.tm_mon == 1 && t.tm_mday == 29 && t.tm_wday == 4);
  CHECK(strptime("1000000000", "%s", &t) && t.tm_year == 101 && t.tm_mon == 8 && t.tm_mday == 9);
  CHECK(strptime("12:00 GMT", "%R %Z", &t) && !strcmp(t.tm_zone, "GMT") && strptime("PDT", "%z", &t) && t.tm_gmtoff == -25200 && t.tm_isdst == 1);
  CHECK(!strptime("13", "%m", &t) && !strptime("2026", "%Q", &t) && !strptime("x", "%d", &t) && !strptime("12", "%Ed", &t));
  CHECK(!strptime("13:00 AM", "%H:%M %p", &t) && strptime("12:00 am", "%I:%M %p", &t) && t.tm_hour == 0);
  return 0;
}
