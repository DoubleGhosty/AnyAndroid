// iconv.h as bionic implements it (android-17.0.0_r1: libc/bionic/iconv.cpp): ASCII, UTF-8,
// UTF-16 and UTF-32 of either byte order, and wchar_t (UTF-32LE), with GNU's //IGNORE and
// //TRANSLIT after the destination's name.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

constexpr int kE2BIG = 7, kEILSEQ = 84;

enum class Encoding { kAscii, kUtf8, kUtf16le, kUtf16be, kUtf32le, kUtf32be };
enum class Mode { kError, kIgnore, kTranslit };

// Unicode's charset alias matching (tr22): neither case, nor punctuation, nor a zero before a
// digit counts, in the name that the application gives.
bool matches(const char* name, const char* known) {
  while (*name && *known) {
    while (*name && !(std::isalnum(uint8_t(*name)) && (*name != '0' || !std::isdigit(uint8_t(name[1]))))) ++name;
    if (std::tolower(uint8_t(*name)) != *known) break;
    ++name;
    ++known;
  }
  return (!*name || std::strncmp(name, "//", 2) == 0) && !*known;
}

bool parse(const char* name, Encoding& encoding, Mode* mode) {
  if (const char* suffix = std::strstr(name, "//")) {
    if (!mode) return false;  // only the destination takes one
    if (!std::strcmp(suffix, "//IGNORE")) *mode = Mode::kIgnore;
    else if (!std::strcmp(suffix, "//TRANSLIT")) *mode = Mode::kTranslit;
    else return false;
  }
  static constexpr struct {
    const char* name;
    Encoding encoding;
  } kKnown[] = {
      {"utf8", Encoding::kUtf8},       {"ascii", Encoding::kAscii},     {"usascii", Encoding::kAscii},
      {"utf16le", Encoding::kUtf16le}, {"utf16be", Encoding::kUtf16be}, {"utf32le", Encoding::kUtf32le},
      {"utf32be", Encoding::kUtf32be}, {"wchart", Encoding::kUtf32le},
  };
  for (const auto& k : kKnown) {
    if (matches(name, k.name)) {
      encoding = k.encoding;
      return true;
    }
  }
  return false;
}

struct Converter {
  Encoding from = Encoding::kUtf8, to = Encoding::kUtf8;
  Mode mode = Mode::kError;
};

enum class Step { kDone, kInvalid, kFailed };  // kInvalid: EILSEQ, which the mode may forgive

// The next character of the source and its length; kFailed with errno when it is cut short.
Step read_character(Encoding from, const uint8_t* s, size_t left, char32_t& c, size_t& used) {
  const auto cut_short = [] {
    set_errno(kEINVAL);
    return Step::kFailed;
  };
  const bool big = from == Encoding::kUtf16be || from == Encoding::kUtf32be;
  const auto unit16 = [&](const uint8_t* p) { return char32_t(big ? p[0] << 8 | p[1] : p[1] << 8 | p[0]); };
  switch (from) {
    case Encoding::kAscii:
      c = *s;
      used = 1;
      return c > 0x7f ? Step::kInvalid : Step::kDone;
    case Encoding::kUtf8:
      used = decode_utf8(&c, reinterpret_cast<const char*>(s), left);
      if (used == size_t(-2)) return cut_short();
      if (used == size_t(-1)) {
        // bionic then skips -1 byte, back into what it converted: one byte forward here.
        used = 1;
        return Step::kInvalid;
      }
      // A NUL counts for no byte: bionic writes it until the destination is full. Not here.
      if (!used) c = 0, used = 1;
      return Step::kDone;
    case Encoding::kUtf16le:
    case Encoding::kUtf16be:
      if (left < 2) return cut_short();
      c = unit16(s);
      used = 2;
      if (c >= 0xd800 && c < 0xe000) {
        if (c >= 0xdc00) {  // a low surrogate first: refused in every mode
          set_errno(kEILSEQ);
          return Step::kFailed;
        }
        if (left < 4) return cut_short();
        c = 0x10000 + ((c - 0xd800) << 10) + (unit16(s + 2) - 0xdc00);
        used = 4;
      }
      return Step::kDone;
    case Encoding::kUtf32le:
    case Encoding::kUtf32be:
      if (left < 4) return cut_short();
      c = big ? unit16(s) << 16 | unit16(s + 2) : unit16(s + 2) << 16 | unit16(s);
      used = 4;
      return Step::kDone;
  }
  return Step::kFailed;
}

