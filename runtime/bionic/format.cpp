// printf formatting for the shims, after bionic's libc/stdio/vfprintf.cpp, vfwprintf.cpp and
// printf_common.h (android-17.0.0_r1), for char and for wchar_t (32 bits: char32_t here). The
// format is walked as they do, positional arguments (%1$s, %2$*1$d) included, and each argument
// taken from the .so's System V va_list by its conversion and length (LP64: %ld is 64 bits, a long
// double is binary128). Integers and hexadecimal floats are written here; the digits of decimal
// ones by the host's snprintf, or by libquadmath for a long double: both are exact.
// bionic's own behaviours: %p as 0x... (0x0 for null), "(null)" for a null %s, %m as
// strerror(errno) and %#m as its name, %n refused by FORTIFY, 0 as padding for any conversion, an
// unknown conversion written as its character, C23's %b, %w8d and %wf32u.

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

#include "bionic/internal.h"

extern "C" int quadmath_snprintf(char* s, size_t size, const char* format, ...);

namespace aa::bionic {

namespace {

enum : unsigned {
  kAlt = 1, kLeft = 2, kZeroPad = 4, kLongDouble = 8, kShort = 0x10, kChar = 0x20,
  kLong = 0x40, kLongLong = 0x80, kPtrdiff = 0x100, kSize = 0x200, kIntmax = 0x400,
  k64Bits = kLong | kLongLong | kPtrdiff | kSize | kIntmax,
};

struct Error {  // the conversion cannot go on: -1 with this errno
  int number;
};

template <typename Char>
bool digit(Char c) {
  return c >= Char('0') && c <= Char('9');
}
void append_digit(int& value, int d) {
  if (__builtin_mul_overflow(value, 10, &value) || __builtin_add_overflow(value, d, &value)) throw Error{kENOMEM};
}

// --- Arguments ------------------------------------------------------------------------------------

using Kind = FormatArgument;
union Value {
  uint64_t integer;
  double number;
  __float128 quad;
};

__float128 va_next_quad(SysvVaList* ap) {
  __float128 v;
  if (ap->fp_offset <= 176 - 16) {
    std::memcpy(&v, ap->reg_save_area + ap->fp_offset, sizeof v);
    ap->fp_offset += 16;
  } else {
    const auto p = (reinterpret_cast<uintptr_t>(ap->overflow_arg_area) + 15) & ~uintptr_t(15);
    std::memcpy(&v, reinterpret_cast<void*>(p), sizeof v);
    ap->overflow_arg_area = reinterpret_cast<uint8_t*>(p + 16);
  }
  return v;
}

// __find_arguments' first half: the type of each argument, by its number (an int when the format does
// not use it), without reading any.
class Types {
 public:
  Value get(Kind kind) {
    if (next_ >= 4096) throw Error{kENOMEM};  // NL_ARGMAX
    if (size_t(next_) >= kinds_.size()) kinds_.resize(size_t(next_) + 1, Kind::kInteger);
    kinds_[size_t(next_++)] = kind;
    return Value{0};
  }
  int swap_position(int n) { return std::exchange(next_, n); }
  void position(int n) { next_ = n; }
  const std::vector<Kind>& kinds() const { return kinds_; }

 private:
  std::vector<Kind> kinds_;
  int next_ = 1;
};

// The arguments, read in turn until the format numbers one; then all at once, by their types.
template <typename Char>
class Arguments {
 public:
  Arguments(const Char* format, SysvVaList* ap) : format_(format), ap_(ap), first_(*ap) {}
  Value get(Kind kind) {
    if (table_.empty()) {
      ++next_;
      return read(kind);
    }
    return size_t(next_) < table_.size() ? table_[size_t(next_++)] : Value{0};
  }
  int swap_position(int n) {
    build();
    return std::exchange(next_, n);
  }
  void position(int n) {
    build();
    next_ = n;
  }

