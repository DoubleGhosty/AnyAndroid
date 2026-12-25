// Wide strings and wide character classes (wchar.h, wctype.h) as bionic implements them
// (android-17.0.0_r1: libc/bionic wctype.cpp and wcwidth.cpp). wchar_t is 32 bits and signed on
// Android (char32_t here, never the host's 16-bit wchar_t).
//
// Beyond ASCII bionic asks ICU for the classes and the case mappings: so do these, on the ICU that
// Windows ships (icu.dll, Windows 10 1903 and later), whose Unicode version may differ from the
// device's by the characters added in between. Without icu.dll, Windows' own tables answer
// (GetStringTypeW, LCMapStringEx): the same for the common cases, for the BMP only.
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

// --- ICU ------------------------------------------------------------------------------------------

// uchar.h of ICU: UProperty, UCharCategory, UEastAsianWidth, UHangulSyllableType.
enum : int {
  kAlphabetic = 0, kDefaultIgnorable = 5, kLowercase = 22, kUppercase = 30, kWhiteSpace = 31,
  kPosixAlnum = 44, kPosixBlank = 45, kPosixGraph = 46, kPosixPrint = 47, kPosixXdigit = 48,
  kEastAsianWidth = 0x1004, kHangulSyllableType = 0x100b,
};
enum : int {
  kNonSpacingMark = 6, kEnclosingMark = 7, kDecimalNumber = 9, kControl = 15, kFormat = 16,
  kDashPunctuation = 19, kOtherPunctuation = 23,
};
enum : int { kWidthFullwidth = 3, kWidthWide = 5 };
enum : int { kLeadingJamo = 1, kVowelJamo = 2, kTrailingJamo = 3, kLvSyllable = 4, kLvtSyllable = 5 };

struct Icu {
  int8_t(__cdecl* category)(int32_t) = nullptr;
  int8_t(__cdecl* has_property)(int32_t, int) = nullptr;
  int32_t(__cdecl* property)(int32_t, int) = nullptr;
  int32_t(__cdecl* lower)(int32_t) = nullptr;
  int32_t(__cdecl* upper)(int32_t) = nullptr;
  bool loaded = false;

  Icu() {
    HMODULE dll = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return;
    const auto find = [dll](const char* name, auto& f) {
      f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
      return f != nullptr;
    };
    loaded = find("u_charType", category) && find("u_hasBinaryProperty", has_property) &&
             find("u_getIntPropertyValue", property) && find("u_tolower", lower) && find("u_toupper", upper);
  }
};
const Icu& icu() {
  static const Icu instance;
  return instance;
}

// Without ICU: Windows' classes (C1_*) for the BMP.
WORD windows_class(uint32_t c) {
  if (c > 0xffff) return 0;
  const wchar_t w = wchar_t(c);
  WORD type = 0;
  GetStringTypeW(CT_CTYPE1, &w, 1, &type);
  return type;
}
bool windows_property(uint32_t c, int property) {
  const WORD type = windows_class(c);
  const bool character = c <= 0x10ffff && (c < 0xd800 || c > 0xdfff) && !(type & C1_CNTRL) && (c > 0xffff || type);
  const bool space = (type & C1_SPACE) != 0;
  switch (property) {
    case kAlphabetic: return c > 0xffff ? character : (type & C1_ALPHA) != 0;
    case kLowercase: return (type & C1_LOWER) != 0;
    case kUppercase: return (type & C1_UPPER) != 0;
    case kWhiteSpace: return space;
    case kPosixAlnum: return c > 0xffff ? character : (type & (C1_ALPHA | C1_DIGIT)) != 0;
    case kPosixBlank: return (type & C1_BLANK) != 0;
    case kPosixGraph: return character && !space;
    case kPosixPrint: return character;
    case kPosixXdigit: return (type & C1_XDIGIT) != 0;
    default: return false;
  }
}
bool has(uint32_t c, int property) {
  return icu().loaded ? icu().has_property(int32_t(c), property) != 0 : windows_property(c, property);
}
int category(uint32_t c) {
  if (icu().loaded) return icu().category(int32_t(c));
  const WORD type = windows_class(c);
  return type & C1_CNTRL ? kControl : type & C1_DIGIT ? kDecimalNumber : type & C1_PUNCT ? kOtherPunctuation : 0;
}
uint32_t map_case(uint32_t c, bool upper) {
  if (icu().loaded) return uint32_t(upper ? icu().upper(int32_t(c)) : icu().lower(int32_t(c)));
  if (c > 0xffff || (c >= 0xd800 && c <= 0xdfff)) return c;
  const wchar_t in = wchar_t(c);
  wchar_t out = 0;
  const DWORD flag = upper ? LCMAP_UPPERCASE : LCMAP_LOWERCASE;
  return LCMapStringEx(LOCALE_NAME_INVARIANT, flag, &in, 1, &out, 1, nullptr, nullptr, 0) == 1 ? uint32_t(out) : c;
}

