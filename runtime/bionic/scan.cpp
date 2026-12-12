// sscanf and vsscanf (stdio.h) as bionic's vfscanf (from the BSDs) reads a string, and swprintf on
// the shims' printf: the directives of C11 with their lengths (hh, h, l, ll, j, z, t, L, q),
// %[...] sets, %n, '*' suppression and field widths. Integers and floating-point numbers are
// read as strtoll/strtoull/strtod (base 0 for %i) on at most the field's width; a long double
// (%Lf) is IEEE binary128, as on Android x86_64 (libquadmath parses it).
#include <cerrno>
#include <cstdlib>
#include <string>

#include "bionic/internal.h"

extern "C" __float128 strtoflt128(const char* s, char** end);  // libquadmath

namespace aa::bionic {

namespace {

bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

enum class Len { kNone, kHH, kH, kL, kLL, kLongDouble, kSize };

template <typename T>
void store(void* p, T v) {
  std::memcpy(p, &v, sizeof v);
}

void store_int(void* p, Len len, uint64_t v) {
  switch (len) {
    case Len::kHH: store<uint8_t>(p, uint8_t(v)); break;
    case Len::kH: store<uint16_t>(p, uint16_t(v)); break;
    case Len::kNone: store<uint32_t>(p, uint32_t(v)); break;
    default: store<uint64_t>(p, v); break;  // l, ll, j, z, t, q: 64 bits on LP64
  }
}

int scan(const char* in, const char* fmt, SysvVaList* ap) {
  const char* s = in;
  int assigned = 0;
  bool converted_any = false;
  auto input_failure = [&] { return converted_any || assigned ? assigned : -1; };  // EOF: -1
  for (const char* f = fmt; *f; ++f) {
    if (space(*f)) {
      while (space(*s)) ++s;
      continue;
    }
    if (*f != '%') {
      if (!*s) return input_failure();
      if (*s != *f) return assigned;
      ++s;
      continue;
    }
    ++f;
    if (*f == '%') {
      while (space(*s)) ++s;
      if (*s != '%') return *s ? assigned : input_failure();
      ++s;
      continue;
    }
    bool suppress = false;
    if (*f == '*') {
      suppress = true;
      ++f;
    }
    size_t width = 0;
    while (*f >= '0' && *f <= '9') width = width * 10 + size_t(*f++ - '0');
    Len len = Len::kNone;
    if (*f == 'h') {
      len = f[1] == 'h' ? (++f, Len::kHH) : Len::kH;
      ++f;
    } else if (*f == 'l') {
      len = f[1] == 'l' ? (++f, Len::kLL) : Len::kL;
      ++f;
    } else if (*f == 'L') {
      len = Len::kLongDouble;
      ++f;
    } else if (*f == 'j' || *f == 'z' || *f == 't' || *f == 'q') {
      len = Len::kSize;
      ++f;
    }
    char conv = *f;
    if (!conv) break;
    if (conv == 'n') {
      if (!suppress) store_int(reinterpret_cast<void*>(va_next_gp(ap)), len, uint64_t(s - in));
      continue;
    }
    if (conv != 'c' && conv != '[') {
      while (space(*s)) ++s;
    }
    if (!*s) return input_failure();
    size_t max = width ? width : (conv == 'c' ? 1 : SIZE_MAX);
    switch (conv) {
      case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': case 'p': {
        int base = conv == 'd' || conv == 'u' ? 10 : conv == 'i' ? 0 : conv == 'o' ? 8 : 16;
        std::string field(s, std::min(std::strlen(s), max));
        char* end = nullptr;
        uint64_t v = conv == 'd' || conv == 'i' ? uint64_t(std::strtoll(field.c_str(), &end, base))
                                                 : std::strtoull(field.c_str(), &end, base);
        if (end == field.c_str()) return assigned;
        s += end - field.c_str();
        converted_any = true;
        if (!suppress) {
          void* p = reinterpret_cast<void*>(va_next_gp(ap));
          store_int(p, conv == 'p' ? Len::kSize : len, v);
          ++assigned;
        }
        break;
      }
      case 'f': case 'e': case 'g': case 'a': case 'E': case 'G': case 'A': case 'F': {
        std::string field(s, std::min(std::strlen(s), max));
        char* end = nullptr;
        if (len == Len::kLongDouble) {
          __float128 v = strtoflt128(field.c_str(), &end);
          if (end == field.c_str()) return assigned;
          if (!suppress) store<__float128>(reinterpret_cast<void*>(va_next_gp(ap)), v);
        } else {
          double v = std::strtod(field.c_str(), &end);
          if (end == field.c_str()) return assigned;
          if (!suppress) {
            void* p = reinterpret_cast<void*>(va_next_gp(ap));
            if (len == Len::kL || len == Len::kLL) store<double>(p, v);
            else store<float>(p, float(v));
          }
        }
        s += end - field.c_str();
        converted_any = true;
        if (!suppress) ++assigned;
        break;
      }
      case 's': {
        char* out = suppress ? nullptr : reinterpret_cast<char*>(va_next_gp(ap));
        size_t n = 0;
        while (s[n] && !space(s[n]) && n < max) {
          if (out) out[n] = s[n];
          ++n;
        }
        if (out) out[n] = 0;
        s += n;
        converted_any = true;
        if (!suppress) ++assigned;
        break;
      }
      case 'c': {
        char* out = suppress ? nullptr : reinterpret_cast<char*>(va_next_gp(ap));
        size_t n = 0;
        while (s[n] && n < max) {
          if (out) out[n] = s[n];
          ++n;
        }
        if (n < max && !width) return assigned;
        s += n;
        converted_any = true;
        if (!suppress) ++assigned;
        break;
      }
      case '[': {
        ++f;
        bool negate = false;
        if (*f == '^') {
          negate = true;
          ++f;
        }
        bool set[256] = {};
        const char* start = f;
        while (*f && (*f != ']' || f == start)) {
          if (f[1] == '-' && f[2] && f[2] != ']') {
            for (int c = uint8_t(f[0]); c <= uint8_t(f[2]); ++c) set[c] = true;
            f += 3;
          } else {
            set[uint8_t(*f++)] = true;
          }
        }
        if (!*f) return assigned;  // unterminated set
        char* out = suppress ? nullptr : reinterpret_cast<char*>(va_next_gp(ap));
        size_t n = 0;
        while (s[n] && n < max && set[uint8_t(s[n])] != negate) {
          if (out) out[n] = s[n];
          ++n;
        }
        if (n == 0) return assigned;
        if (out) out[n] = 0;
        s += n;
        converted_any = true;
        if (!suppress) ++assigned;
        break;
      }
      default: return assigned;
    }
  }
  return assigned;
}

int AA_SYSV bi_vsscanf(const char* str, const char* fmt, SysvVaList* ap) { return scan(str, fmt, ap); }
int AA_SYSV bi_sscanf(const char* str, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = scan(str, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}

// swprintf(wchar_t*, size_t, const wchar_t*, ...): the format in UTF-8 through the shims'
// printf, the result back in UTF-32; -1 (EOVERFLOW) when it does not fit with its NUL. Wide
// arguments (%ls, %lc) are not converted yet.
std::string utf8_of(const char32_t* w) {
  std::string out;
  for (; *w; ++w) {
    char32_t c = *w;
    if (c < 0x80) out.push_back(char(c));
    else if (c < 0x800) out += {char(0xc0 | (c >> 6)), char(0x80 | (c & 0x3f))};
    else if (c < 0x10000) out += {char(0xe0 | (c >> 12)), char(0x80 | ((c >> 6) & 0x3f)), char(0x80 | (c & 0x3f))};
    else out += {char(0xf0 | (c >> 18)), char(0x80 | ((c >> 12) & 0x3f)), char(0x80 | ((c >> 6) & 0x3f)), char(0x80 | (c & 0x3f))};
  }
  return out;
}
std::u32string utf32_of(const std::string& s) {
  std::u32string out;
  for (size_t i = 0; i < s.size();) {
    uint8_t b = uint8_t(s[i]);
    int n = b < 0x80 ? 1 : (b & 0xe0) == 0xc0 ? 2 : (b & 0xf0) == 0xe0 ? 3 : 4;
    char32_t c = n == 1 ? b : n == 2 ? (b & 0x1f) : n == 3 ? (b & 0x0f) : (b & 0x07);
    for (int k = 1; k < n && i + size_t(k) < s.size(); ++k) c = (c << 6) | (uint8_t(s[i + size_t(k)]) & 0x3f);
    out.push_back(c);
    i += size_t(n);
  }
  return out;
}
int AA_SYSV bi_vswprintf(char32_t* out, size_t n, const char32_t* fmt, SysvVaList* ap) {
  std::u32string text = utf32_of(format(utf8_of(fmt).c_str(), ap));
  if (n == 0 || text.size() >= n) {
    if (n) {
      size_t c = n - 1;
      std::memcpy(out, text.data(), c * 4);
      out[c] = 0;
    }
    set_errno(kEOVERFLOW);
    return -1;
  }
  std::memcpy(out, text.c_str(), (text.size() + 1) * 4);
  return int(text.size());
}
int AA_SYSV bi_swprintf(char32_t* out, size_t n, const char32_t* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vswprintf(out, n, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}

}  // namespace

void add_scan(Table& t) {
  t["sscanf"] = addr(&bi_sscanf);
  t["vsscanf"] = addr(&bi_vsscanf);
  t["swprintf"] = addr(&bi_swprintf);
  t["vswprintf"] = addr(&bi_vswprintf);
}

}  // namespace aa::bionic