 private:
  Value read(Kind kind) {
    Value v{0};
    if (kind == Kind::kDouble) v.number = va_next_double(ap_);
    else if (kind == Kind::kQuad) v.quad = va_next_quad(ap_);
    else v.integer = va_next_gp(ap_);
    return v;
  }
  void build();

  const Char* format_;
  SysvVaList* ap_;
  SysvVaList first_;
  std::vector<Value> table_;
  int next_ = 1;
};

// --- A conversion's specification -----------------------------------------------------------------

struct Spec {
  unsigned flags = 0;
  int width = 0;
  int precision = -1;  // -1: none
  char sign = 0;       // '+' or ' ' asked for; then the number's
};

unsigned fixed_size_flag(int size, bool fast) {
  if (size == 8) return kChar;
  if (size == 16) return fast ? kLongLong : kShort;
  if (size == 32) return fast ? unsigned(kLongLong) : 0;
  if (size == 64) return kLongLong;
  fortify_fatal("%w" + std::string(fast ? "f" : "") + std::to_string(size) + " is unsupported");
}

// A '*': its argument, the one numbered n for "*n$".
template <typename Char, typename Source>
int star(const Char*& p, Source& arguments) {
  int n = 0;
  const Char* q = p;
  for (; digit(*q); ++q) append_digit(n, int(*q - Char('0')));
  if (*q != Char('$')) return int(int32_t(arguments.get(Kind::kInteger).integer));
  p = q + 1;
  const int next = arguments.swap_position(n);
  const int value = int(int32_t(arguments.get(Kind::kInteger).integer));
  arguments.position(next);
  return value;
}

// What follows a '%' up to its conversion, which is returned (0 at the end of the format).
template <typename Char, typename Source>
Char parse(const Char*& p, Spec& s, Source& arguments) {
  for (Char c = *p++;;) {
    switch (c) {
      case ' ': if (!s.sign) s.sign = ' '; break;
      case '+': s.sign = '+'; break;
      case '#': s.flags |= kAlt; break;
      case '\'': break;  // no grouping
      case '-': s.flags |= kLeft; break;
      case '0': s.flags |= kZeroPad; break;
      case '*':
        s.width = star(p, arguments);
        if (s.width == INT_MIN) throw Error{kENOMEM};
        if (s.width < 0) s.width = -s.width, s.flags |= kLeft;
        break;
      case '.': {
        if (*p == Char('*')) {
          ++p;
          s.precision = std::max(star(p, arguments), -1);
          break;
        }
        int n = 0;
        for (c = *p++; digit(c); c = *p++) append_digit(n, int(c - Char('0')));
        if (c == Char('$')) {
          arguments.position(n);
          break;
        }
        s.precision = n;
        continue;
      }
      case '1': case '2': case '3': case '4': case '5': case '6': case '7': case '8': case '9': {
        int n = 0;
        for (; digit(c); c = *p++) append_digit(n, int(c - Char('0')));
        if (c == Char('$')) {
          arguments.position(n);
          break;
        }
        s.width = n;
        continue;
      }
      case 'L': s.flags |= kLongDouble; break;
      case 'h':
        if (*p == Char('h')) ++p, s.flags |= kChar;
        else s.flags |= kShort;
        break;
      case 'l':
        if (*p == Char('l')) ++p, s.flags |= kLongLong;
        else s.flags |= kLong;
        break;
      case 'j': s.flags |= kIntmax; break;
      case 'q': s.flags |= kLongLong; break;
      case 't': s.flags |= kPtrdiff; break;
      case 'z': s.flags |= kSize; break;
      case 'w': {
        const bool fast = *p == Char('f');
        if (fast) ++p;
        int n = 0;
        for (c = *p++; digit(c); c = *p++) append_digit(n, int(c - Char('0')));
        s.flags |= fixed_size_flag(n, fast);
        continue;
      }
      case 'C': case 'D': case 'O': case 'S': case 'U':
        s.flags |= kLong;
        return Char(c + 32);
      default: return c;
    }
    c = *p++;
  }
}

template <typename Char>
Types argument_types(const Char* format) {
  Types types;
  for (const Char* p = format; *p;) {
    if (*p++ != Char('%')) continue;
    Spec s;
    const Char c = parse(p, s, types);
    if (!c) break;
    switch (c) {
      case 'b': case 'B': case 'c': case 'd': case 'i': case 'n': case 'o': case 'p': case 's': case 'u':
      case 'x': case 'X':
        types.get(Kind::kInteger);
        break;
      case 'a': case 'A': case 'e': case 'E': case 'f': case 'F': case 'g': case 'G':
        types.get(s.flags & kLongDouble ? Kind::kQuad : Kind::kDouble);
        break;
      default: break;
    }
  }
  return types;
}
template <typename Char>
void Arguments<Char>::build() {
  if (!table_.empty()) return;
  const Types types = argument_types(format_);
  SysvVaList* current = std::exchange(ap_, &first_);
  table_.resize(std::max<size_t>(types.kinds().size(), 1));
  for (size_t i = 1; i < types.kinds().size(); ++i) table_[i] = read(types.kinds()[i]);
  ap_ = current;
}

// --- Floating point --------------------------------------------------------------------------------

// __hdtoa and __hldtoa (gdtoa's hdtoa.c): the digits of |v| in base 16, `digits` of them (all that
// count when negative), and the exponent of 2 printed. Their rounding is kept as it is: past an 8,
// only the parity of the next digit counts.
__extension__ typedef unsigned __int128 QuadBits;
template <typename T>
std::string hexadecimal(T v, int digits, bool upper, int& exponent) {
  constexpr bool kIsQuad = sizeof(T) == 16;
  using Bits = std::conditional_t<kIsQuad, QuadBits, uint64_t>;
  constexpr int kFraction = kIsQuad ? 112 : 52, kBias = kIsQuad ? 16383 : 1023;
  constexpr size_t kDigits = kFraction / 4 + 1;
  Bits bits;
  std::memcpy(&bits, &v, sizeof bits);
  int biased = int(bits >> kFraction) & (2 * kBias + 1);
  exponent = 0;
  if (!biased && !(bits << 1)) return "0";
  int adjust = 0;
  if (!biased) {  // subnormal: normalized first
    v *= T(0x1p514);
    std::memcpy(&bits, &v, sizeof bits);
    biased = int(bits >> kFraction) & (2 * kBias + 1);
    adjust = 514;
  }
  exponent = biased - kBias - adjust;
  std::string s(std::max(kDigits, size_t(std::max(digits, 0))), '\0');
  for (size_t i = kDigits - 1; i > 0; --i, bits >>= 4) s[i] = char(bits & 0xf);
  s[0] = 1;
  size_t count = size_t(digits);
  if (digits < 0) {
    for (count = kDigits; count > 1 && !s[count - 1];) --count;
  }
  if (count < kDigits && s[count]) {
    const int next = count + 1 < kDigits ? s[count + 1] : 0;
    if (s[count] > 8 || (s[count] == 8 && (next & 1))) {
      size_t i = count;
      while (i > 0 && s[i - 1] == 0xf) s[--i] = 0;
      if (i > 0) ++s[i - 1];
      else s[0] = 1, exponent += 4;
    }
  }
  s.resize(count);
  for (char& c : s) c = (upper ? "0123456789ABCDEF" : "0123456789abcdef")[int(c)];
  return s;
}

// The digits, point and exponent of a finite |v| under e, f, g (or E, F, G).
std::string decimal(double v, char conversion, int precision, bool alt) {
  const char spec[] = {'%', '#', '.', '*', conversion, 0};
  char plain[] = {'%', '.', '*', conversion, 0};
  const char* format = alt ? spec : plain;
  char small[64];
  const int n = std::snprintf(small, sizeof small, format, precision, v);
  if (n < int(sizeof small)) return std::string(small, size_t(std::max(n, 0)));
  std::string big(size_t(n) + 1, '\0');
  std::snprintf(big.data(), big.size(), format, precision, v);
  big.resize(size_t(n));
  return big;
}
std::string decimal(__float128 v, char conversion, int precision, bool alt) {
  const std::string format = std::string(alt ? "%#.*Q" : "%.*Q") + conversion;
  char small[128];
  const int n = quadmath_snprintf(small, sizeof small, format.c_str(), precision, v);
  if (n < int(sizeof small)) return std::string(small, size_t(std::max(n, 0)));
  std::string big(size_t(n) + 1, '\0');
  quadmath_snprintf(big.data(), big.size(), format.c_str(), precision, v);
  big.resize(size_t(n));
  return big;
}

// A floating-point conversion: the text after the sign, `prefix` 'x' or 'X' for %a.
template <typename T>
std::string floating(T v, char conversion, Spec& s, char& prefix) {
  uint64_t high;
  std::memcpy(&high, reinterpret_cast<const char*>(&v) + sizeof(T) - 8, 8);
  if (high >> 63) s.sign = '-', v = -v;
  const bool upper = conversion < 'a';
  if (v != v || v - v != 0) {
    s.flags &= ~unsigned(kZeroPad);
    return v != v ? upper ? "NAN" : "nan" : upper ? "INF" : "inf";
  }
  const bool alt = (s.flags & kAlt) != 0;
  if (conversion != 'a' && conversion != 'A') {
    return decimal(v, conversion, s.precision < 0 ? 6 : s.precision, alt);
  }
  prefix = upper ? 'X' : 'x';
  int exponent;
  std::string digits = hexadecimal(v, s.precision < 0 ? -1 : s.precision + 1, upper, exponent);
  if (s.precision >= 0 && digits.size() < size_t(s.precision) + 1) digits.resize(size_t(s.precision) + 1, '0');
  if (digits.size() > 1 || alt) digits.insert(1, ".");
  return digits + (upper ? 'P' : 'p') + (exponent < 0 ? '-' : '+') + std::to_string(exponent < 0 ? -exponent : exponent);
}

// --- Text -----------------------------------------------------------------------------------------

// Text for the output's characters: ASCII from the host, a %s or a %ls of the application.
void convert(std::string& out, std::string_view ascii) { out = ascii; }
void convert(std::u32string& out, std::string_view ascii) { out.assign(ascii.begin(), ascii.end()); }

void string_argument(std::string& out, const char* s, int precision) {
  out.assign(s, precision < 0 ? std::strlen(s) : strnlen(s, size_t(precision)));
}
void string_argument(std::u32string& out, const char32_t* s, int precision) {
  size_t n = 0;
  while ((precision < 0 || n < size_t(precision)) && s[n]) ++n;
  out.assign(s, n);
}
// wcsconv: %ls in a char format; the precision counts bytes, no character is cut.
void string_argument(std::string& out, const char32_t* s, int precision) {
  for (; (precision < 0 || out.size() < size_t(precision)) && *s; ++s) {
    char bytes[4];
    const size_t n = encode_utf8(bytes, *s);
    if (n == size_t(-1)) throw Error{kEILSEQ};
    if (precision >= 0 && out.size() + n > size_t(precision)) break;
    out.append(bytes, n);
  }
}
// mbsconv: %s in a wchar_t format; the precision counts characters.
void string_argument(std::u32string& out, const char* s, int precision) {
  while (precision < 0 || out.size() < size_t(precision)) {
    char32_t c = 0;
    const size_t n = decode_utf8(&c, s, 4);
    if (n == size_t(-1) || n == size_t(-2)) throw Error{kEILSEQ};
    if (!n) break;
    out.push_back(c);
    s += n;
  }
}
void character(std::string& out, uint32_t c, bool wide) {
  if (!wide) return out.assign(1, char(c)), void();
  char bytes[4];
  const size_t n = encode_utf8(bytes, c);
  if (n == size_t(-1)) throw Error{kEILSEQ};
  out.assign(bytes, n);
}
void character(std::u32string& out, uint32_t c, bool wide) {
  if (!wide && c > 0x7f) throw Error{kEILSEQ};  // btowc's WEOF
  out.assign(1, char32_t(c));
}

// What is written: all counted, the first `limit` characters kept.
template <typename Char>
class Output {
 public:
  Output(std::basic_string<Char>& text, size_t limit) : text_(text), limit_(limit) {}
  void put(const Char* s, size_t n) {
    count(n);
    text_.append(s, std::min(n, room()));
  }
  void pad(Char c, int64_t n) {
    if (n <= 0) return;
    count(size_t(n));
    text_.append(std::min(size_t(n), room()), c);
  }
  int count() const { return count_; }

