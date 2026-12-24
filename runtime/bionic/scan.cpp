// The scanf family (stdio.h) as bionic's vfscanf.cpp and parsefloat.c (android-17.0.0_r1) read,
// character by character, from a string (sscanf, vsscanf) or a stream (stdio.cpp), and swprintf on
// the shims' printf. The conversions of C23 (%b, 0b under %i, %w8d) and POSIX's %ms with their
// lengths; a long double (%Lf) is IEEE binary128, as on Android x86_64 (libquadmath parses it).
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "bionic/internal.h"

extern "C" __float128 strtoflt128(const char* s, char** end);  // libquadmath

namespace aa::bionic {

namespace {

bool space(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
bool digit(int c) { return c >= '0' && c <= '9'; }
bool alnum(int c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool hex_digit(int c) { return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

enum class Len { kInt, kChar, kShort, kLong, kLongDouble };

template <typename T>
void store(void* p, T v) {
  std::memcpy(p, &v, sizeof v);
}
void store_int(void* p, Len len, uint64_t v) {
  switch (len) {
    case Len::kChar: store<uint8_t>(p, uint8_t(v)); break;
    case Len::kShort: store<uint16_t>(p, uint16_t(v)); break;
    case Len::kLong: store<uint64_t>(p, v); break;  // l, ll, j, z, t, q: 64 bits on LP64
    default: store<uint32_t>(p, uint32_t(v)); break;
  }
}

// %w8 to %w64, %wf8 to %wf64 (bionic's w_to_flag).
Len exact_length(int size, bool fast) {
  if (size == 8) return Len::kChar;
  if (size == 16) return fast ? Len::kLong : Len::kShort;
  if (size == 32) return fast ? Len::kLong : Len::kInt;
  if (size == 64) return Len::kLong;
  fortify_fatal("%w" + std::string(fast ? "f" : "") + std::to_string(size) + " is unsupported");
}

constexpr size_t kNumber = 512;  // the longest number read (BUF - 1)

// The characters of an integer, as strtoll takes them; empty without a digit.
std::string integer(Source& in, size_t width, int& base, bool hex_prefix, bool binary_prefix) {
  std::string text;
  bool sign_ok = true, no_digit = true, no_other_digit = true, sign = false;
  for (int c; text.size() < width && (c = in.peek()) >= 0; in.next()) {
    const bool second = text.size() == 1 + size_t(sign);
    if (c == '0') {
      if (base == 0) base = 8, hex_prefix = binary_prefix = true;
      if (!no_other_digit) hex_prefix = binary_prefix = false;
      sign_ok = no_digit = no_other_digit = false;
    } else if ((c == 'b' || c == 'B') && binary_prefix && second) {
      base = 2, binary_prefix = false;
    } else if ((c == 'x' || c == 'X') && hex_prefix && second) {
      base = 16, hex_prefix = false;
    } else if (hex_digit(c)) {
      if (base == 0) base = 10;
      if (base != 16 && c - '0' >= base) break;
      sign_ok = no_digit = hex_prefix = binary_prefix = false;
    } else if ((c == '+' || c == '-') && sign_ok) {
      sign_ok = false, sign = true;
    } else {
      break;
    }
    text.push_back(char(c));
  }
  // A sign alone, or the prefix of a number that does not follow, goes back.
  if (no_digit) {
    if (!text.empty()) in.back(text.back());
    return {};
  }
  const char last = text.back();
  if ((base == 2 && (last == 'b' || last == 'B')) || last == 'x' || last == 'X') {
    in.back(last);
    text.pop_back();
  }
  return text;
}

// The longest floating-point number, NaN and infinity included; what was read past it goes back.
std::string floating(Source& in, size_t width) {
  enum { kStart, kSign, kInf, kNan, kMaybeHex, kDigits, kFraction, kExponent, kExponentDigits } state = kStart;
  std::string text;
  size_t good = 0;
  int word = 0;  // place in "infinity", "nan(...)"
  bool mantissa = false, hex = false;
  for (int c; text.size() < width && (c = in.peek()) >= 0; in.next()) {
    bool commit = false, done = false;
    if (state == kStart) {
      state = kSign;
      if (c == '-' || c == '+') {
        text.push_back(char(c));
        continue;
      }
    }
    if (state == kSign) {
      if (c == '0') {
        state = kMaybeHex;
        good = text.size() + 1;
        text.push_back(char(c));
        continue;
      }
      if ((c | 32) == 'i' || (c | 32) == 'n') {
        state = (c | 32) == 'i' ? kInf : kNan;
        text.push_back(char(c));
        continue;
      }
      state = kDigits;
    }
    if (state == kMaybeHex) {
      state = kDigits;
      if ((c | 32) == 'x') {
        hex = true;
        text.push_back(char(c));
        continue;
      }
      mantissa = true;
    }
    if (state == kDigits) {
      if ((hex && hex_digit(c)) || digit(c)) {
        mantissa = commit = true;
      } else {
        state = kFraction;
        if (c == '.') {
          if (mantissa) good = text.size() + 1;
          text.push_back('.');
          continue;
        }
      }
    }
    switch (state) {
      case kInf:
        done = word > 6 || (c | 32) != "nfinity"[word];
        commit = word == 1 || word == 6;
        ++word;
        break;
      case kNan:
        if (word < 0) done = true;
        else if (word < 2) done = (c | 32) != "an"[word], commit = word == 1;
        else if (word == 2) done = c != '(';
        else if (c == ')') commit = true, word = -2;
        else done = !alnum(c) && c != '_';
        ++word;
        break;
      case kFraction:
        if ((c | 32) == (hex ? 'p' : 'e')) {
          done = !mantissa;
          state = kExponent;
        } else if ((hex && hex_digit(c)) || digit(c)) {
          mantissa = commit = true;
        } else {
          done = true;
        }
        break;
      case kExponent:
        state = kExponentDigits;
        if (c == '-' || c == '+') break;
        [[fallthrough]];
      case kExponentDigits:
        commit = digit(c);
        done = !commit;
        break;
      default: break;
    }
    if (done) break;
    text.push_back(char(c));
    if (commit) good = text.size();
  }
  while (text.size() > good) {
    in.back(text.back());
    text.pop_back();
  }
  return text;
}

// The set after "%[" (past its bracket): true for the characters taken.
const char* scan_set(const char* f, bool (&set)[256]) {
  const bool negate = *f == '^';
  if (negate) ++f;
  std::fill(std::begin(set), std::end(set), negate);
  if (!*f) return f;
  int c = uint8_t(*f++);
  for (;;) {
    set[c] = !negate;
    for (;;) {
      const int n = uint8_t(*f);
      if (n == 0) return f;
      ++f;
      if (n == ']') return f;
      if (n != '-') {
        c = n;
        break;
      }
      const int to = uint8_t(*f);
      if (to == ']' || to < c) {  // a '-' that makes no range
        c = '-';
        break;
      }
      ++f;
      do {  // as bionic: [a-a] also takes 'b'
        set[++c & 255] = !negate;
      } while (c < to);
    }
  }
}

// What %c, %s and %[ write: the caller's array, or with 'm' one of malloc given at the end.
class Text {
 public:
  Text(bool suppress, bool allocated, bool wide, SysvVaList* ap) : wide_(wide), allocated_(allocated) {
    if (!suppress) target_ = reinterpret_cast<void*>(va_next_gp(ap));
  }
  void put(char32_t c) {
    if (target_ && allocated_) gathered_.push_back(c);
    else if (target_ && wide_) store<uint32_t>(static_cast<char32_t*>(target_) + n_, uint32_t(c));
    else if (target_) static_cast<char*>(target_)[n_] = char(c);
    ++n_;
  }
  size_t size() const { return n_; }
  // False without memory.
  bool finish(bool terminate) {
    if (terminate) put(0), --n_;
    if (!target_ || !allocated_) return true;
    void* p = allocate(std::max<size_t>(gathered_.size(), 1) * (wide_ ? 4 : 1));
    if (!p) return false;
    for (size_t i = 0; i < gathered_.size(); ++i) {
      if (wide_) store<uint32_t>(static_cast<char32_t*>(p) + i, uint32_t(gathered_[i]));
      else static_cast<char*>(p)[i] = char(gathered_[i]);
    }
    store<void*>(target_, p);
    return true;
  }

 private:
  bool wide_, allocated_;
  void* target_ = nullptr;
  size_t n_ = 0;
  std::vector<char32_t> gathered_;
};

// The next character in UTF-8, its bytes in `bytes`: false on a sequence that is not (the source's
// error is then set).
bool wide_character(Source& in, char32_t* c, std::string* bytes) {
  bytes->clear();
  for (int b; (b = in.peek()) >= 0;) {
    bytes->push_back(char(b));
    in.next();
    const size_t r = decode_utf8(c, bytes->data(), bytes->size());
    if (r == size_t(-1)) break;
    if (r != size_t(-2)) return true;
  }
  in.fail();
  return false;
}

}  // namespace

int scan(Source& source, const char* fmt, SysvVaList* ap) {
  // Counts what is read, for %n.
  struct Counted : Source {
    explicit Counted(Source& s) : source(s) {}
    int peek() override { return source.peek(); }
    void next() override { source.next(), ++count; }
    void back(char c) override { source.back(c), --count; }
    void fail() override { source.fail(); }
    Source& source;
    uint64_t count = 0;
  } in(source);
  int assigned = 0;
  const auto input_failure = [&] { return assigned ? assigned : -1; };
  for (const char* f = fmt;;) {
    char c = *f++;
    if (!c) return assigned;
    if (space(c)) {
      while (space(in.peek())) in.next();
      continue;
    }
    bool suppress = false, allocated = false, literal = c != '%';
    size_t width = 0;
    Len len = Len::kInt;
    if (!literal) {
      for (bool more = true; more;) {
        c = *f++;
        switch (c) {
          case '*': suppress = true; break;
          case 'j': case 'q': case 't': case 'z': len = Len::kLong; break;
          case 'L': len = Len::kLongDouble; break;
          case 'h': len = *f == 'h' ? (++f, Len::kChar) : Len::kShort; break;
          case 'l': len = *f == 'l' ? (++f, Len::kLong) : Len::kLong; break;
          case 'm': allocated = true; break;
          case 'w': {
            const bool fast = *f == 'f';
            if (fast) ++f;
            int size = 0;
            while (digit(*f) && size < 1000) size = size * 10 + (*f++ - '0');
            len = exact_length(size, fast);
            break;
          }
          default:
            if (digit(c)) width = width * 10 + size_t(c - '0');
            else more = false;
            break;
        }
      }
      literal = c == '%';
    }
    if (literal) {
      const int got = in.peek();
      if (got < 0) return input_failure();
      if (got != uint8_t(c)) return assigned;
      in.next();
      continue;
    }
    if (c == '\0') return -1;
    if (c == 'n') {
      if (!suppress) store_int(reinterpret_cast<void*>(va_next_gp(ap)), len, in.count);
      continue;
    }
    const bool text = c == 'c' || c == 's' || c == '[';
    if (allocated && !text) fortify_fatal("scanf 'm' only works with %c/%s/%[");
    if (allocated && suppress) fortify_fatal("scanf 'm' makes no sense with '*'");
    bool set[256];
    if (c == '[') {
      f = scan_set(f, set);
    } else if (c == 's') {
      for (int i = 0; i < 256; ++i) set[i] = !space(i);
    }
    if (c != 'c' && c != '[') {
      while (space(in.peek())) in.next();
    }
    if (in.peek() < 0) return input_failure();
    if (c == 'c') {
      Text out(suppress, allocated, len == Len::kLong, ap);
      for (size_t left = width ? width : 1; left && in.peek() >= 0; --left) {
        char32_t wide = char32_t(in.peek());
        std::string bytes;
        if (len != Len::kLong) in.next();
        else if (!wide_character(in, &wide, &bytes)) return input_failure();
        out.put(wide);
      }
      if (!out.finish(false)) return input_failure();
      if (!suppress) ++assigned;
      continue;
    }
    if (text) {
      Text out(suppress, allocated, len == Len::kLong, ap);
      for (size_t left = width ? width : SIZE_MAX; left && in.peek() >= 0; --left) {
        char32_t wide = char32_t(in.peek());
        if (len != Len::kLong) {
          if (!set[wide]) break;
          in.next();
        } else {
          if (c == 's' && space(int(wide))) break;
          std::string bytes;
          if (!wide_character(in, &wide, &bytes)) return input_failure();
          if (c == '[' && wide < 0x80 && !set[wide]) {
            while (!bytes.empty()) in.back(bytes.back()), bytes.pop_back();
            break;
          }
        }
        out.put(wide);
      }
      if (c == '[' && out.size() == 0) return assigned;
      if (!out.finish(true)) return input_failure();
      if (!suppress) ++assigned;
      continue;
    }
    width = width == 0 ? kNumber : std::min(width, kNumber);
    if ((c >= 'e' && c <= 'g') || (c >= 'E' && c <= 'G') || c == 'a' || c == 'A') {
      const std::string number = floating(in, width);
      if (number.empty()) return assigned;
      if (suppress) continue;
      void* p = reinterpret_cast<void*>(va_next_gp(ap));
      if (len == Len::kLongDouble) store<__float128>(p, strtoflt128(number.c_str(), nullptr));
      else if (len == Len::kLong) store<double>(p, std::strtod(number.c_str(), nullptr));
      else store<float>(p, std::strtof(number.c_str(), nullptr));
      ++assigned;
      continue;
    }
    // Any other letter reads an int in base 10, or a long when it is a capital.
    int base = 10;
    bool is_signed = true;
    switch (c) {
      case 'b': base = 2; break;
      case 'i': base = 0; break;
      case 'O': case 'o': base = 8, is_signed = false; break;
      case 'u': is_signed = false; break;
      case 'X': case 'x': case 'p': base = 16, is_signed = false; break;
      default: break;
    }
    if (c >= 'A' && c <= 'Z' && c != 'X') len = Len::kLong;
    if (c == 'p') len = Len::kLong;
    const std::string number = integer(in, width, base, base == 16, base == 2);
    if (number.empty()) return assigned;
    if (suppress) continue;
    const uint64_t value = is_signed ? uint64_t(parse_integer<int64_t, const char>(number.c_str(), nullptr, base))
                                     : parse_integer<uint64_t, const char>(number.c_str(), nullptr, base);
    store_int(reinterpret_cast<void*>(va_next_gp(ap)), len, value);
    ++assigned;
  }
}

namespace {

// A string, whose NUL is the end.
struct StringSource : Source {
  explicit StringSource(const char* s) : at(s) {}
  int peek() override { return *at ? uint8_t(*at) : -1; }
  void next() override { ++at; }
  void back(char) override { --at; }
  const char* at;
};
int scan_string(const char* s, const char* fmt, SysvVaList* ap) {
  StringSource source(s);
  return scan(source, fmt, ap);
}

int AA_SYSV bi_vsscanf(const char* str, const char* fmt, SysvVaList* ap) { return scan_string(str, fmt, ap); }
int AA_SYSV bi_sscanf(const char* str, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = scan_string(str, fmt, AA_SYSV_VA_PTR(ap));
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