// The bytes of `c` in the destination's encoding: 0 when it has none (EILSEQ).
size_t write_character(Encoding to, char32_t c, char* out) {
  const bool big = to == Encoding::kUtf16be || to == Encoding::kUtf32be;
  const auto unit16 = [&](char* p, char32_t u) {
    p[big ? 1 : 0] = char(u);
    p[big ? 0 : 1] = char(u >> 8);
  };
  switch (to) {
    case Encoding::kAscii:
      *out = char(c);
      return c > 0x7f ? 0 : 1;
    case Encoding::kUtf8: {
      const size_t n = encode_utf8(out, c);
      return n == size_t(-1) ? 0 : n;
    }
    case Encoding::kUtf16le:
    case Encoding::kUtf16be:
      if (c < 0x10000) {
        unit16(out, c);
        return 2;
      }
      c -= 0x10000;
      unit16(out, 0xd800 | c >> 10);
      unit16(out + 2, 0xdc00 | (c & 0x3ff));
      return 4;
    case Encoding::kUtf32le:
    case Encoding::kUtf32be:
      unit16(out + (big ? 2 : 0), c & 0xffff);
      unit16(out + (big ? 0 : 2), c >> 16);
      return 4;
  }
  return 0;
}

Converter* bad_converter() { return reinterpret_cast<Converter*>(intptr_t(-1)); }

Converter* AA_SYSV bi_iconv_open(const char* to, const char* from) {
  Converter parsed;
  if (!parse(from, parsed.from, nullptr) || !parse(to, parsed.to, &parsed.mode)) {
    set_errno(kEINVAL);
    return bad_converter();
  }
  return new Converter(parsed);
}

size_t AA_SYSV bi_iconv(Converter* converter, char** src, size_t* src_left, char** dst, size_t* dst_left) {
  if (converter == bad_converter()) return set_errno(kEBADF), size_t(-1);
  if (!src || !*src) return 0;  // no encoding has a state to flush
  const Mode mode = converter->mode;
  size_t replaced = 0;
  bool ignored = false;
  const auto refuse = [](int e) {
    set_errno(e);
    return size_t(-1);
  };
  while (*src_left > 0) {
    char32_t c = 0;
    size_t used = 0;
    Step step = read_character(converter->from, reinterpret_cast<const uint8_t*>(*src), *src_left, c, used);
    if (step == Step::kFailed) return size_t(-1);
    char bytes[4];
    size_t written = 0;
    if (step == Step::kDone && !(written = write_character(converter->to, c, bytes))) step = Step::kInvalid;
    if (step == Step::kInvalid) {
      if (mode == Mode::kError) return refuse(kEILSEQ);
      if (mode == Mode::kIgnore) {
        *src += used;
        *src_left -= used;
        ignored = true;
        continue;
      }
      ++replaced;
      written = write_character(converter->to, U'?', bytes);
    }
    if (written > *dst_left) return refuse(kE2BIG);
    std::memcpy(*dst, bytes, written);
    *src += used;
    *src_left -= used;
    *dst += written;
    *dst_left -= written;
  }
  if (mode == Mode::kTranslit) return replaced;
  return ignored ? refuse(kEILSEQ) : 0;
}

int AA_SYSV bi_iconv_close(Converter* converter) {
  if (converter == bad_converter()) return fail(kEBADF);
  delete converter;
  return 0;
}

}  // namespace

void add_iconv(Table& t) {
  t["iconv_open"] = addr(&bi_iconv_open);
  t["iconv"] = addr(&bi_iconv);
  t["iconv_close"] = addr(&bi_iconv_close);
}

}  // namespace aa::bionic