// --- Classes (wctype.cpp) -------------------------------------------------------------------------

bool ascii_upper(uint32_t c) { return c - 'A' < 26; }
bool ascii_lower(uint32_t c) { return c - 'a' < 26; }
bool ascii_digit(uint32_t c) { return c - '0' < 10; }

int AA_SYSV bi_iswalpha(uint32_t c) { return c < 0x80 ? ascii_upper(c) || ascii_lower(c) : has(c, kAlphabetic); }
int AA_SYSV bi_iswdigit(uint32_t c) { return c < 0x80 ? ascii_digit(c) : category(c) == kDecimalNumber; }
int AA_SYSV bi_iswalnum(uint32_t c) {
  return c < 0x80 ? ascii_upper(c) || ascii_lower(c) || ascii_digit(c) : has(c, kPosixAlnum);
}
int AA_SYSV bi_iswxdigit(uint32_t c) { return c < 0x80 ? ascii_digit(c) || (c | 32) - 'a' < 6 : has(c, kPosixXdigit); }
int AA_SYSV bi_iswupper(uint32_t c) { return c < 0x80 ? ascii_upper(c) : has(c, kUppercase); }
int AA_SYSV bi_iswlower(uint32_t c) { return c < 0x80 ? ascii_lower(c) : has(c, kLowercase); }
int AA_SYSV bi_iswspace(uint32_t c) { return c < 0x80 ? c == ' ' || c - '\t' < 5 : has(c, kWhiteSpace); }
int AA_SYSV bi_iswblank(uint32_t c) { return c < 0x80 ? c == ' ' || c == '\t' : has(c, kPosixBlank); }
int AA_SYSV bi_iswcntrl(uint32_t c) { return c < 0x80 ? c < 0x20 || c == 0x7f : category(c) == kControl; }
int AA_SYSV bi_iswgraph(uint32_t c) { return c < 0x80 ? c > 0x20 && c < 0x7f : has(c, kPosixGraph); }
int AA_SYSV bi_iswprint(uint32_t c) { return c < 0x80 ? c >= 0x20 && c < 0x7f : has(c, kPosixPrint); }
int AA_SYSV bi_iswpunct(uint32_t c) {
  if (c < 0x80) return bi_iswgraph(c) && !bi_iswalnum(c);
  const int type = category(c);
  return type >= kDashPunctuation && type <= kOtherPunctuation;
}
uint32_t AA_SYSV bi_towlower(uint32_t c) { return c < 0x80 ? ascii_upper(c) ? c + 32 : c : map_case(c, false); }
uint32_t AA_SYSV bi_towupper(uint32_t c) { return c < 0x80 ? ascii_lower(c) ? c - 32 : c : map_case(c, true); }

