// The calendar half of time.h, after the tz code bionic builds (libc/tzcode/localtime.c,
// strftime.c, strptime.c and bionic.cpp, android-17.0.0_r1): time zones from the system image's
// tzdata, by $TZ, else by the property persist.sys.timezone; conversions both ways; strftime and
// strptime of the only locale, "C".

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bionic/internal.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

constexpr int64_t kMinute = 60, kHour = 3600, kDay = 86400;
constexpr int64_t kCycleSeconds = 146097 * kDay;  // 400 years of the Gregorian calendar
constexpr size_t kMaxTransitions = 2000, kMaxTypes = 256;
constexpr int kMonthDays[2][12] = {{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31},
                                   {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}};
const char* const kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* const kMonths[] = {"January", "February", "March",     "April",   "May",      "June",
                               "July",    "August",   "September", "October", "November", "December"};
const char kUtc[] = "UTC", kGmt[] = "GMT";

bool leap(int64_t y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
int year_days(int64_t y) { return leap(y) ? 366 : 365; }
int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {  // 1970-01-01 is 0
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

// --- Zones ----------------------------------------------------------------------------------------

struct Zone {
  struct Type {
    int32_t offset;  // seconds east of UTC
    bool dst;
    uint8_t name;    // where its abbreviation starts in `names`
  };
  std::vector<int64_t> at;    // transitions, and the type each starts
  std::vector<uint8_t> type;
  std::vector<Type> types;
  std::array<char, 256> names{};  // a struct tm points into it: at one address for the zone's life
  size_t names_size = 0;
  int first = 0;              // the type before the first transition
  bool back = false, ahead = false;  // the transitions repeat every 400 years before, after

  const char* name(const Type& t) const { return names.data() + t.name; }
  bool unspecified(size_t i) const { return !std::strcmp(name(types[i]), "-00"); }
};

// A POSIX rule: Jn (n without February 29), n (day of the year), Mm.w.d; then "/time".
struct Rule {
  enum { kJulian, kDayOfYear, kMonthWeekDay } kind;
  int day, week, month;
  int32_t time;

  // Seconds from the start of `year` in UTC, `offset` (west) being in force.
  int64_t seconds(int64_t year, int32_t offset) const {
    int64_t days = day;
    if (kind == kJulian) {
      days = day - 1 + (leap(year) && day >= 60);
    } else if (kind == kMonthWeekDay) {
      const int64_t first = days_from_civil(year, month, 1);
      int d = int((day - (first + 4) % 7 + 14) % 7);
      for (int i = 1; i < week && d + 7 < kMonthDays[leap(year)][month - 1]; ++i) d += 7;
      days = first + d - days_from_civil(year, 1, 1);
    }
    return days * kDay + time + offset;
  }
};

class PosixParser {
 public:
  explicit PosixParser(const char* s) : p_(s) {}
  bool abbreviation(std::string_view& out) {
    const char* start = p_;
    if (*p_ == '<') {
      start = ++p_;
      while (*p_ && *p_ != '>') ++p_;
      if (*p_ != '>') return false;
      out = {start, size_t(p_++ - start)};
    } else {
      while (*p_ && !(*p_ >= '0' && *p_ <= '9') && *p_ != ',' && *p_ != '-' && *p_ != '+') ++p_;
      out = {start, size_t(p_ - start)};
    }
    return !out.empty() && out.size() <= 254;
  }
  bool number(int& out, int min, int max) {
    if (*p_ < '0' || *p_ > '9') return false;
    out = 0;
    for (; *p_ >= '0' && *p_ <= '9'; ++p_) {
      if ((out = out * 10 + (*p_ - '0')) > max) return false;
    }
    return out >= min;
  }
  bool offset(int32_t& out) {  // [+-]hh[:mm[:ss]]
    const bool negative = *p_ == '-';
    if (*p_ == '-' || *p_ == '+') ++p_;
    int n;
    if (!number(n, 0, 24 * 7 - 1)) return false;
    out = n * int32_t(kHour);
    if (skip(':')) {
      if (!number(n, 0, 59)) return false;
      out += n * 60;
      if (skip(':')) {
        if (!number(n, 0, 60)) return false;
        out += n;
      }
    }
    if (negative) out = -out;
    return true;
  }
  bool rule(Rule& r) {
    if (skip('J')) {
      r.kind = Rule::kJulian;
      if (!number(r.day, 1, 365)) return false;
    } else if (skip('M')) {
      r.kind = Rule::kMonthWeekDay;
      if (!number(r.month, 1, 12) || !skip('.') || !number(r.week, 1, 5) || !skip('.') || !number(r.day, 0, 6)) return false;
    } else {
      r.kind = Rule::kDayOfYear;
      if (!number(r.day, 0, 365)) return false;
    }
    r.time = 2 * int32_t(kHour);
    return !skip('/') || offset(r.time);
  }
  bool skip(char c) {
    if (*p_ != c) return false;
    ++p_;
    return true;
  }
  char peek() const { return *p_; }
  void restart(const char* s) { p_ = s; }

 private:
  const char* p_;
};

// tzparse: the zone a POSIX string ("CET-1CEST,M3.5.0,M10.5.0/3") describes, its transitions
// written out for 401 years from the year of `after`.
bool parse_posix(const char* text, Zone& z, int64_t after = INT64_MIN) {
  PosixParser p(text);
  std::string_view standard, daylight;
  int32_t standard_offset, daylight_offset = 0;  // west of UTC, as written
  if (!p.abbreviation(standard) || !p.offset(standard_offset)) return false;
  z = Zone();
  z.types = {{-standard_offset, false, 0}};
  if (p.peek()) {
    if (!p.abbreviation(daylight)) return false;
    daylight_offset = standard_offset - int32_t(kHour);
    if (p.peek() && p.peek() != ',' && p.peek() != ';' && !p.offset(daylight_offset)) return false;
    if (!p.peek()) p.restart(",M3.2.0,M11.1.0");  // the United States' since 2007
    Rule start, end;
    if (!(p.skip(',') || p.skip(';')) || !p.rule(start) || !p.skip(',') || !p.rule(end) || p.peek()) return false;
    if (standard.size() + daylight.size() + 2 > z.names.size()) return false;
    z.types.push_back({-daylight_offset, true, uint8_t(standard.size() + 1)});
    // From 1970, or 1770 at the earliest, to the year `after` is in.
    int64_t year = 1969;
    while (after < days_from_civil(year, 1, 1) * kDay && year > 1970 - 200) --year;
    while (after > days_from_civil(year + 1, 1, 1) * kDay && year < 100000) ++year;
    const int64_t first_year = year;
    for (; year < first_year + 401 && z.at.size() + 2 <= kMaxTransitions; ++year) {
      int64_t from = start.seconds(year, standard_offset), to = end.seconds(year, daylight_offset);
      const bool reversed = to < from;  // the southern hemisphere: the year begins in summer time
      if (reversed) std::swap(from, to);
      if (!reversed && !(from < to && to - from < year_days(year) * kDay)) continue;  // all year
      const int64_t january = days_from_civil(year, 1, 1) * kDay;
      if (after <= january + from) z.at.push_back(january + from), z.type.push_back(!reversed);
      if (after <= january + to) z.at.push_back(january + to), z.type.push_back(reversed);
    }
    if (z.at.empty()) z.types.erase(z.types.begin());  // daylight saving time for ever
    else if (year - first_year > 400) z.back = z.ahead = true;
  }
  std::memcpy(z.names.data(), standard.data(), standard.size());
  z.names_size = standard.size() + 1;
  if (!daylight.empty()) {
    std::memcpy(z.names.data() + z.names_size, daylight.data(), daylight.size());
    z.names_size += daylight.size() + 1;
  }
  return true;
}

// The TZif data of `id` in the image's tzdata (__bionic_open_tzdata): the mainline module's, else
// the system's. ENOENT when the file that exists does not have it.
std::string zone_data(const char* id) {
  constexpr size_t kHeader = 24, kEntry = 52, kName = 40;
  for (const char* path : {"/apex/com.android.tzdata/etc/tz/tzdata", "/system/usr/share/zoneinfo/tzdata"}) {
    const int fd = fd_open(path, vfs::kO_RDONLY, 0);
    if (fd < 0) continue;
    const auto read_at = [&](int64_t at, size_t n) {
      std::string s(n, '\0');
      size_t got = 0;
      if (fd_seek(fd, at, 0) != at) return std::string();
      while (got < n) {
        const int64_t r = fd_read(fd, s.data() + got, n - got);
        if (r <= 0) return std::string();
        got += size_t(r);
      }
      return s;
    };
    const auto word = [](const std::string& s, size_t at) {
      uint32_t v;
      std::memcpy(&v, s.data() + at, 4);
      return __builtin_bswap32(v);
    };
    std::string data;
    const std::string header = read_at(0, kHeader);
    bool found_file = false;
    if (header.starts_with("tzdata") && !header[11]) {
      const uint32_t index_at = word(header, 12), data_at = word(header, 16);
      const std::string index = index_at < data_at && data_at - index_at < (1u << 20) ? read_at(index_at, data_at - index_at) : "";
      found_file = !index.empty() && index.size() % kEntry == 0;
      for (size_t i = 0; found_file && i < index.size(); i += kEntry) {
        if (std::string_view(index.data() + i, strnlen(index.data() + i, kName)) != id) continue;
        const uint32_t length = word(index, i + kName + 4);
        if (length < (1u << 20)) data = read_at(int64_t(word(index, i + kName)) + data_at, length);
        break;
      }
    }
    fd_close(fd);
    if (!data.empty()) return data;
    if (found_file) break;
  }
  set_errno(kENOENT);
  return {};
}

// tzloadbody: a TZif file's 64-bit data (RFC 8536), then its rule for the years after them.
// Android's have no leap seconds.
bool load_zone(const char* id, Zone& z) {
  const std::string file = zone_data(id);
  if (file.empty()) return false;
  const auto bad = [] { return set_errno(kEINVAL), false; };
  constexpr size_t kHeader = 44;
  size_t base = 0;
  z = Zone();
  for (size_t width : {4u, 8u}) {
    if (file.size() < base + kHeader || file.compare(base, 4, "TZif")) return bad();
    const auto count = [&](size_t i) {
      uint32_t v;
      std::memcpy(&v, file.data() + base + 20 + 4 * i, 4);
      return size_t(__builtin_bswap32(v));
    };
    const size_t universal = count(0), standard = count(1), leaps = count(2), times = count(3), types = count(4), chars = count(5);
    if (leaps >= 50 || times >= kMaxTransitions || types >= kMaxTypes || chars > z.names.size() - 3 || universal > types || standard > types) return bad();
    const size_t size = times * (width + 1) + types * 6 + chars + leaps * (width + 4) + standard + universal;
    if (file.size() - base - kHeader < size) return bad();
    const bool old = !file[base + 4];
    const char* p = file.data() + base + kHeader;
    base += kHeader + size;
    if (width == 4 && !old) continue;
    for (size_t i = 0; i < times; ++i, p += width) {
      uint64_t v = 0;
      for (size_t k = 0; k < width; ++k) v = v << 8 | uint8_t(p[k]);
      const int64_t at = width == 4 ? int64_t(int32_t(uint32_t(v))) : int64_t(v);
      if (!z.at.empty() && at <= z.at.back()) return bad();
      z.at.push_back(at);
    }
    for (size_t i = 0; i < times; ++i) {
      if (uint8_t(*p) >= types) return bad();
      z.type.push_back(uint8_t(*p++));
    }
    for (size_t i = 0; i < types; ++i, p += 6) {
      uint32_t offset;
      std::memcpy(&offset, p, 4);
      if (uint8_t(p[4]) > 1 || uint8_t(p[5]) >= chars) return bad();
      z.types.push_back({int32_t(__builtin_bswap32(offset)), p[4] != 0, uint8_t(p[5])});
    }
    std::memcpy(z.names.data(), p, chars);
    z.names_size = chars;
    if (old) break;
  }
  const size_t rule_end = file.size() > base + 2 && file[base] == '\n' && file.back() == '\n' ? file.size() - 1 : 0;
  Zone after;
  if (rule_end && z.types.size() + 2 <= kMaxTypes &&
      parse_posix(file.substr(base + 1, rule_end - base - 1).c_str(), after, z.at.empty() ? INT64_MIN : z.at.back())) {
    bool named = true;
    for (Zone::Type& t : after.types) {
      const std::string name = after.name(t);
      size_t at = std::string_view(z.names.data(), z.names_size).find(name + '\0');
      if (at == std::string_view::npos) {
        at = z.names_size;
        if (at + name.size() + 1 > z.names.size()) {
          named = false;
          break;
        }
        std::memcpy(z.names.data() + at, name.c_str(), name.size() + 1);
        z.names_size += name.size() + 1;
      }
      t.name = uint8_t(at);
    }
    if (named) {
      while (z.at.size() > 1 && z.type.back() == z.type[z.type.size() - 2]) z.at.pop_back(), z.type.pop_back();
      for (size_t i = 0; i < after.at.size() && z.at.size() < kMaxTransitions; ++i) {
        if (!z.at.empty() && after.at[i] <= z.at.back()) continue;
        z.at.push_back(after.at[i]);
        z.type.push_back(uint8_t(z.types.size() + after.type[i]));
      }
      z.types.insert(z.types.end(), after.types.begin(), after.types.end());
    }
  }
  if (z.types.empty()) return bad();
  // The transitions repeat when one of each end is 400 years from another of an equal type.
  const auto same = [&](size_t a, size_t b) {
    const Zone::Type &x = z.types[z.type[a]], &y = z.types[z.type[b]];
    return x.offset == y.offset && x.dst == y.dst && !std::strcmp(z.name(x), z.name(y));
  };
  for (size_t i = 1; i < z.at.size(); ++i) {
    if (z.at[0] <= INT64_MAX - kCycleSeconds && z.at[i] == z.at[0] + kCycleSeconds && same(0, i)) z.back = true;
    const size_t last = z.at.size() - 1;
    if (z.at[last] >= INT64_MIN + kCycleSeconds && z.at[last - i] == z.at[last] - kCycleSeconds && same(last, last - i)) z.ahead = true;
  }
  return true;
}

void utc_zone(Zone& z) {
  z = Zone();
  z.types = {{0, false, 0}};
  std::memcpy(z.names.data(), kUtc, sizeof kUtc);
  z.names_size = sizeof kUtc;
}
// zoneinit: an Olson name, else a POSIX string; "" is UTC. errno when it is neither.
bool make_zone(const char* name, Zone& z) {
  if (name && !*name) return utc_zone(z), true;
  if (!load_zone(name, z)) {
    const int error = error_number();
    if (*name == ':' || !parse_posix(name, z)) return set_errno(error), false;
  }
  for (size_t i = 0; i < z.names_size; ++i) {
    static const char kAllowed[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 :+-._";
    if (z.names[i] && !std::strchr(kAllowed, z.names[i])) z.names[i] = '_';
  }
  return true;
}

// __bionic_get_system_tz: "GMT+3" is Java's three hours ahead, POSIX's three hours behind.
std::string system_zone() {
  std::string name = property_value("persist.sys.timezone").value_or("GMT");
  if (name.starts_with("GMT") && (name[3] == '-' || name[3] == '+')) name[3] = name[3] == '-' ? '+' : '-';
  return name;
}

std::recursive_mutex g_zone_lock;
Zone& local_zone() {
  static auto* z = new Zone();
  return *z;
}
char g_wild[] = "   ";
char* g_tzname[2] = {g_wild, g_wild};
int64_t g_timezone = 0;
int g_daylight = 0;

void set_names(Zone& z, const Zone::Type& t) {
  g_tzname[t.dst] = z.names.data() + t.name;
  if (!t.dst) g_timezone = -int64_t(t.offset);
}
// tzset with the lock held. A zone replaced leaves its names where they were: the tm_zone given
// out before then change under it, as in bionic.
void set_zone() {
  static std::optional<std::string> current;
  const std::string name = environment_value("TZ").value_or(system_zone());
  if (current == name) return;
  Zone& z = local_zone();
  if (!make_zone(name.c_str(), z)) utc_zone(z);
  g_tzname[0] = g_tzname[1] = g_wild;
  g_timezone = 0;
  bool wanted[2] = {true, true};
  const auto offer = [&](size_t i) {
    const Zone::Type& t = z.types[i];
    if (!wanted[t.dst]) return;
    set_names(z, t);
    if (!z.unspecified(i)) wanted[t.dst] = false;
  };
  for (size_t i = z.type.size(); i--;) offer(z.type[i]);
  for (size_t i = z.types.size(); i--;) offer(i);
  g_daylight = !wanted[1];
  current = name;
}

// --- Conversions ----------------------------------------------------------------------------------

// timesub: `t` at `offset` seconds east of UTC. EOVERFLOW for a year an int cannot hold.
Tm* civil(int64_t t, int64_t offset, Tm* out) {
  int64_t days = t / kDay, seconds = t % kDay + offset;
  days += seconds / kDay, seconds %= kDay;
  if (seconds < 0) seconds += kDay, --days;
  const int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153, m = mp + (mp < 10 ? 3 : -9), y = yoe + era * 400 + (m <= 2);
  if (y - 1900 > INT_MAX || y - 1900 < INT_MIN) return set_errno(kEOVERFLOW), nullptr;
  out->tm_year = int(y - 1900);
  out->tm_mon = int(m - 1);
  out->tm_mday = int(doy - (153 * mp + 2) / 5 + 1);
  out->tm_hour = int(seconds / kHour);
  out->tm_min = int(seconds / 60 % 60);
  out->tm_sec = int(seconds % 60);
  out->tm_wday = int((days % 7 + 11) % 7);
  out->tm_yday = int(days - days_from_civil(y, 1, 1));
  out->tm_isdst = 0;
  out->tm_gmtoff = offset;
  return out;
}
Tm* utc_time(int64_t t, Tm* out) {
  if (!civil(t, 0, out)) return nullptr;
  out->tm_zone = kUtc;
  return out;
}
// localsub. `z` null: UTC. `names`: tzname and timezone follow the time converted.
Tm* zone_time(Zone* z, int64_t t, Tm* out, bool names) {
  if (!z) return utc_time(t, out);
  if ((z->back && t < z->at.front()) || (z->ahead && t > z->at.back())) {
    const bool before = t < z->at.front();
    const uint64_t distance = before ? uint64_t(z->at.front()) - uint64_t(t) : uint64_t(t) - uint64_t(z->at.back());
    const int64_t cycles = int64_t((distance - 1) / uint64_t(kCycleSeconds)) + 1;
    const int64_t same = before ? int64_t(uint64_t(t) + uint64_t(cycles) * uint64_t(kCycleSeconds))
                                : int64_t(uint64_t(t) - uint64_t(cycles) * uint64_t(kCycleSeconds));
    if (same < z->at.front() || same > z->at.back() || !zone_time(z, same, out, names)) return nullptr;
    const int64_t year = out->tm_year + (before ? -400 : 400) * cycles;
    if (year < INT_MIN || year > INT_MAX) return nullptr;
    out->tm_year = int(year);
    return out;
  }
  const size_t next = size_t(std::upper_bound(z->at.begin(), z->at.end(), t) - z->at.begin());
  const Zone::Type& type = z->types[next ? z->type[next - 1] : size_t(z->first)];
  if (!civil(t, type.offset, out)) return nullptr;
  out->tm_isdst = type.dst;
  out->tm_zone = z->name(type);
  if (names) set_names(*z, type);
  return out;
}

int compare(const Tm& a, const Tm& b) {
  for (int Tm::*field : {&Tm::tm_year, &Tm::tm_mon, &Tm::tm_mday, &Tm::tm_hour, &Tm::tm_min, &Tm::tm_sec}) {
    if (a.*field != b.*field) return a.*field < b.*field ? -1 : 1;
  }
  return 0;
}
// `units` brought within [0, base), the rest carried to `tens`.
bool carry(int64_t& tens, int64_t& units, int base) {
  const int64_t n = units >= 0 ? units / base : -1 - (-1 - units) / base;
  units -= n * base;
  tens += n;
  return tens >= INT_MIN && tens <= INT_MAX;
}

// time2sub: the time_t whose conversion gives the fields of `tm`, found by halving the range of
// time_t: where a time exists twice or not at all, the one found is bionic's.
std::optional<int64_t> find_time(Tm* tm, Zone* z, bool names, bool carry_seconds) {
  int64_t second = tm->tm_sec, minute = tm->tm_min, hour = tm->tm_hour, day = tm->tm_mday, month = tm->tm_mon, year = tm->tm_year;
  if ((carry_seconds && !carry(minute, second, 60)) || !carry(hour, minute, 60) || !carry(day, hour, 24) || !carry(year, month, 12)) return {};
  year += 1900;
  const int64_t date = days_from_civil(year, month + 1, 1) + day - 1;
  Tm wanted{};
  if (!civil(date * kDay, 0, &wanted)) return {};
  wanted.tm_hour = int(hour), wanted.tm_min = int(minute);
  wanted.tm_isdst = tm->tm_isdst, wanted.tm_gmtoff = tm->tm_gmtoff;
  int64_t saved = 0;
  wanted.tm_sec = int(second);
  if (second < 0 || second >= 60) {
    const bool old = wanted.tm_year < 70;  // not below the smallest time_t
    saved = old ? second - 59 : second;
    wanted.tm_sec = old ? 59 : 0;
  }
  int64_t low = INT64_MIN, high = INT64_MAX, t;
  Tm mine;
  for (;;) {
    t = std::clamp(low / 2 + high / 2, low, high);
    const int direction = zone_time(z, t, &mine, names) ? compare(mine, wanted) : t > 0 ? 1 : -1;
    if (direction == 0) break;
    if (t == low) {
      if (t == INT64_MAX) return {};
      ++t, ++low;
    } else if (t == high) {
      if (t == INT64_MIN) return {};
      --t, --high;
    }
    if (low > high) return {};
    (direction > 0 ? high : low) = t;
  }
  if (mine.tm_gmtoff != wanted.tm_gmtoff && wanted.tm_gmtoff >= -kDay && wanted.tm_gmtoff <= kDay) {
    // The same clock time with the offset that `tm` gives, if there is one.
    int64_t other;
    Tm its;
    if (!__builtin_add_overflow(t, mine.tm_gmtoff - wanted.tm_gmtoff, &other) && zone_time(z, other, &its, names) &&
        its.tm_isdst == mine.tm_isdst && its.tm_gmtoff == wanted.tm_gmtoff && !compare(its, wanted)) {
      t = other, mine = its;
    }
  }
  if (wanted.tm_isdst >= 0 && mine.tm_isdst != wanted.tm_isdst) {
    if (!z) return {};
    bool found = false;
    for (size_t i = z->types.size(); i-- && !found;) {
      if (z->types[i].dst != (wanted.tm_isdst != 0)) continue;
      for (size_t j = z->types.size(); j--;) {
        if (z->types[j].dst == (wanted.tm_isdst != 0) || z->unspecified(j)) continue;
        const int64_t other = t + z->types[j].offset - z->types[i].offset;
        if (!zone_time(z, other, &mine, names) || compare(mine, wanted) || mine.tm_isdst != wanted.tm_isdst) continue;
        t = other;
        found = true;
        break;
      }
    }
    if (!found) return {};
  }
  if (__builtin_add_overflow(t, saved, &t) || !zone_time(z, t, tm, names)) return {};
  return t;
}
std::optional<int64_t> find_time(Tm* tm, Zone* z, bool names) {
  const std::optional<int64_t> t = find_time(tm, z, names, false);
  return t ? t : find_time(tm, z, names, true);
}
// time1: with a tm_isdst that the zone does not have at that time, the time an hour (or what the
// two types differ by) away.
int64_t make_time(Tm* tm, Zone* z, bool names) {
  if (!tm) return fail(kEINVAL);
  tm->tm_isdst = std::min(tm->tm_isdst, 1);
  if (const auto t = find_time(tm, z, names)) return *t;
  if (tm->tm_isdst < 0 || !z) return -1;
  std::vector<size_t> seen;
  for (size_t i = z->type.size(); i--;) {
    if (!z->unspecified(z->type[i]) && std::find(seen.begin(), seen.end(), z->type[i]) == seen.end()) seen.push_back(z->type[i]);
  }
  for (const size_t same : seen) {
    if (z->types[same].dst != (tm->tm_isdst != 0)) continue;
    for (const size_t other : seen) {
      if (z->types[other].dst == (tm->tm_isdst != 0)) continue;
      const int shift = z->types[other].offset - z->types[same].offset;
      tm->tm_sec += shift;
      tm->tm_isdst = !tm->tm_isdst;
      if (const auto t = find_time(tm, z, names)) return *t;
      tm->tm_sec -= shift;
      tm->tm_isdst = !tm->tm_isdst;
    }
  }
  return -1;
}

void AA_SYSV bi_tzset() {
  std::lock_guard<std::recursive_mutex> lock(g_zone_lock);
  set_zone();
}
Tm* AA_SYSV bi_localtime_r(const int64_t* t, Tm* out) {
  std::lock_guard<std::recursive_mutex> lock(g_zone_lock);
  set_zone();
  return zone_time(&local_zone(), *t, out, true);
}
Tm* AA_SYSV bi_localtime(const int64_t* t) {
  static Tm tm;
  return bi_localtime_r(t, &tm);
}
Tm* AA_SYSV bi_gmtime_r(const int64_t* t, Tm* out) { return utc_time(*t, out); }
Tm* AA_SYSV bi_gmtime(const int64_t* t) {
  static Tm tm;
  return utc_time(*t, &tm);
}
int64_t AA_SYSV bi_mktime(Tm* tm) {
  std::lock_guard<std::recursive_mutex> lock(g_zone_lock);
  const int error = error_number();
  set_zone();
  const int64_t t = make_time(tm, &local_zone(), true);
  set_errno(t == -1 ? kEOVERFLOW : error);
  return t;
}
int64_t AA_SYSV bi_timelocal(Tm* tm) {
  if (tm) tm->tm_isdst = -1;
  return bi_mktime(tm);
}
int64_t AA_SYSV bi_timegm(Tm* tm) {
  Tm copy = *tm;
  copy.tm_wday = -1;
  copy.tm_isdst = 0;
  const int64_t t = make_time(&copy, nullptr, false);
  if (copy.tm_wday >= 0) *tm = copy;
  return t;
}

Zone* AA_SYSV bi_tzalloc(const char* name) {
  auto z = std::make_unique<Zone>();
  return make_zone(name ? name : system_zone().c_str(), *z) ? z.release() : nullptr;
}
void AA_SYSV bi_tzfree(Zone* z) { delete z; }
Tm* AA_SYSV bi_localtime_rz(Zone* z, const int64_t* t, Tm* out) { return zone_time(z, *t, out, false); }
int64_t AA_SYSV bi_mktime_z(Zone* z, Tm* tm) { return make_time(tm, z, false); }

// --- strftime -------------------------------------------------------------------------------------

class DateFormatter {
 public:
  explicit DateFormatter(const Tm& t) : t_(t) {}
  std::string out;

  void put(const char* f) {
    for (; *f; ++f) {
      if (*f != '%') {
        out += *f;
        continue;
      }
      char modifier = 0;
      ++f;
      for (;; ++f) {
        if (*f == '_' || *f == '-' || *f == '0' || *f == '^' || *f == '#') modifier = *f;
        else if (*f != 'E' && *f != 'O') break;
      }
      if (!*f) {
        out += f[-1];  // the '%' or the modifier that ends the format
        return;
      }
      convert(*f, modifier);
    }
  }

 private:
  void convert(char c, char m) {
    const int hour12 = t_.tm_hour % 12 ? t_.tm_hour % 12 : 12;
    switch (c) {
      case 'A': text(unsigned(t_.tm_wday) < 7 ? kDays[t_.tm_wday] : "?", m); break;
      case 'a': text(unsigned(t_.tm_wday) < 7 ? std::string(kDays[t_.tm_wday], 3) : "?", m); break;
      case 'B': text(unsigned(t_.tm_mon) < 12 ? kMonths[t_.tm_mon] : "?", m); break;
      case 'b': case 'h': text(unsigned(t_.tm_mon) < 12 ? std::string(kMonths[t_.tm_mon], 3) : "?", m); break;
      case 'C': year(t_.tm_year, 1900, true, false, m); break;
      case 'c': put("%a %b %e %H:%M:%S %Y"); break;
      case 'D': case 'x': put("%m/%d/%y"); break;
      case 'd': number(t_.tm_mday, 2, '0', m); break;
      case 'e': number(t_.tm_mday, 2, ' ', m); break;
      case 'F': put("%Y-%m-%d"); break;
      case 'H': number(t_.tm_hour, 2, '0', m); break;
      case 'I': number(hour12, 2, '0', m); break;
      case 'j': number(t_.tm_yday + 1, 3, '0', m); break;
      case 'k': number(t_.tm_hour, 2, ' ', m); break;
      case 'l': number(hour12, 2, ' ', m); break;
      case 'M': number(t_.tm_min, 2, '0', m); break;
      case 'm': number(t_.tm_mon + 1, 2, '0', m); break;
      case 'n': out += '\n'; break;
      case 'P': out += t_.tm_hour >= 12 ? "pm" : "am"; break;
      case 'p': text(t_.tm_hour >= 12 ? "PM" : "AM", m); break;
      case 'R': put("%H:%M"); break;
      case 'r': put("%I:%M:%S %p"); break;
      case 'S': number(t_.tm_sec, 2, '0', m); break;
      case 's': {
        Tm copy = t_;
        out += std::to_string(bi_mktime(&copy));
        break;
      }
      case 'T': case 'X': put("%H:%M:%S"); break;
      case 't': out += '\t'; break;
      case 'U': number((t_.tm_yday + 7 - t_.tm_wday) / 7, 2, '0', m); break;
      case 'u': number(t_.tm_wday ? t_.tm_wday : 7, 0, ' ', 0); break;
      case 'V': case 'G': case 'g': iso_week(c, m); break;
      case 'v': put("%e-%b-%Y"); break;
      case 'W': number((t_.tm_yday + 7 - (t_.tm_wday ? t_.tm_wday - 1 : 6)) / 7, 2, '0', m); break;
      case 'w': number(t_.tm_wday, 0, ' ', 0); break;
      case 'y': year(t_.tm_year, 1900, false, true, m); break;
      case 'Y': year(t_.tm_year, 1900, true, true, m); break;
      case 'Z': text(zone(), m); break;
      case 'z': {
        const int64_t minutes = std::abs(t_.tm_gmtoff) / 60;
        out += t_.tm_gmtoff < 0 || (!t_.tm_gmtoff && *zone() == '-') ? '-' : '+';
        number(int(minutes / 60 * 100 + minutes % 60), 4, '0', m);
        break;
      }
      case '+': put("%a %b %e %H:%M:%S %Z %Y"); break;
      default: out += c; break;  // the character itself, %% among them
    }
  }
  // '_' pads with spaces, '-' not at all, '0' with zeros.
  void number(int n, size_t width, char fill, char modifier) {
    const std::string digits = n < 0 ? std::string(1, char('0' + n)) : std::to_string(n);  // bionic's _conv has no sign
    if (modifier == '_') fill = ' ';
    if (modifier == '0') fill = '0';
    if (modifier != '-' && digits.size() < width) out.append(width - digits.size(), fill);
    out += digits;
  }
  void text(const std::string& s, char modifier) {
    for (char c : s) {
      const bool lower = c >= 'a' && c <= 'z', upper = c >= 'A' && c <= 'Z';
      out += (modifier == '^' && lower) || (modifier == '#' && (lower || upper)) ? char(c ^ 0x20) : c;
    }
  }
  // The year a + b: %C then %y is %Y, also for a negative one.
  void year(int a, int b, bool top, bool low, char modifier) {
    int trail = a % 100 + b % 100, lead = a / 100 + b / 100 + trail / 100;
    trail %= 100;
    if (trail < 0 && lead > 0) trail += 100, --lead;
    else if (lead < 0 && trail > 0) trail -= 100, ++lead;
    if (top) {
      if (!lead && trail < 0) out += "-0";
      else number(lead, 2, '0', modifier);
    }
    if (low) number(std::abs(trail), 2, '0', modifier);
  }
  void iso_week(char c, char modifier) {
    int base = 1900, yday = t_.tm_yday, week;
    const auto days = [&] { return year_days(int64_t(t_.tm_year) + base); };
    for (;;) {
      const int length = days(), start = (yday + 11 - t_.tm_wday) % 7 - 3;  // where the ISO year begins
      int next = start - length % 7;
      if (next < -3) next += 7;
      if (yday >= next + length) {
        ++base;
        week = 1;
        break;
      }
      if (yday >= start) {
        week = 1 + (yday - start) / 7;
        break;
      }
      --base;
      yday += days();
    }
    if (c == 'V') number(week, 2, '0', modifier);
    else year(t_.tm_year, base, c == 'G', true, modifier);
  }
  const char* zone() const {
    if (t_.tm_zone && *t_.tm_zone) return t_.tm_zone;
    return t_.tm_isdst < 0 ? "" : g_tzname[t_.tm_isdst > 0];
  }

  const Tm& t_;
};

// strftime's errors: ERANGE and 0 when the text and its NUL do not fit.
size_t AA_SYSV bi_strftime(char* s, size_t max, const char* fmt, const Tm* t) {
  const std::string text = format_date(fmt, *t);
  if (text.size() >= max) {
    if (max) std::memcpy(s, text.data(), max);
    set_errno(kERANGE);
    return 0;
  }
  std::memcpy(s, text.c_str(), text.size() + 1);
  return text.size();
}

// --- strptime -------------------------------------------------------------------------------------

class DateParser {
 public:
  explicit DateParser(Tm* tm) : tm_(tm) {}

  const char* parse(const char* s, const char* f) {
    s_ = s;
    if (!read(f)) return nullptr;
    complete();
    return s_;
  }

 private:
  enum : unsigned { kYear = 1, kMonth = 2, kMonthDay = 4, kWeekDay = 8, kYearDay = 16 };
  static bool blank(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
  static bool digit(char c) { return c >= '0' && c <= '9'; }
  static bool same(char a, char b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
    return lower(a) == lower(b);
  }
  bool word(std::string_view w) {
    for (size_t i = 0; i < w.size(); ++i) {
      if (!same(s_[i], w[i])) return false;
    }
    s_ += w.size();
    return true;
  }
  void blanks() {
    while (blank(*s_)) ++s_;
  }
  bool number(int& out, int low, int high) {
    if (!digit(*s_)) return false;
    int n = 0, left = high;
    do {
      n = n * 10 + (*s_++ - '0');
      left /= 10;
    } while (n * 10 <= high && left && digit(*s_));
    if (n < low || n > high) return false;
    out = n;
    return true;
  }
  // A name of a list, in full or its first three letters.
  bool name(const char* const* names, int count, int& out) {
    for (out = 0; out < count; ++out) {
      if (word(names[out]) || word(std::string_view(names[out], 3))) return true;
    }
    return false;
  }

  bool read(const char* f) {
    while (*f) {
      if (blank(*f)) {
        blanks();
        ++f;
        continue;
      }
      if (*f != '%') {
        if (*f++ != *s_++) return false;
        continue;
      }
      ++f;
      char alternative = 0;
      if (*f == 'E' || *f == 'O') alternative = *f++;
      if (alternative) {
        static const char kE[] = "cCxXyY", kO[] = "deHkIlmMSUWwuy";
        static const char kFree[] = "sgGVZz%";  // bionic does not look at it for these
        if (!*f || !std::strchr(kFree, *f)) {
          if (!*f || !std::strchr(alternative == 'E' ? kE : kO, *f) || *f == 'k' || *f == 'l') return false;
        }
      }
      if (!*f || !convert(*f++)) return false;
    }
    return true;
  }
  bool convert(char c) {
    int n;
    switch (c) {
      case '%': return *s_++ == '%';
      case 'c': return read("%a %b %e %H:%M:%S %Y");
      case 'D': case 'x': return read("%m/%d/%y");
      case 'F': return read("%Y-%m-%d");
      case 'R': return read("%H:%M");
      case 'r': return read("%I:%M:%S %p");
      case 'T': case 'X': return read("%H:%M:%S");
      case 'v': return read("%e-%b-%Y");
      case 'A': case 'a': fields_ |= kWeekDay; return name(kDays, 7, tm_->tm_wday);
      case 'B': case 'b': case 'h': fields_ |= kMonth; return name(kMonths, 12, tm_->tm_mon);
      case 'C':
        if (!number(n, 0, 99)) return false;
        century_ = n * 100;
        return true;
      case 'e':
        if (blank(*s_)) ++s_;
        [[fallthrough]];
      case 'd': fields_ |= kMonthDay; return number(tm_->tm_mday, 1, 31);
      case 'k': case 'H': return number(tm_->tm_hour, 0, 23);
      case 'l': case 'I': return number(tm_->tm_hour, 1, 12);
      case 'j':
        if (!number(n, 1, 366)) return false;
        tm_->tm_yday = n - 1;
        fields_ |= kYearDay;
        return true;
      case 'M': return number(tm_->tm_min, 0, 59);
      case 'm':
        if (!number(n, 1, 12)) return false;
        tm_->tm_mon = n - 1;
        fields_ |= kMonth;
        return true;
      case 'P': case 'p': {
        const bool morning = word("AM");
        if ((!morning && !word("PM")) || tm_->tm_hour > 12) return false;
        if (morning && tm_->tm_hour == 12) tm_->tm_hour = 0;
        if (!morning && tm_->tm_hour < 12) tm_->tm_hour += 12;
        return true;
      }
      case 'S': return number(tm_->tm_sec, 0, 60);
      case 's': return epoch();
      case 'U': case 'W': case 'V': return number(n, 0, 53);
      case 'w': fields_ |= kWeekDay; return number(tm_->tm_wday, 0, 6);
      case 'u':
        if (!number(n, 1, 7)) return false;
        tm_->tm_wday = n % 7;
        fields_ |= kWeekDay;
        return true;
      case 'g': return number(n, 0, 99);
      case 'G':
        if (!*s_) return false;
        do ++s_;
        while (digit(*s_));
        return true;
      case 'Y':
        if (!number(n, 0, 9999)) return false;
        short_year_ = -1;
        tm_->tm_year = n - 1900;
        fields_ |= kYear;
        return true;
      case 'y': return number(short_year_, 0, 99);
      case 'Z': return zone_name();
      case 'z': return zone_offset();
      case 'n': case 't': blanks(); return true;
      default: return false;
    }
  }
  bool epoch() {
    int64_t t = 0;
    const char* start = s_;
    blanks();
    if (*s_ == '+') ++s_;
    const char* digits = s_;
    for (; digit(*s_); ++s_) {
      if (__builtin_mul_overflow(t, int64_t(10), &t) || __builtin_add_overflow(t, int64_t(*s_ - '0'), &t)) return false;
    }
    if (s_ == digits) return s_ = start, false;
    const int error = error_number();
    const bool done = bi_localtime_r(&t, tm_) != nullptr;
    set_errno(error);
    fields_ = ~0u;
    return done;
  }
  bool zone_name() {
    bi_tzset();
    for (const char* utc : {kGmt, kUtc}) {
      if (std::strncmp(s_, utc, 3)) continue;
      s_ += 3;
      return set_zone_fields(0, 0, utc);
    }
    for (int i = 0; i < 2; ++i) {
      if (word(g_tzname[i])) return set_zone_fields(i, -g_timezone, g_tzname[i]);
    }
    return false;
  }
  bool set_zone_fields(int dst, int64_t offset, const char* name) {
    tm_->tm_isdst = dst, tm_->tm_gmtoff = offset, tm_->tm_zone = name;
    return true;
  }
  bool zone_offset() {  // Z, UT, GMT, +hhmm, +hh:mm, +hh, the zones of North America
    blanks();
    const char c = *s_;
    if (c == 'Z') return ++s_, set_zone_fields(0, 0, kUtc);
    if (c == 'G' || c == 'U') {
      const std::string_view rest = c == 'G' ? "GMT" : "UT";
      if (std::strncmp(s_, rest.data(), rest.size())) return false;
      s_ += rest.size();
      return set_zone_fields(0, 0, kUtc);
    }
    if (c != '+' && c != '-') {
      static const char* const kStandard[] = {"EST", "CST", "MST", "PST"};
      static const char* const kSummer[] = {"EDT", "CDT", "MDT", "PDT"};
      for (int i = 0; i < 4; ++i) {
        if (word(kStandard[i])) {
          tm_->tm_gmtoff = (-5 - i) * kHour, tm_->tm_zone = kStandard[i];  // tm_isdst stays
          return true;
        }
      }
      for (int i = 0; i < 4; ++i) {
        if (word(kSummer[i])) return set_zone_fields(1, (-4 - i) * kHour, kSummer[i]);
      }
      return false;
    }
    ++s_;
    if (!digit(s_[0]) || !digit(s_[1])) return false;
    int64_t offset = ((s_[0] - '0') * 10 + (s_[1] - '0')) * kHour;
    s_ += 2;
    if (*s_ == ':') ++s_;
    if (digit(*s_)) {
      if (!digit(s_[1])) return false;
      offset += ((s_[0] - '0') * 10 + (s_[1] - '0')) * kMinute;
      s_ += 2;
    }
    return set_zone_fields(0, c == '-' ? -offset : offset, nullptr);
  }
  // The fields that those read decide.
  void complete() {
    if (short_year_ != -1) {
      tm_->tm_year = century_ == 1900 ? short_year_ + (short_year_ <= 68 ? 100 : 0) : short_year_ + century_ - 1900;
      fields_ |= kYear;
    }
    if (!(fields_ & kYear)) return;
    const int64_t year = int64_t(tm_->tm_year) + 1900;
    const int* lengths = kMonthDays[leap(year)];
    if (!(fields_ & kYearDay) && (fields_ & kMonth) && (fields_ & kMonthDay)) {
      tm_->tm_yday = tm_->tm_mday - 1;
      for (int i = 0; i < tm_->tm_mon; ++i) tm_->tm_yday += lengths[i];
      fields_ |= kYearDay;
    }
    if (!(fields_ & kYearDay)) return;
    if (!(fields_ & kWeekDay)) tm_->tm_wday = int(((days_from_civil(year, 1, 1) + tm_->tm_yday) % 7 + 11) % 7);
    int days = tm_->tm_yday, month = 0;
    if (!(fields_ & kMonth)) {
      while (month < 12 && days >= lengths[month]) days -= lengths[month++];
      tm_->tm_mon = month;
    }
    if (!(fields_ & kMonthDay)) tm_->tm_mday = days + 1;
  }

  Tm* tm_;
  const char* s_ = nullptr;
  int century_ = 1900, short_year_ = -1;
  unsigned fields_ = 0;
};
const char* AA_SYSV bi_strptime(const char* s, const char* f, Tm* tm) { return DateParser(tm).parse(s, f); }

// --- asctime, ctime (bionic's time.cpp) -----------------------------------------------------------

char* AA_SYSV bi_asctime_r(const Tm* tm, char* out) {
  if (!tm) return set_errno(kEINVAL), std::strcpy(out, "??? ??? ?? ??:??:?? ????\n");
  char text[80];
  const int n = std::snprintf(text, sizeof text, "%.3s %.3s%3d %.2d:%.2d:%.2d %d\n",
                              unsigned(tm->tm_wday) < 7 ? kDays[tm->tm_wday] : "???",
                              unsigned(tm->tm_mon) < 12 ? kMonths[tm->tm_mon] : "???", tm->tm_mday, tm->tm_hour, tm->tm_min,
                              tm->tm_sec, int(1900u + unsigned(tm->tm_year)));
  if (n > 25) return set_errno(kEOVERFLOW), nullptr;  // more than the 26 bytes a caller must give
  return static_cast<char*>(std::memcpy(out, text, size_t(n) + 1));
}
char* AA_SYSV bi_asctime(const Tm* tm) {
  static char text[128];
  return bi_asctime_r(tm, text);
}
char* AA_SYSV bi_ctime_r(const int64_t* t, char* out) {
  Tm tm;
  return bi_localtime_r(t, &tm) ? bi_asctime_r(&tm, out) : nullptr;
}
char* AA_SYSV bi_ctime(const int64_t* t) {
  static char text[128];
  return bi_ctime_r(t, text);
}

}  // namespace

std::string format_date(const char* fmt, const Tm& t) {
  std::lock_guard<std::recursive_mutex> lock(g_zone_lock);
  set_zone();
  DateFormatter f(t);
  f.put(fmt);
  return std::move(f.out);
}

void add_calendar(Table& t) {
  t["gmtime_r"] = addr(&bi_gmtime_r);
  t["gmtime"] = addr(&bi_gmtime);
  t["localtime_r"] = addr(&bi_localtime_r);
  t["localtime"] = addr(&bi_localtime);
  t["localtime_rz"] = addr(&bi_localtime_rz);
  t["mktime"] = addr(&bi_mktime);
  t["mktime_z"] = addr(&bi_mktime_z);
  t["timelocal"] = addr(&bi_timelocal);
  t["timegm"] = t["timegm64"] = addr(&bi_timegm);
  t["tzalloc"] = addr(&bi_tzalloc);
  t["tzfree"] = addr(&bi_tzfree);
  t["tzset"] = addr(&bi_tzset);
  t["tzname"] = g_tzname;
  t["timezone"] = &g_timezone;
  t["daylight"] = &g_daylight;
  t["strftime"] = addr(&bi_strftime);
  t["strptime"] = t["strptime_l"] = addr(&bi_strptime);
  t["asctime"] = addr(&bi_asctime);
  t["asctime_r"] = addr(&bi_asctime_r);
  t["ctime"] = addr(&bi_ctime);
  t["ctime_r"] = addr(&bi_ctime_r);
}

}  // namespace aa::bionic
