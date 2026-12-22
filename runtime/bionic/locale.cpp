// locale.h, wchar.h and wctype.h as bionic implements them (android-17.0.0_r1: libc/bionic
// locale.cpp, wchar.cpp, mbrtoc32.cpp, c32rtomb.cpp). bionic knows two locales, "C" (POSIX) and
// "C.UTF-8" (en_US.UTF-8); multibyte conversions are always UTF-8, and the *_l variants ignore
// their locale (bionic aliases them). wchar_t is 32 bits on Android (char32_t here, never the
// host's 16-bit wchar_t). Wide character classes beyond ASCII come from Windows' Unicode tables
// (GetStringTypeW, LCMapStringEx) for the BMP where bionic asks ICU: the same classes for the
// common cases, not necessarily for every code point.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <deque>
#include <ctime>
#include <string>

#include "bionic/internal.h"

extern "C" __float128 strtoflt128(const char* s, char** end);  // libquadmath

namespace aa::bionic {

namespace {

constexpr int kEILSEQ = 84;
constexpr size_t kIllegal = size_t(-1), kIncomplete = size_t(-2);
constexpr uint32_t kWEOF = 0xffffffffu;
constexpr int kLcCtype = 0, kLcIdentification = 12, kLcAllMask = 0x1fbf;  // all but LC_ALL's bit 6

// --- Locales (locale.cpp) -------------------------------------------------------------------------

std::atomic<bool> g_utf8{true};
struct Locale {
  size_t mb_cur_max;
};
Locale* const kGlobalLocale = reinterpret_cast<Locale*>(-1L);
thread_local Locale* t_locale = nullptr;

bool supported(const char* name) {
  std::string_view n(name);
  return n.empty() || n == "C" || n == "C.UTF-8" || n == "en_US.UTF-8" || n == "POSIX";
}
bool utf8_name(const char* name) { return !*name || std::strstr(name, "UTF-8"); }
size_t mb_cur_max_of(Locale* l) { return l == kGlobalLocale ? (g_utf8 ? 4 : 1) : l->mb_cur_max; }

Locale* new_locale(size_t mb) {
  auto* l = static_cast<Locale*>(allocate(sizeof(Locale)));
  if (l) l->mb_cur_max = mb;
  return l;
}

Locale* AA_SYSV bi_uselocale(Locale* l) {
  Locale* old = t_locale ? t_locale : kGlobalLocale;
  if (l) t_locale = l;
  return old;
}
size_t AA_SYSV bi_ctype_get_mb_cur_max() { return mb_cur_max_of(bi_uselocale(nullptr)); }
Locale* AA_SYSV bi_duplocale(Locale* l) { return new_locale(mb_cur_max_of(l)); }
void AA_SYSV bi_freelocale(Locale* l) { std::free(l); }
Locale* AA_SYSV bi_newlocale(int mask, const char* name, Locale*) {
  if ((mask & ~kLcAllMask) != 0 || !name) {
    set_errno(kEINVAL);
    return nullptr;
  }
  if (!supported(name)) {
    set_errno(kENOENT);
    return nullptr;
  }
  return new_locale(utf8_name(name) ? 4 : 1);
}
char* AA_SYSV bi_setlocale(int category, const char* name) {
  if (category < kLcCtype || category > kLcIdentification) {
    set_errno(kEINVAL);
    return nullptr;
  }
  if (name) {
    if (!supported(name)) {
      set_errno(kENOENT);
      return nullptr;
    }
    g_utf8 = utf8_name(name);
  }
  return const_cast<char*>(g_utf8 ? "C.UTF-8" : "C");
}

// bionic's struct lconv: ten char* then fourteen char.
struct Lconv {
  char* text[10];
  char values[14];
};
Lconv* AA_SYSV bi_localeconv() {
  static Lconv l = [] {
    Lconv v;
    v.text[0] = const_cast<char*>(".");
    for (int i = 1; i < 10; ++i) v.text[i] = const_cast<char*>("");
    for (char& c : v.values) c = 127;  // CHAR_MAX: not available
    return v;
  }();
  return &l;
}

// --- Multibyte and wide characters (mbrtoc32.cpp, c32rtomb.cpp, wchar.cpp) ----------------------

// mbstate_t on LP64: four bytes of the sequence so far, four reserved.
struct MbState {
  uint8_t seq[4];
  uint8_t reserved[4];
};
bool initial(const MbState* s) { return !s->seq[0] && !s->seq[1] && !s->seq[2] && !s->seq[3]; }
size_t so_far(const MbState* s) { return s->seq[2] ? 3 : s->seq[1] ? 2 : s->seq[0] ? 1 : 0; }
void reset(MbState* s) { std::memset(s->seq, 0, 4); }
size_t illegal(int e, MbState* s) {
  set_errno(e);
  reset(s);
  return kIllegal;
}

size_t AA_SYSV bi_mbrtowc(char32_t* pc, const char* s, size_t n, MbState* ps) {
  static MbState priv;
  MbState* state = ps ? ps : &priv;
  if (state->seq[3]) return illegal(kEINVAL, state);
  if (!s) {
    s = "";
    n = 1;
    pc = nullptr;
  }
  if (n == 0) return kIncomplete;
  uint8_t ch;
  if (initial(state) && ((ch = uint8_t(*s)) & ~0x7f) == 0) {
    if (pc) *pc = ch;
    return ch ? 1 : 0;
  }
  size_t length;
  int mask;
  char32_t lower;
  size_t done = so_far(state);
  ch = done ? state->seq[0] : uint8_t(*s);
  if ((ch & 0xe0) == 0xc0) mask = 0x1f, length = 2, lower = 0x80;
  else if ((ch & 0xf0) == 0xe0) mask = 0x0f, length = 3, lower = 0x800;
  else if ((ch & 0xf8) == 0xf0) mask = 0x07, length = 4, lower = 0x10000;
  else return illegal(kEILSEQ, state);
  size_t wanted = length - done, i;
  for (i = 0; i < std::min(wanted, n); ++i) {
    if (!initial(state) && (*s & 0xc0) != 0x80) return illegal(kEILSEQ, state);
    state->seq[done + i] = uint8_t(*s++);
  }
  if (i < wanted) return kIncomplete;
  char32_t c = state->seq[0] & mask;
  for (i = 1; i < length; ++i) c = (c << 6) | (state->seq[i] & 0x3f);
  if (c < lower || (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff) return illegal(kEILSEQ, state);
  if (pc) *pc = c;
  reset(state);
  return c == 0 ? 0 : wanted;
}
size_t AA_SYSV bi_mbrlen(const char* s, size_t n, MbState* ps) {
  static MbState priv;
  return bi_mbrtowc(nullptr, s, n, ps ? ps : &priv);
}
int AA_SYSV bi_mbsinit(const MbState* ps) { return !ps || initial(ps); }
int AA_SYSV bi_mbtowc(char32_t* pc, const char* s, size_t n) {
  static MbState state;
  if (!s) {
    reset(&state);
    return 0;
  }
  size_t r = bi_mbrtowc(pc, s, n, &state);
  if (r == kIncomplete) {
    set_errno(kEILSEQ);
    reset(&state);
    return -1;
  }
  return r == kIllegal ? -1 : int(r);
}
uint32_t AA_SYSV bi_btowc(int c) {
  if (c == -1 || (unsigned(c) & ~0x7fu)) return kWEOF;
  return uint32_t(c);
}
int AA_SYSV bi_wctob(uint32_t c) { return c < 0x80 ? int(c) : -1; }

size_t AA_SYSV bi_wcrtomb(char* s, char32_t c, MbState* ps) {
  static MbState priv;
  MbState* state = ps ? ps : &priv;
  if (!s) {
    reset(state);
    return 1;
  }
  if (c == 0) {
    *s = 0;
    reset(state);
    return 1;
  }
  if (!initial(state)) return illegal(kEILSEQ, state);
  if ((c & ~0x7fu) == 0) {
    *s = char(c);
    return 1;
  }
  uint8_t lead;
  size_t length;
  if ((c & ~0x7ffu) == 0) lead = 0xc0, length = 2;
  else if ((c & ~0xffffu) == 0) lead = 0xe0, length = 3;
  else if ((c & ~0x1fffffu) == 0) lead = 0xf0, length = 4;
  else {
    set_errno(kEILSEQ);
    return kIllegal;
  }
  for (size_t i = length - 1; i > 0; --i) {
    s[i] = char((c & 0x3f) | 0x80);
    c >>= 6;
  }
  *s = char((c & 0xff) | lead);
  return length;
}

size_t AA_SYSV bi_mbsnrtowcs(char32_t* dst, const char** src, size_t nmc, size_t len, MbState* ps) {
  static MbState priv;
  MbState* state = ps ? ps : &priv;
  size_t i, o, r;
  if (nmc > 0 && so_far(state) > 0 && uint8_t((*src)[0]) < 0x80) return illegal(kEILSEQ, state);
  if (!dst) {
    for (i = o = 0; i < nmc; i += r, ++o) {
      if (uint8_t((*src)[i]) < 0x80) {
        if (!(*src)[i]) {
          reset(state);
          return o;
        }
        r = 1;
      } else {
        r = bi_mbrtowc(nullptr, *src + i, nmc - i, state);
        if (r == kIllegal || r == kIncomplete) return illegal(kEILSEQ, state);
        if (r == 0) {
          reset(state);
          return o;
        }
      }
    }
    reset(state);
    return o;
  }
  for (i = o = 0; i < nmc && o < len; i += r, ++o) {
    if (uint8_t((*src)[i]) < 0x80) {
      dst[o] = char32_t(uint8_t((*src)[i]));
      r = 1;
      if (!(*src)[i]) {
        *src = nullptr;
        reset(state);
        return o;
      }
    } else {
      r = bi_mbrtowc(dst + o, *src + i, nmc - i, state);
      if (r == kIllegal) {
        *src += i;
        return illegal(kEILSEQ, state);
      }
      if (r == kIncomplete) {
        *src += nmc;
        return illegal(kEILSEQ, state);
      }
      if (r == 0) {
        *src = nullptr;
        reset(state);
        return o;
      }
    }
  }
  *src += i;
  reset(state);
  return o;
}
size_t AA_SYSV bi_mbsrtowcs(char32_t* dst, const char** src, size_t len, MbState* ps) {
  return bi_mbsnrtowcs(dst, src, SIZE_MAX, len, ps);
}

size_t AA_SYSV bi_wcsnrtombs(char* dst, const char32_t** src, size_t nwc, size_t len, MbState* ps) {
  static MbState priv;
  MbState* state = ps ? ps : &priv;
  if (!initial(state)) return illegal(kEILSEQ, state);
  char buf[4];
  size_t i, o, r;
  if (!dst) {
    for (i = o = 0; i < nwc; ++i, o += r) {
      char32_t wc = (*src)[i];
      if (wc < 0x80) {
        if (!wc) return o;
        r = 1;
      } else {
        r = bi_wcrtomb(buf, wc, state);
        if (r == kIllegal) return r;
      }
    }
    return o;
  }
  for (i = o = 0; i < nwc && o < len; ++i, o += r) {
    char32_t wc = (*src)[i];
    if (wc < 0x80) {
      dst[o] = char(wc);
      if (!wc) {
        *src = nullptr;
        return o;
      }
      r = 1;
    } else if (len - o >= sizeof(buf)) {
      r = bi_wcrtomb(dst + o, wc, state);
      if (r == kIllegal) {
        *src += i;
        return r;
      }
    } else {
      r = bi_wcrtomb(buf, wc, state);
      if (r == kIllegal) {
        *src += i;
        return r;
      }
      if (r > len - o) break;
      std::memcpy(dst + o, buf, r);
    }
  }
  *src += i;
  return o;
}
size_t AA_SYSV bi_wcsrtombs(char* dst, const char32_t** src, size_t len, MbState* ps) {
  return bi_wcsnrtombs(dst, src, SIZE_MAX, len, ps);
}

// --- Wide strings ---------------------------------------------------------------------------------

size_t AA_SYSV bi_wcslen(const char32_t* s) {
  size_t n = 0;
  while (s[n]) ++n;
  return n;
}
int AA_SYSV bi_wcscmp(const char32_t* a, const char32_t* b) {
  for (; *a && *a == *b; ++a, ++b) {}
  return int32_t(*a) < int32_t(*b) ? -1 : int32_t(*a) > int32_t(*b) ? 1 : 0;  // wchar_t is signed
}
size_t AA_SYSV bi_wcsxfrm(char32_t* dst, const char32_t* src, size_t n) {  // wcslcpy
  size_t len = bi_wcslen(src);
  if (n) {
    size_t c = std::min(len, n - 1);
    std::memcpy(dst, src, c * 4);
    dst[c] = 0;
  }
  return len;
}
char32_t* AA_SYSV bi_wmemchr(const char32_t* s, char32_t c, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (s[i] == c) return const_cast<char32_t*>(s + i);
  }
  return nullptr;
}
int AA_SYSV bi_wmemcmp(const char32_t* a, const char32_t* b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (a[i] != b[i]) return int32_t(a[i]) < int32_t(b[i]) ? -1 : 1;
  }
  return 0;
}
char32_t* AA_SYSV bi_wmemmove(char32_t* d, const char32_t* s, size_t n) {
  std::memmove(d, s, n * 4);
  return d;
}
char32_t* AA_SYSV bi_wmemset(char32_t* s, char32_t c, size_t n) {
  for (size_t i = 0; i < n; ++i) s[i] = c;
  return s;
}

// wcsto*: the ASCII prefix converted as the narrow function does, the end mapped back (a
// number is ASCII only).
template <typename T, typename F>
T wide_number(const char32_t* s, char32_t** end, F convert) {
  std::string narrow;
  for (const char32_t* p = s; *p; ++p) narrow.push_back(*p < 0x80 ? char(*p) : '\x7f');
  char* e = nullptr;
  errno = 0;
  T v = convert(narrow.c_str(), &e);
  if (errno == ERANGE) set_errno(kERANGE);
  else if (errno == EINVAL) set_errno(kEINVAL);
  if (end) *end = const_cast<char32_t*>(s) + (e - narrow.c_str());
  return v;
}
int64_t AA_SYSV bi_wcstol(const char32_t* s, char32_t** e, int base) {
  return wide_number<int64_t>(s, e, [base](const char* n, char** x) { return std::strtoll(n, x, base); });
}
uint64_t AA_SYSV bi_wcstoul(const char32_t* s, char32_t** e, int base) {
  return wide_number<uint64_t>(s, e, [base](const char* n, char** x) { return std::strtoull(n, x, base); });
}
double AA_SYSV bi_wcstod(const char32_t* s, char32_t** e) {
  return wide_number<double>(s, e, [](const char* n, char** x) { return std::strtod(n, x); });
}
float AA_SYSV bi_wcstof(const char32_t* s, char32_t** e) {
  return wide_number<float>(s, e, [](const char* n, char** x) { return std::strtof(n, x); });
}
__float128 AA_SYSV bi_wcstold(const char32_t* s, char32_t** e) {
  return wide_number<__float128>(s, e, [](const char* n, char** x) { return strtoflt128(n, x); });
}
// strtold: Android x86_64's long double is IEEE binary128 (libquadmath parses it exactly).
__float128 AA_SYSV bi_strtold(const char* s, char** end) {
  errno = 0;
  __float128 v = strtoflt128(s, end);
  if (errno == ERANGE) set_errno(kERANGE);
  return v;
}

// --- Wide character classes (wctype.h) ------------------------------------------------------------

WORD ctype1(uint32_t c) {
  if (c > 0xffff) return 0;
  wchar_t w = wchar_t(c);
  WORD t = 0;
  GetStringTypeW(CT_CTYPE1, &w, 1, &t);
  return t;
}
int AA_SYSV bi_iswalpha(uint32_t c) {
  if (c < 0x80) return (c | 32) - 'a' < 26;
  return c > 0xffff ? 1 : (ctype1(c) & C1_ALPHA) != 0;
}
int AA_SYSV bi_iswdigit(uint32_t c) { return c - '0' < 10; }
int AA_SYSV bi_iswxdigit(uint32_t c) { return c - '0' < 10 || (c | 32) - 'a' < 6; }
int AA_SYSV bi_iswupper(uint32_t c) { return c < 0x80 ? c - 'A' < 26 : (ctype1(c) & C1_UPPER) != 0; }
int AA_SYSV bi_iswlower(uint32_t c) { return c < 0x80 ? c - 'a' < 26 : (ctype1(c) & C1_LOWER) != 0; }
int AA_SYSV bi_iswspace(uint32_t c) {
  if (c < 0x80) return c == ' ' || (c >= '\t' && c <= '\r');
  return c != 0xa0 && c != 0x2007 && c != 0x202f && (ctype1(c) & C1_SPACE) != 0;  // no-break spaces are not
}
int AA_SYSV bi_iswblank(uint32_t c) {
  if (c < 0x80) return c == ' ' || c == '\t';
  return (ctype1(c) & C1_BLANK) != 0;
}
int AA_SYSV bi_iswcntrl(uint32_t c) { return c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0x2028 || c == 0x2029; }
int AA_SYSV bi_iswpunct(uint32_t c) {
  if (c < 0x80) return c > 0x20 && c < 0x7f && !bi_iswalpha(c) && !bi_iswdigit(c);
  return (ctype1(c) & C1_PUNCT) != 0;
}
int AA_SYSV bi_iswprint(uint32_t c) {
  if (c < 0x80) return c >= 0x20 && c < 0x7f;
  if (c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return 0;
  return !bi_iswcntrl(c) && (c > 0xffff || ctype1(c) != 0);
}
int AA_SYSV bi_iswalnum(uint32_t c) { return bi_iswalpha(c) || bi_iswdigit(c); }
int AA_SYSV bi_iswgraph(uint32_t c) { return bi_iswprint(c) && !bi_iswspace(c); }
uint32_t map_case(uint32_t c, DWORD flag) {
  if (c > 0xffff || (c >= 0xd800 && c <= 0xdfff)) return c;
  wchar_t in = wchar_t(c), out = 0;
  if (LCMapStringEx(LOCALE_NAME_INVARIANT, flag, &in, 1, &out, 1, nullptr, nullptr, 0) != 1) return c;
  return out;
}
uint32_t AA_SYSV bi_towlower(uint32_t c) {
  if (c < 0x80) return c - 'A' < 26 ? c + 32 : c;
  return map_case(c, LCMAP_LOWERCASE);
}
uint32_t AA_SYSV bi_towupper(uint32_t c) {
  if (c < 0x80) return c - 'a' < 26 ? c - 32 : c;
  return map_case(c, LCMAP_UPPERCASE);
}

// --- strxfrm, strftime ------------------------------------------------------------------------------

size_t AA_SYSV bi_strxfrm(char* dst, const char* src, size_t n) {  // bionic: strlcpy
  size_t len = std::strlen(src);
  if (n) {
    size_t c = std::min(len, n - 1);
    std::memcpy(dst, src, c);
    dst[c] = 0;
  }
  return len;
}

// bionic's struct tm on LP64: nine ints, tm_gmtoff, tm_zone.
struct Tm {
  int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
  int64_t tm_gmtoff;
  const char* tm_zone;
};
const char* const kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* const kMonths[] = {"January", "February", "March",     "April",   "May",      "June",
                               "July",    "August",   "September", "October", "November", "December"};

// ISO 8601 week-based year and week of `t`.
void iso_week(const Tm* t, int& year, int& week) {
  year = t->tm_year + 1900;
  int wday = (t->tm_wday + 6) % 7;  // Monday 0
  int yday = t->tm_yday;
  week = (yday - wday + 10) / 7;
  auto leap = [](int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; };
  if (week < 1) {
    --year;
    int prev_days = leap(year) ? 366 : 365;
    week = (yday + prev_days - wday + 10) / 7;
  } else if (week == 53) {
    int days = leap(year) ? 366 : 365;
    if (yday - wday + 3 >= days) {  // Thursday of this week is in the next year
      ++year;
      week = 1;
    }
  }
}

void put_strftime(std::string& out, const char* fmt, const Tm* t) {
  auto num = [&](int v, int width, char pad = '0') {
    std::string s = std::to_string(v);
    if (int(s.size()) < width) s.insert(0, size_t(width - int(s.size())), pad);
    out += s;
  };
  auto valid = [](int v, int n) { return v >= 0 && v < n; };
  for (const char* p = fmt; *p; ++p) {
    if (*p != '%') {
      out.push_back(*p);
      continue;
    }
    ++p;
    while (*p == 'E' || *p == 'O' || *p == '_' || *p == '-' || *p == '0' || *p == '^' || *p == '#') ++p;
    switch (*p) {
      case 'a': out += valid(t->tm_wday, 7) ? std::string(kDays[t->tm_wday], 3) : "?"; break;
      case 'A': out += valid(t->tm_wday, 7) ? kDays[t->tm_wday] : "?"; break;
      case 'b': case 'h': out += valid(t->tm_mon, 12) ? std::string(kMonths[t->tm_mon], 3) : "?"; break;
      case 'B': out += valid(t->tm_mon, 12) ? kMonths[t->tm_mon] : "?"; break;
      case 'c': put_strftime(out, "%a %b %e %H:%M:%S %Y", t); break;
      case 'C': num((t->tm_year + 1900) / 100, 2); break;
      case 'd': num(t->tm_mday, 2); break;
      case 'D': put_strftime(out, "%m/%d/%y", t); break;
      case 'e': num(t->tm_mday, 2, ' '); break;
      case 'F': put_strftime(out, "%Y-%m-%d", t); break;
      case 'g': case 'G': case 'V': {
        int y, w;
        iso_week(t, y, w);
        if (*p == 'V') num(w, 2);
        else if (*p == 'g') num(((y % 100) + 100) % 100, 2);
        else num(y, 4);
        break;
      }
      case 'H': num(t->tm_hour, 2); break;
      case 'I': num(t->tm_hour % 12 ? t->tm_hour % 12 : 12, 2); break;
      case 'j': num(t->tm_yday + 1, 3); break;
      case 'k': num(t->tm_hour, 2, ' '); break;
      case 'l': num(t->tm_hour % 12 ? t->tm_hour % 12 : 12, 2, ' '); break;
      case 'm': num(t->tm_mon + 1, 2); break;
      case 'M': num(t->tm_min, 2); break;
      case 'n': out.push_back('\n'); break;
      case 'p': out += t->tm_hour < 12 ? "AM" : "PM"; break;
      case 'P': out += t->tm_hour < 12 ? "am" : "pm"; break;
      case 'r': put_strftime(out, "%I:%M:%S %p", t); break;
      case 'R': put_strftime(out, "%H:%M", t); break;
      case 's': {
        int64_t y = t->tm_year + 1900LL, m = t->tm_mon + 1, d = t->tm_mday;
        y -= m <= 2;
        int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
        int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        int64_t days = era * 146097 + doe - 719468;
        out += std::to_string(days * 86400 + t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec - t->tm_gmtoff);
        break;
      }
      case 'S': num(t->tm_sec, 2); break;
      case 't': out.push_back('\t'); break;
      case 'T': put_strftime(out, "%H:%M:%S", t); break;
      case 'u': num(t->tm_wday ? t->tm_wday : 7, 1); break;
      case 'U': num((t->tm_yday + 7 - t->tm_wday) / 7, 2); break;
      case 'w': num(t->tm_wday, 1); break;
      case 'W': num((t->tm_yday + 7 - (t->tm_wday + 6) % 7) / 7, 2); break;
      case 'x': put_strftime(out, "%m/%d/%y", t); break;
      case 'X': put_strftime(out, "%H:%M:%S", t); break;
      case 'y': num(((t->tm_year + 1900) % 100 + 100) % 100, 2); break;
      case 'Y': num(t->tm_year + 1900, 1); break;
      case 'z': {
        int64_t off = t->tm_gmtoff;
        out.push_back(off < 0 ? '-' : '+');
        off = off < 0 ? -off : off;
        num(int(off / 3600), 2);
        num(int(off / 60 % 60), 2);
        break;
      }
      case 'Z': out += t->tm_zone ? t->tm_zone : "GMT"; break;
      case '%': out.push_back('%'); break;
      case 0: --p; break;
      default: out.push_back('%'); out.push_back(*p); break;
    }
  }
}
// strftime in the C locale: 0 when the result and its NUL do not fit (ISO C).
size_t AA_SYSV bi_strftime(char* s, size_t max, const char* fmt, const Tm* t) {
  std::string out;
  put_strftime(out, fmt, t);
  if (out.size() >= max) return 0;
  std::memcpy(s, out.c_str(), out.size() + 1);
  return out.size();
}

// _ctype_ (bionic's ctype_.c, from OpenBSD): `const char* _ctype_`, a pointer to 1 + 256 class
// bytes (the first for EOF) of the C locale; the upper half is empty. Inline code of old NDK
// headers indexes it as _ctype_[c + 1].
constexpr char kU = 0x01, kL = 0x02, kN = 0x04, kS = 0x08, kP = 0x10, kC = 0x20, kX = 0x40, kB = char(0x80);
constexpr char kCtypeTable[1 + 256] = {
    0,
    kC, kC, kC, kC, kC, kC, kC, kC,
    kC, kC | kS, kC | kS, kC | kS, kC | kS, kC | kS, kC, kC,
    kC, kC, kC, kC, kC, kC, kC, kC,
    kC, kC, kC, kC, kC, kC, kC, kC,
    char(kS | kB), kP, kP, kP, kP, kP, kP, kP,
    kP, kP, kP, kP, kP, kP, kP, kP,
    kN, kN, kN, kN, kN, kN, kN, kN,
    kN, kN, kP, kP, kP, kP, kP, kP,
    kP, kU | kX, kU | kX, kU | kX, kU | kX, kU | kX, kU | kX, kU,
    kU, kU, kU, kU, kU, kU, kU, kU,
    kU, kU, kU, kU, kU, kU, kU, kU,
    kU, kU, kU, kP, kP, kP, kP, kP,
    kP, kL | kX, kL | kX, kL | kX, kL | kX, kL | kX, kL | kX, kL,
    kL, kL, kL, kL, kL, kL, kL, kL,
    kL, kL, kL, kL, kL, kL, kL, kL,
    kL, kL, kL, kP, kP, kP, kP, kC,
};
const char* g_ctype = kCtypeTable;

// nl_langinfo (bionic's langinfo.cpp): CODESET (1) is "UTF-8" in bionic's C.UTF-8 locale; the
// other items' texts (days, months, formats) are not kept here: "" (bionic gives the C ones).
const char* AA_SYSV bi_nl_langinfo(int item) { return item == 1 ? "UTF-8" : ""; }

// iconv (API 28): bionic converts between UTF-8, UTF-16 and UTF-32 variants, ASCII and
// ISO-8859-1. Not here: iconv_open fails with EINVAL ("conversion not supported"), as for a pair
// it does not know.
void* AA_SYSV bi_iconv_open(const char*, const char*) {
  set_errno(kEINVAL);
  return reinterpret_cast<void*>(intptr_t(-1));
}
size_t AA_SYSV bi_iconv(void*, char**, size_t*, char**, size_t*) {
  set_errno(kEBADF);
  return size_t(-1);
}
int AA_SYSV bi_iconv_close(void*) { return fail(kEBADF); }

}  // namespace

void add_locale(Table& t) {
  t["nl_langinfo"] = addr(&bi_nl_langinfo);
  t["iconv_open"] = addr(&bi_iconv_open);
  t["iconv"] = addr(&bi_iconv);
  t["iconv_close"] = addr(&bi_iconv_close);
  t["_ctype_"] = &g_ctype;
  t["setlocale"] = addr(&bi_setlocale);
  t["newlocale"] = addr(&bi_newlocale);
  t["duplocale"] = addr(&bi_duplocale);
  t["freelocale"] = addr(&bi_freelocale);
  t["uselocale"] = addr(&bi_uselocale);
  t["localeconv"] = addr(&bi_localeconv);
  t["__ctype_get_mb_cur_max"] = addr(&bi_ctype_get_mb_cur_max);
  t["mbrtowc"] = addr(&bi_mbrtowc);
  t["mbrtoc32"] = addr(&bi_mbrtowc);
  t["mbrlen"] = addr(&bi_mbrlen);
  t["mbsinit"] = addr(&bi_mbsinit);
  t["mbtowc"] = addr(&bi_mbtowc);
  t["btowc"] = addr(&bi_btowc);
  t["wctob"] = addr(&bi_wctob);
  t["wcrtomb"] = addr(&bi_wcrtomb);
  t["c32rtomb"] = addr(&bi_wcrtomb);
  t["mbsnrtowcs"] = addr(&bi_mbsnrtowcs);
  t["mbsrtowcs"] = addr(&bi_mbsrtowcs);
  t["wcsnrtombs"] = addr(&bi_wcsnrtombs);
  t["wcsrtombs"] = addr(&bi_wcsrtombs);
  t["wcslen"] = addr(&bi_wcslen);
  t["wcscmp"] = addr(&bi_wcscmp);
  t["wcscoll"] = addr(&bi_wcscmp);
  t["wcsxfrm"] = addr(&bi_wcsxfrm);
  t["wmemchr"] = addr(&bi_wmemchr);
  t["wmemcmp"] = addr(&bi_wmemcmp);
  t["wmemcpy"] = addr(&bi_wmemmove);
  t["wmemmove"] = addr(&bi_wmemmove);
  t["wmemset"] = addr(&bi_wmemset);
  t["wcstol"] = addr(&bi_wcstol);
  t["wcstoll"] = addr(&bi_wcstol);
  t["wcstoul"] = addr(&bi_wcstoul);
  t["wcstoull"] = addr(&bi_wcstoul);
  t["wcstod"] = addr(&bi_wcstod);
  t["wcstof"] = addr(&bi_wcstof);
  t["wcstold"] = addr(&bi_wcstold);
  t["strtold"] = addr(&bi_strtold);
  t["iswalpha"] = addr(&bi_iswalpha);
  t["iswalnum"] = addr(&bi_iswalnum);
  t["iswdigit"] = addr(&bi_iswdigit);
  t["iswxdigit"] = addr(&bi_iswxdigit);
  t["iswupper"] = addr(&bi_iswupper);
  t["iswlower"] = addr(&bi_iswlower);
  t["iswspace"] = addr(&bi_iswspace);
  t["iswblank"] = addr(&bi_iswblank);
  t["iswcntrl"] = addr(&bi_iswcntrl);
  t["iswpunct"] = addr(&bi_iswpunct);
  t["iswprint"] = addr(&bi_iswprint);
  t["iswgraph"] = addr(&bi_iswgraph);
  t["towlower"] = addr(&bi_towlower);
  t["towupper"] = addr(&bi_towupper);
  t["strxfrm"] = addr(&bi_strxfrm);
  t["strftime"] = addr(&bi_strftime);
  // The *_l variants: bionic's __strong_alias of the function without locale (the extra
  // argument, in a register, is ignored).
  for (const char* name : {"isalnum", "isalpha", "isblank", "iscntrl", "isdigit", "isgraph", "islower", "isprint",
                           "ispunct", "isspace", "isupper", "isxdigit", "tolower", "toupper", "iswalnum", "iswalpha",
                           "iswblank", "iswcntrl", "iswdigit", "iswgraph", "iswlower", "iswprint", "iswpunct",
                           "iswspace", "iswupper", "iswxdigit", "towlower", "towupper", "strcoll", "strxfrm",
                           "wcscoll", "wcsxfrm", "strftime", "strtod", "strtof", "strtold", "strtol", "strtoll",
                           "strtoul", "strtoull", "wcstod", "wcstof", "wcstold", "wcstol", "wcstoll", "wcstoul",
                           "wcstoull", "mbsrtowcs", "wcsrtombs"}) {
    auto it = t.find(name);
    if (it == t.end()) continue;
    static std::deque<std::string> names;  // the table keeps views: stable storage
    names.push_back(std::string(name) + "_l");
    t[names.back()] = it->second;
  }
}

}  // namespace aa::bionic