// wctype_t is a long, 1 to 12 in this order; wctrans_t a pointer, 1 and 2.
using ClassFunction = int(AA_SYSV*)(uint32_t);
struct NamedClass {
  const char* name;
  ClassFunction function;
};
constexpr NamedClass kClasses[] = {
    {"alnum", &bi_iswalnum}, {"alpha", &bi_iswalpha}, {"blank", &bi_iswblank}, {"cntrl", &bi_iswcntrl},
    {"digit", &bi_iswdigit}, {"graph", &bi_iswgraph}, {"lower", &bi_iswlower}, {"print", &bi_iswprint},
    {"punct", &bi_iswpunct}, {"space", &bi_iswspace}, {"upper", &bi_iswupper}, {"xdigit", &bi_iswxdigit},
};
int64_t AA_SYSV bi_wctype(const char* name) {
  for (size_t i = 0; i < std::size(kClasses); ++i) {
    if (!std::strcmp(kClasses[i].name, name)) return int64_t(i + 1);
  }
  return 0;
}
int AA_SYSV bi_iswctype(uint32_t c, int64_t type) {
  return type < 1 || type > int64_t(std::size(kClasses)) ? 0 : kClasses[type - 1].function(c);
}
intptr_t AA_SYSV bi_wctrans(const char* name) {
  if (!std::strcmp(name, "tolower")) return 1;
  if (!std::strcmp(name, "toupper")) return 2;
  set_errno(kEINVAL);
  return 0;
}
uint32_t AA_SYSV bi_towctrans(uint32_t c, intptr_t mapping) {
  if (mapping == 1) return bi_towlower(c);
  if (mapping == 2) return bi_towupper(c);
  set_errno(kEINVAL);
  return c;
}

// --- Columns (wcwidth.cpp) ------------------------------------------------------------------------

int AA_SYSV bi_wcwidth(int32_t c) {
  if (c >= 0x20 && c < 0x7f) return 1;
  if (c == 0) return 0;
  if (c < 0x20 || c <= 0xa0) return -1;  // C0, DEL, C1 and the no-break space
  switch (category(uint32_t(c))) {
    case kControl: return -1;
    case kNonSpacingMark:
    case kEnclosingMark: return 0;
    case kFormat: return c == 0xad ? 1 : 0;  // the soft hyphen, by historical practice
    default: break;
  }
  const bool known = icu().loaded;
  switch (known ? icu().property(c, kHangulSyllableType) : 0) {
    case kVowelJamo:
    case kTrailingJamo: return 0;
    case kLeadingJamo:
    case kLvSyllable:
    case kLvtSyllable: return 2;
    default: break;
  }
  if (has(uint32_t(c), kDefaultIgnorable)) return 0;
  if ((c >= 0x3248 && c <= 0x324f) || (c >= 0x4dc0 && c <= 0x4dff)) return 2;  // speed signs, hexagrams
  const int width = known ? icu().property(c, kEastAsianWidth)
                          : windows_class(uint32_t(c)) & C1_DEFINED ? (c >= 0x1100 && c <= 0xffe6 ? kWidthWide : 0) : 0;
  return width == kWidthFullwidth || width == kWidthWide ? 2 : 1;
}
int AA_SYSV bi_wcswidth(const int32_t* s, size_t n) {
  int columns = 0;
  for (size_t i = 0; i < n && s[i]; ++i) {
    const int width = bi_wcwidth(s[i]);
    if (width == -1) return -1;
    columns += width;
  }
  return columns;
}

// --- Strings --------------------------------------------------------------------------------------

using Wide = char32_t;
Wide* writable(const Wide* s) { return const_cast<Wide*>(s); }
int order(Wide a, Wide b) { return a == b ? 0 : int32_t(a) < int32_t(b) ? -1 : 1; }  // wchar_t is signed

size_t AA_SYSV bi_wcslen(const Wide* s) {
  size_t n = 0;
  while (s[n]) ++n;
  return n;
}
size_t AA_SYSV bi_wcsnlen(const Wide* s, size_t max) {
  size_t n = 0;
  while (n < max && s[n]) ++n;
  return n;
}
Wide* AA_SYSV bi_wmemmove(Wide* d, const Wide* s, size_t n) {
  std::memmove(d, s, n * sizeof(Wide));
  return d;
}
Wide* AA_SYSV bi_wmempcpy(Wide* d, const Wide* s, size_t n) { return bi_wmemmove(d, s, n) + n; }
Wide* AA_SYSV bi_wmemset(Wide* s, Wide c, size_t n) {
  std::fill_n(s, n, c);
  return s;
}
Wide* AA_SYSV bi_wmemchr(const Wide* s, Wide c, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (s[i] == c) return writable(s + i);
  }
  return nullptr;
}
int AA_SYSV bi_wmemcmp(const Wide* a, const Wide* b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (a[i] != b[i]) return order(a[i], b[i]);
  }
  return 0;
}
int AA_SYSV bi_wcsncmp(const Wide* a, const Wide* b, size_t n) {
  for (; n; ++a, ++b, --n) {
    if (*a != *b) return order(*a, *b);
    if (!*a) break;
  }
  return 0;
}
int AA_SYSV bi_wcscmp(const Wide* a, const Wide* b) { return bi_wcsncmp(a, b, SIZE_MAX); }
int AA_SYSV bi_wcsncasecmp(const Wide* a, const Wide* b, size_t n) {
  for (; n; ++a, ++b, --n) {
    const Wide x = bi_towlower(*a), y = bi_towlower(*b);
    if (x != y) return order(x, y);
    if (!*a) break;
  }
  return 0;
}
int AA_SYSV bi_wcscasecmp(const Wide* a, const Wide* b) { return bi_wcsncasecmp(a, b, SIZE_MAX); }

