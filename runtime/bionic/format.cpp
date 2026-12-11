// printf formatting for the shims, after bionic's libc/stdio/vfprintf.cpp (android-17.0.0_r1):
// the format is walked here and each argument taken from the .so's System V va_list by its
// conversion and length (LP64: %ld is 64 bits, long double is binary128). Numbers are then
// written one conversion at a time by the host's snprintf with an equivalent specification.
// bionic's own behaviours: %p as 0x... (0x0 for null), "(null)" for a null %s, %m as
// strerror(errno), %n refused by FORTIFY, %ls and %lc on 32-bit wchar_t (written as UTF-8).
// Not supported: positional arguments (%1$d), written as they are.

#include <cstdio>
#include <cstring>
#include <string>

#include "bionic/internal.h"

namespace aa::bionic {

double binary128_to_double(uint64_t lo, uint64_t hi) {
  // binary128: sign, 15-bit exponent (bias 16383), 112-bit fraction (48 bits in hi, 64 in lo).
  bool negative = hi >> 63;
  int exponent = int((hi >> 48) & 0x7fff);
  uint64_t frac_hi = hi & 0xffffffffffffULL;
  uint64_t bits;
  if (exponent == 0x7fff) {  // infinity, NaN
    bits = 0x7ffULL << 52 | ((frac_hi | lo) ? (frac_hi >> 4 | 1ULL << 51) : 0);
  } else if (exponent == 0 && frac_hi == 0 && lo == 0) {
    bits = 0;
  } else {
    int e = exponent - 16383 + 1023;
    // 52 bits of the double's fraction: the 48 of frac_hi and the top 4 of lo, rounded to
    // nearest even on the 60 bits left over.
    uint64_t mant = frac_hi << 4 | lo >> 60;
    uint64_t rest = lo << 4;
    if (e >= 0x7ff) {
      bits = 0x7ffULL << 52;
    } else if (e <= 0) {  // subnormal double (or zero): shift the implicit 1 in
      if (e < -52) {
        bits = 0;
      } else {
        uint64_t full = mant | 1ULL << 52;
        int shift = 1 - e;
        uint64_t lost = full & ((1ULL << shift) - 1);
        uint64_t half = 1ULL << (shift - 1);
        bits = full >> shift;
        if (lost > half || (lost == half && (rest || (bits & 1)))) ++bits;
      }
    } else {
      bits = uint64_t(e) << 52 | mant;
      constexpr uint64_t kHalf = 1ULL << 59;
      if (rest > kHalf || (rest == kHalf && (bits & 1))) ++bits;  // may carry into the exponent
    }
  }
  if (negative) bits |= 1ULL << 63;
  double d;
  std::memcpy(&d, &bits, 8);
  return d;
}

namespace {

struct Spec {
  std::string flags;
  int width = -1;      // -1: none
  int precision = -1;  // -1: none
  bool left = false;
};

std::string host_format(const std::string& spec, auto value) {
  char small[128];
  int n = std::snprintf(small, sizeof(small), spec.c_str(), value);
  if (n < 0) return {};
  if (size_t(n) < sizeof(small)) return std::string(small, size_t(n));
  std::string big(size_t(n) + 1, '\0');
  std::snprintf(big.data(), big.size(), spec.c_str(), value);
  big.resize(size_t(n));
  return big;
}

std::string spec_text(const Spec& s, const char* length, char conversion) {
  std::string out = "%" + s.flags;
  if (s.width >= 0) out += std::to_string(s.width);
  if (s.precision >= 0) out += "." + std::to_string(s.precision);
  return out + length + conversion;
}

// Text padded to the width (strings, characters, %p).
void pad(std::string& out, const std::string& text, const Spec& s) {
  size_t width = s.width > 0 ? size_t(s.width) : 0;
  if (text.size() >= width) {
    out += text;
  } else if (s.left) {
    out += text + std::string(width - text.size(), ' ');
  } else {
    out += std::string(width - text.size(), ' ') + text;
  }
}

// A code point as UTF-8 (U+FFFD for what is not one).
std::string utf8_of(uint32_t c) {
  if (c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) c = 0xfffd;
  std::string out;
  if (c < 0x80) {
    out += char(c);
  } else if (c < 0x800) {
    out += char(0xc0 | c >> 6);
    out += char(0x80 | (c & 0x3f));
  } else if (c < 0x10000) {
    out += char(0xe0 | c >> 12);
    out += char(0x80 | (c >> 6 & 0x3f));
    out += char(0x80 | (c & 0x3f));
  } else {
    out += char(0xf0 | c >> 18);
    out += char(0x80 | (c >> 12 & 0x3f));
    out += char(0x80 | (c >> 6 & 0x3f));
    out += char(0x80 | (c & 0x3f));
  }
  return out;
}

}  // namespace

std::string format(const char* fmt, SysvVaList* ap) {
  std::string out;
  if (!fmt) return out;
  int saved_errno = error_number();
  for (const char* p = fmt; *p;) {
    if (*p != '%') {
      const char* q = std::strchr(p, '%');
      size_t n = q ? size_t(q - p) : std::strlen(p);
      out.append(p, n);
      p += n;
      continue;
    }
    const char* start = p++;
    Spec s;
    while (*p && std::strchr("-+ #0'", *p)) {
      if (*p == '-') s.left = true;
      if (*p != '\'') s.flags += *p;
      ++p;
    }
    if (*p == '*') {
      int w = int(int32_t(va_next_gp(ap)));
      if (w < 0) {
        s.left = true;
        s.flags += '-';
        w = -w;
      }
      s.width = w;
      ++p;
    } else if (*p >= '0' && *p <= '9') {
      s.width = 0;
      while (*p >= '0' && *p <= '9') s.width = s.width * 10 + (*p++ - '0');
    }
    if (*p == '$') {  // positional argument: not supported, written as it is
      out.append(start, size_t(p + 1 - start));
      ++p;
      continue;
    }
    if (*p == '.') {
      ++p;
      if (*p == '*') {
        int pr = int(int32_t(va_next_gp(ap)));
        s.precision = pr < 0 ? -1 : pr;
        ++p;
      } else {
        s.precision = 0;
        while (*p >= '0' && *p <= '9') s.precision = s.precision * 10 + (*p++ - '0');
      }
    }
    // Length: how many bits the argument has (bionic LP64).
    enum { kInt, kChar, kShort, kLong, kLongDouble } length = kInt;
    if (p[0] == 'h' && p[1] == 'h') {
      length = kChar, p += 2;
    } else if (*p == 'h') {
      length = kShort, ++p;
    } else if (p[0] == 'l' && p[1] == 'l') {
      length = kLong, p += 2;
    } else if (*p == 'l' || *p == 'j' || *p == 'z' || *p == 't' || *p == 'q') {
      length = kLong, ++p;
    } else if (*p == 'L') {
      length = kLongDouble, ++p;
    }
    char c = *p;
    if (!c) {
      out.append(start);
      break;
    }
    ++p;
    switch (c) {
      case '%':
        out += '%';
        break;
      case 'd':
      case 'i': {
        uint64_t raw = va_next_gp(ap);
        long long v = length == kLong    ? (long long)int64_t(raw)
                      : length == kShort ? (long long)int16_t(raw)
                      : length == kChar  ? (long long)int8_t(raw)
                                         : (long long)int32_t(raw);
        out += host_format(spec_text(s, "ll", c), v);
        break;
      }
      case 'u':
      case 'o':
      case 'x':
      case 'X': {
        uint64_t raw = va_next_gp(ap);
        unsigned long long v = length == kLong    ? raw
                               : length == kShort ? uint16_t(raw)
                               : length == kChar  ? uint8_t(raw)
                                                  : uint32_t(raw);
        out += host_format(spec_text(s, "ll", c), v);
        break;
      }
      case 'p': {
        // bionic: unsigned hexadecimal with the 0x prefix, null included ("0x0").
        uintptr_t v = uintptr_t(va_next_gp(ap));
        char hex[24];
        std::snprintf(hex, sizeof(hex), "0x%llx", (unsigned long long)v);
        pad(out, hex, s);
        break;
      }
      case 'e':
      case 'E':
      case 'f':
      case 'F':
      case 'g':
      case 'G':
      case 'a':
      case 'A': {
        double v = length == kLongDouble ? va_next_long_double(ap) : va_next_double(ap);
        out += host_format(spec_text(s, "", c), v);
        break;
      }
      case 'c':
      case 'C': {
        uint32_t v = uint32_t(va_next_gp(ap));
        pad(out, (c == 'C' || length == kLong) ? utf8_of(v) : std::string(1, char(v)), s);
        break;
      }
      case 's':
      case 'S': {
        const void* v = reinterpret_cast<const void*>(va_next_gp(ap));
        std::string text;
        if (!v) {
          text = "(null)";
        } else if (c == 'S' || length == kLong) {  // wchar_t: 32 bits on Android
          const uint32_t* w = static_cast<const uint32_t*>(v);
          for (size_t i = 0; w[i] && (s.precision < 0 || text.size() < size_t(s.precision)); ++i) {
            std::string ch = utf8_of(w[i]);
            if (s.precision >= 0 && text.size() + ch.size() > size_t(s.precision)) break;
            text += ch;
          }
        } else {
          const char* str = static_cast<const char*>(v);
          text = s.precision >= 0 ? std::string(str, strnlen(str, size_t(s.precision))) : std::string(str);
        }
        pad(out, text, s);
        break;
      }
      case 'm': {
        const char* t = error_text(saved_errno);
        pad(out, t ? std::string(t) : "Unknown error " + std::to_string(saved_errno), s);
        break;
      }
      case 'n':
        fortify_fatal("%n not allowed on Android");
      default:  // unknown conversion: written as it is, as bionic does
        out.append(start, size_t(p - start));
        break;
    }
  }
  return out;
}

}  // namespace aa::bionic