 private:
  size_t room() const { return limit_ - std::min(limit_, text_.size()); }
  void count(size_t n) {
    if (n > size_t(INT_MAX - count_)) throw Error{kENOMEM};
    count_ += int(n);
  }
  std::basic_string<Char>& text_;
  size_t limit_;
  int count_ = 0;
};

template <typename Char>
std::string integer(Spec& s, Char conversion, uint64_t raw, char& prefix) {
  uint64_t v = s.flags & k64Bits ? raw : s.flags & kShort ? uint16_t(raw) : s.flags & kChar ? uint8_t(raw) : uint32_t(raw);
  if (conversion == Char('d') || conversion == Char('i')) {
    const int64_t n = s.flags & k64Bits  ? int64_t(raw)
                      : s.flags & kShort ? int64_t(int16_t(raw))
                      : s.flags & kChar  ? int64_t(int8_t(raw))
                                         : int64_t(int32_t(raw));
    if (n < 0) s.sign = '-';
    v = n < 0 ? 0 - uint64_t(n) : uint64_t(n);
  } else {
    s.sign = 0;
  }
  const bool alt = (s.flags & kAlt) != 0;
  uint64_t base = 10;
  switch (conversion) {
    case 'b': case 'B': base = 2; break;
    case 'o': base = 8; break;
    case 'x': case 'X': case 'p': base = 16; break;
    default: break;
  }
  if (conversion == Char('p')) prefix = 'x';
  else if (alt && v && (base == 2 || base == 16)) prefix = char(conversion);
  if (s.precision >= 0) s.flags &= ~unsigned(kZeroPad);
  if (!v && !s.precision) return {};
  const char* digits = conversion == Char('X') ? "0123456789ABCDEF" : "0123456789abcdef";
  char buffer[65];
  char* p = std::end(buffer);
  do {
    *--p = digits[v % base];
  } while (v /= base);
  if (alt && base == 8 && *p != '0') *--p = '0';
  return std::string(p, std::end(buffer));
}

template <typename Char>
void run(Output<Char>& out, const Char* format, SysvVaList* ap) {
  const int caller_errno = error_number();
  Arguments<Char> arguments(format, ap);
  std::basic_string<Char> body;
  for (const Char* p = format;;) {
    const Char* start = p;
    while (*p && *p != Char('%')) ++p;
    out.put(start, size_t(p - start));
    if (!*p) return;
    ++p;
    Spec s;
    const Char c = parse(p, s, arguments);
    if (!c) return;
    char prefix = 0;           // the letter of a 0x, 0X, 0b, 0B
    size_t integer_digits = 0;  // of an integer: at least as many as its precision
    body.clear();
    switch (c) {
      case 'c':
        character(body, uint32_t(arguments.get(Kind::kInteger).integer), (s.flags & kLong) != 0);
        s.sign = 0;
        break;
      case 'p': s.flags |= kLong; [[fallthrough]];
      case 'b': case 'B': case 'd': case 'i': case 'o': case 'u': case 'x': case 'X':
        convert(body, integer(s, c, arguments.get(Kind::kInteger).integer, prefix));
        integer_digits = size_t(std::max(s.precision, 0));
        break;
      case 'a': case 'A': case 'e': case 'E': case 'f': case 'F': case 'g': case 'G':
        if (s.flags & kLongDouble) convert(body, floating(arguments.get(Kind::kQuad).quad, char(c), s, prefix));
        else convert(body, floating(arguments.get(Kind::kDouble).number, char(c), s, prefix));
        break;
      case 'm': {
        const char* name = s.flags & kAlt ? errno_name(caller_errno) : nullptr;
        if ((s.flags & kAlt) && !name) {
          s.flags |= kLong;
          convert(body, integer(s, Char('d'), uint64_t(int64_t(caller_errno)), prefix));
          integer_digits = size_t(std::max(s.precision, 0));
          break;
        }
        const char* text = name ? name : error_text(caller_errno);
        const std::string unknown = text ? std::string() : "Unknown error " + std::to_string(caller_errno);
        string_argument(body, text ? text : unknown.c_str(), s.precision);
        s.sign = 0;
        break;
      }
      case 'n': fortify_fatal("%n not allowed on Android");
      case 's': {
        const uint64_t argument = arguments.get(Kind::kInteger).integer;
        if (!argument) string_argument(body, "(null)", s.precision);
        else if (s.flags & kLong) string_argument(body, reinterpret_cast<const char32_t*>(argument), s.precision);
        else string_argument(body, reinterpret_cast<const char*>(argument), s.precision);
        s.sign = 0;
        break;
      }
      default:  // the character itself, %% among them
        body.assign(1, c);
        s.sign = 0;
        break;
    }
    const size_t digits = std::max(integer_digits, body.size());
    const int64_t padding = s.width - int64_t(digits) - (s.sign ? 1 : 0) - (prefix ? 2 : 0);
    if (!(s.flags & (kLeft | kZeroPad))) out.pad(Char(' '), padding);
    if (s.sign) out.pad(Char(s.sign), 1);
    if (prefix) out.pad(Char('0'), 1), out.pad(Char(prefix), 1);
    if ((s.flags & (kLeft | kZeroPad)) == kZeroPad) out.pad(Char('0'), padding);
    out.pad(Char('0'), int64_t(digits - body.size()));
    out.put(body.data(), body.size());
    if (s.flags & kLeft) out.pad(Char(' '), padding);
  }
}

template <typename Char>
int format_into(std::basic_string<Char>& text, const Char* fmt, SysvVaList* ap, size_t limit) {
  Output<Char> out(text, limit);
  try {
    run(out, fmt, ap);
  } catch (const Error& e) {
    return fail(e.number);
  } catch (const std::bad_alloc&) {
    return fail(kENOMEM);
  }
  return out.count();
}

// The format's arguments from the first; none when it is refused (format() then says so).
template <typename Char>
std::vector<FormatArgument> arguments_of(const Char* fmt) {
  try {
    const auto kinds = argument_types(fmt).kinds();
    return kinds.empty() ? kinds : std::vector<FormatArgument>(kinds.begin() + 1, kinds.end());
  } catch (const Error&) {
    return {};
  }
}

}  // namespace

int format(std::string& text, const char* fmt, SysvVaList* ap, size_t limit) { return format_into(text, fmt, ap, limit); }
int format(std::u32string& text, const char32_t* fmt, SysvVaList* ap, size_t limit) {
  return format_into(text, fmt, ap, limit);
}
std::vector<FormatArgument> format_arguments(const char* fmt) { return arguments_of(fmt); }
std::vector<FormatArgument> format_arguments(const char32_t* fmt) { return arguments_of(fmt); }
std::string format(const char* fmt, SysvVaList* ap) {
  std::string text;
  if (fmt) format(text, fmt, ap);
  return text;
}

}  // namespace aa::bionic