Wide* AA_SYSV bi_wcpcpy(Wide* d, const Wide* s) {
  const size_t n = bi_wcslen(s);
  std::memcpy(d, s, (n + 1) * sizeof(Wide));
  return d + n;
}
Wide* AA_SYSV bi_wcscpy(Wide* d, const Wide* s) {
  bi_wcpcpy(d, s);
  return d;
}
Wide* AA_SYSV bi_wcpncpy(Wide* d, const Wide* s, size_t n) {  // padded with NULs, as wcsncpy
  const size_t length = bi_wcsnlen(s, n);
  std::memcpy(d, s, length * sizeof(Wide));
  std::fill(d + length, d + n, Wide(0));
  return d + length;
}
Wide* AA_SYSV bi_wcsncpy(Wide* d, const Wide* s, size_t n) {
  bi_wcpncpy(d, s, n);
  return d;
}
Wide* AA_SYSV bi_wcscat(Wide* d, const Wide* s) {
  bi_wcpcpy(d + bi_wcslen(d), s);
  return d;
}
Wide* AA_SYSV bi_wcsncat(Wide* d, const Wide* s, size_t n) {
  Wide* end = d + bi_wcslen(d);
  const size_t length = bi_wcsnlen(s, n);
  std::memcpy(end, s, length * sizeof(Wide));
  end[length] = 0;
  return d;
}
// OpenBSD's: the length the whole string would have.
size_t AA_SYSV bi_wcslcpy(Wide* d, const Wide* s, size_t size) {
  const size_t length = bi_wcslen(s);
  if (size) {
    const size_t copied = std::min(length, size - 1);
    std::memcpy(d, s, copied * sizeof(Wide));
    d[copied] = 0;
  }
  return length;
}
size_t AA_SYSV bi_wcslcat(Wide* d, const Wide* s, size_t size) {
  const size_t start = bi_wcsnlen(d, size);
  return start + (start == size ? bi_wcslen(s) : bi_wcslcpy(d + start, s, size - start));
}
Wide* AA_SYSV bi_wcsdup(const Wide* s) {
  const size_t bytes = (bi_wcslen(s) + 1) * sizeof(Wide);
  auto* copy = static_cast<Wide*>(allocate(bytes));
  if (copy) std::memcpy(copy, s, bytes);
  return copy;
}

Wide* AA_SYSV bi_wcschr(const Wide* s, Wide c) {
  for (;; ++s) {
    if (*s == c) return writable(s);
    if (!*s) return nullptr;
  }
}
Wide* AA_SYSV bi_wcsrchr(const Wide* s, Wide c) {
  const Wide* last = nullptr;
  for (;; ++s) {
    if (*s == c) last = s;
    if (!*s) return writable(last);
  }
}
size_t span(const Wide* s, const Wide* set, bool inside) {
  size_t n = 0;
  while (s[n] && (bi_wcschr(set, s[n]) != nullptr) == inside) ++n;
  return n;
}
size_t AA_SYSV bi_wcsspn(const Wide* s, const Wide* set) { return span(s, set, true); }
size_t AA_SYSV bi_wcscspn(const Wide* s, const Wide* set) { return span(s, set, false); }
Wide* AA_SYSV bi_wcspbrk(const Wide* s, const Wide* set) {
  s += span(s, set, false);
  return *s ? writable(s) : nullptr;
}
Wide* AA_SYSV bi_wcsstr(const Wide* s, const Wide* what) {
  const Wide *end = s + bi_wcslen(s), *what_end = what + bi_wcslen(what);
  const Wide* found = std::search(s, end, what, what_end);
  return found == end && what != what_end ? nullptr : writable(found);
}
Wide* AA_SYSV bi_wcstok(Wide* s, const Wide* separators, Wide** rest) {
  if (!s && !(s = *rest)) return nullptr;
  s += span(s, separators, true);
  if (!*s) return *rest = nullptr;
  Wide* end = s + span(s, separators, false);
  *rest = *end ? end + 1 : nullptr;
  *end = 0;
  return s;
}
int64_t AA_SYSV bi_wcstol(const Wide* s, Wide** end, int base) { return parse_integer<int64_t>(s, end, base); }
uint64_t AA_SYSV bi_wcstoul(const Wide* s, Wide** end, int base) { return parse_integer<uint64_t>(s, end, base); }

}  // namespace

bool wide_space(uint32_t c) { return bi_iswspace(c) != 0; }

void add_wide(Table& t) {
  for (const NamedClass& c : kClasses) {
    static std::string names[std::size(kClasses)];  // the table keeps views: stable storage
    std::string& name = names[&c - kClasses];
    name = std::string("isw") + c.name;
    t[name] = addr(c.function);
  }
  t["towlower"] = addr(&bi_towlower);
  t["towupper"] = addr(&bi_towupper);
  t["wctype"] = addr(&bi_wctype);
  t["iswctype"] = addr(&bi_iswctype);
  t["wctrans"] = addr(&bi_wctrans);
  t["towctrans"] = addr(&bi_towctrans);
  t["wcwidth"] = addr(&bi_wcwidth);
  t["wcswidth"] = addr(&bi_wcswidth);
  t["wcslen"] = addr(&bi_wcslen);
  t["wcsnlen"] = addr(&bi_wcsnlen);
  t["wmemcpy"] = addr(&bi_wmemmove);
  t["wmemmove"] = addr(&bi_wmemmove);
  t["wmempcpy"] = addr(&bi_wmempcpy);
  t["wmemset"] = addr(&bi_wmemset);
  t["wmemchr"] = addr(&bi_wmemchr);
  t["wmemcmp"] = addr(&bi_wmemcmp);
  t["wcscmp"] = addr(&bi_wcscmp);
  t["wcsncmp"] = addr(&bi_wcsncmp);
  t["wcscoll"] = addr(&bi_wcscmp);  // bionic's: no collation
  t["wcscasecmp"] = addr(&bi_wcscasecmp);
  t["wcsncasecmp"] = addr(&bi_wcsncasecmp);
  t["wcscpy"] = addr(&bi_wcscpy);
  t["wcpcpy"] = addr(&bi_wcpcpy);
  t["wcsncpy"] = addr(&bi_wcsncpy);
  t["wcpncpy"] = addr(&bi_wcpncpy);
  t["wcscat"] = addr(&bi_wcscat);
  t["wcsncat"] = addr(&bi_wcsncat);
  t["wcslcpy"] = addr(&bi_wcslcpy);
  t["wcsxfrm"] = addr(&bi_wcslcpy);  // bionic's too
  t["wcslcat"] = addr(&bi_wcslcat);
  t["wcsdup"] = addr(&bi_wcsdup);
  t["wcschr"] = addr(&bi_wcschr);
  t["wcsrchr"] = addr(&bi_wcsrchr);
  t["wcsspn"] = addr(&bi_wcsspn);
  t["wcscspn"] = addr(&bi_wcscspn);
  t["wcspbrk"] = addr(&bi_wcspbrk);
  t["wcsstr"] = addr(&bi_wcsstr);
  t["wcstok"] = addr(&bi_wcstok);
  t["wcstol"] = addr(&bi_wcstol);
  t["wcstoll"] = addr(&bi_wcstol);
  t["wcstoimax"] = addr(&bi_wcstol);
  t["wcstoul"] = addr(&bi_wcstoul);
  t["wcstoull"] = addr(&bi_wcstoul);
  t["wcstoumax"] = addr(&bi_wcstoul);
}

}  // namespace aa::bionic
