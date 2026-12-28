// CharacterEncodingDetector (media_tag_encoding.h).
#include "framework-bridge/media_tag_encoding.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>

#include "third_party/frequent-characters/frequent_characters.h"

namespace aa::bridge::media {

namespace {

// --- ICU (ucsdet.h, ucnv.h) -------------------------------------------------------------------------

struct Detector;
struct Match;
struct Converter;

struct Icu {
  Detector*(__cdecl* open)(int*) = nullptr;
  void(__cdecl* close)(Detector*) = nullptr;
  void(__cdecl* set_text)(Detector*, const char*, int32_t, int*) = nullptr;
  const Match*(__cdecl* detect)(Detector*, int*) = nullptr;
  const Match**(__cdecl* detect_all)(Detector*, int32_t*, int*) = nullptr;
  const char*(__cdecl* name)(const Match*, int*) = nullptr;
  int32_t(__cdecl* confidence)(const Match*, int*) = nullptr;
  Converter*(__cdecl* open_converter)(const char*, int*) = nullptr;
  void(__cdecl* close_converter)(Converter*) = nullptr;
  int32_t(__cdecl* next)(Converter*, const char**, const char*, int*) = nullptr;
  void(__cdecl* convert)(Converter*, Converter*, char**, const char*, const char**, const char*, char16_t*, char16_t**, char16_t**,
                         const char16_t*, int8_t, int8_t, int*) = nullptr;
  bool loaded = false;

  Icu() {
    HMODULE dll = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return;
    const auto find = [dll](const char* symbol, auto& f) {
      f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, symbol)));
      return f != nullptr;
    };
    loaded = find("ucsdet_open", open) && find("ucsdet_close", close) && find("ucsdet_setText", set_text) &&
             find("ucsdet_detect", detect) && find("ucsdet_detectAll", detect_all) && find("ucsdet_getName", name) &&
             find("ucsdet_getConfidence", confidence) && find("ucnv_open", open_converter) &&
             find("ucnv_close", close_converter) && find("ucnv_getNextUChar", next) && find("ucnv_convertEx", convert);
  }
};
const Icu& icu() {
  static const Icu instance;
  return instance;
}

constexpr bool failed(int status) { return status > 0; }  // U_FAILURE

struct CloseDetector {
  void operator()(Detector* d) const { icu().close(d); }
};
struct CloseConverter {
  void operator()(Converter* c) const { icu().close_converter(c); }
};
using DetectorPtr = std::unique_ptr<Detector, CloseDetector>;
using ConverterPtr = std::unique_ptr<Converter, CloseConverter>;

ConverterPtr converter(const char* encoding) {
  int status = 0;
  ConverterPtr c(icu().open_converter(encoding, &status));
  if (failed(status)) c.reset();
  return c;
}

// --- The choice (getPreferred) ----------------------------------------------------------------------

const frequent_characters::Table* table_of(std::string_view encoding) {
  if (encoding == "GB18030") return &frequent_characters::kSimplifiedChinese;
  if (encoding == "Big5") return &frequent_characters::kTraditionalChinese;
  if (encoding == "EUC-KR") return &frequent_characters::kKorean;
  if (encoding == "EUC-JP" || encoding == "Shift_JIS") return &frequent_characters::kJapanese;
  return nullptr;
}

// How little a character belongs in the name of a song; 0 for an ordinary one.
int demerit_of(int32_t c) {
  if (c < 0x20 || (c >= 0x7f && c <= 0x9f)) return 100;                                      // control
  if (c == 0xa0 || (c >= 0xa2 && c <= 0xbe) || c == 0xd7 || c == 0xf7 || (c >= 0x2000 && c <= 0x209f)) return 10;
  if (c >= 0xe000 && c <= 0xf8ff) return 30;                                                 // private use
  if (c >= 0x2190 && c <= 0x2bff) return 10;                                                 // symbols
  if (c >= 0xfff0 && c <= 0xfffd) return 50;                                                 // replacement and specials
  return 0;
}

// ICU's confidence, or for the encodings of Asia the part of frequent characters, less the unlikely ones.
int weigh(std::string_view text, const char* encoding, int confidence) {
  const ConverterPtr in = converter(encoding);
  if (!in) return -1000;
  const frequent_characters::Table* table = table_of(encoding);
  int demerit = 0, frequent = 0, total = 0, status = 0;
  for (const char *at = text.data(), *end = at + text.size();;) {
    const int32_t c = icu().next(in.get(), &at, end, &status);
    if (failed(status)) break;  // the end, or what the encoding does not have
    if (const int d = demerit_of(c)) {
      demerit += d;
    } else if (table) {
      ++total;
      if (c <= 0xffff && std::binary_search(table->characters.begin(), table->characters.end(), uint16_t(c))) ++frequent;
    }
  }
  if (table && total != 0) confidence = std::clamp(int(10 + float((100 * frequent) / total) / table->coverage), 0, 100);
  return confidence - demerit;
}

struct Choice {
  const char* encoding = nullptr;
  bool good = false;  // sure of it, and well ahead of the next one
  int highest = 0;
};

// The encoding of a text by all of ICU's guesses.
Choice choose(Detector* detector, std::string_view text) {
  Choice out;
  int status = 0;
  int32_t count = 0;
  icu().set_text(detector, text.data(), int32_t(text.size()), &status);
  const Match** matches = icu().detect_all(detector, &count, &status);
  if (failed(status) || !matches || count <= 0) return out;
  if (count == 1) {
    out.encoding = icu().name(matches[0], &status);
    out.good = icu().confidence(matches[0], &status) > 15;
    return out;
  }
  int highest = 0, runner_up = -10000;
  for (int32_t i = 0; i < count; ++i) {
    status = 0;
    const char* encoding = icu().name(matches[i], &status);
    const int weight = weigh(text, encoding, icu().confidence(matches[i], &status));
    if (i == 0 || weight > highest) {
      if (i > 0) runner_up = highest;
      highest = weight;
      out.encoding = encoding;
    } else {
      runner_up = std::max(runner_up, weight);
    }
    if (i == 0 && weight == 100) break;  // it will be this one
  }
  // Without another one it is enough to be sure.
  out.good = highest - std::max(runner_up, 0) > 15;
  out.highest = highest;
  return out;
}

// --- The tags (detectAndConvert) --------------------------------------------------------------------

bool printable_ascii(std::string_view s) {
  return std::all_of(s.begin(), s.end(), [](char c) { return c >= 0x20 && c < 0x7f; });
}

bool speaks(std::string_view name) {
  return name == "artist" || name == "albumartist" || name == "composer" || name == "genre" || name == "album" || name == "title";
}

// Of `size` bytes with its zero, as strlcat fills it.
void append(std::string& text, std::string_view more) {
  constexpr size_t kSize = 1024;
  text.append(more.substr(0, kSize - 1 - std::min(text.size(), kSize - 1)));
}

std::string to_utf8(Converter* utf8, const char* encoding, const std::string& text) {
  ConverterPtr in = converter(encoding);
  if (!in) in = converter("ISO-8859-1");
  if (!in) return text;
  std::string out(text.size() * 3 + 1, '\0');
  char* target = out.data();
  const char* source = text.data();
  int status = 0;
  icu().convert(utf8, in.get(), &target, out.data() + out.size(), &source, text.data() + text.size(), nullptr, nullptr, nullptr, nullptr, 1,
                1, &status);
  if (failed(status)) return "???";
  out.resize(size_t(target - out.data()));
  // The trailing spaces but on the first byte, then the leading ones.
  while (out.size() > 1 && out.back() == ' ') out.pop_back();
  out.erase(0, std::min(out.find_first_not_of(' '), out.size()));
  return out;
}

void with_icu(Tags& tags) {
  int status = 0;
  const ConverterPtr utf8 = converter("UTF-8");
  const DetectorPtr detector(icu().open(&status));
  if (!utf8 || failed(status) || !detector) return;

  // All that is text, together: the more of it, the better ICU guesses.
  std::string text;
  bool ascii = true;
  for (const auto& [name, value] : tags) {
    if (printable_ascii(value) || !speaks(name)) continue;
    append(text, value);
    append(text, " ");
    ascii = false;
  }
  std::string common = "UTF-8";
  Choice all;
  all.good = true;
  if (!ascii) {
    all = choose(detector.get(), text);
    if (!all.good && (all.highest < 15 || text.size() < 20)) {
      bool added = false;
      for (const auto& [name, value] : tags) {
        if (!printable_ascii(value) || (name != "artist" && name != "album" && name != "title")) continue;
        append(text, value);
        append(text, " ");
        added = true;
      }
      if (added) {
        all = choose(detector.get(), text);
        if (!all.good && all.highest <= 15) all.encoding = nullptr;
      }
    }
    common = all.encoding ? all.encoding : "ISO-8859-1";
  }

  for (auto& [name, value] : tags) {
    std::string encoding = common;
    if (!ascii && speaks(name)) {
      if (!all.good && all.highest < 0) {
        const Choice own = choose(detector.get(), value);
        if (own.encoding && (own.good || own.highest > all.highest)) encoding = own.encoding;
      }
    } else if (printable_ascii(value)) {
      encoding = "UTF-8";
    } else {
      status = 0;
      icu().set_text(detector.get(), value.data(), int32_t(value.size()), &status);
      const Match* match = icu().detect(detector.get(), &status);
      if (failed(status) || !match) {
        value = "???";
        continue;
      }
      encoding = icu().name(match, &status);
    }
    if (encoding != "UTF-8") value = to_utf8(utf8.get(), encoding.c_str(), value);
  }
}

bool valid_utf8(const std::string& s) {
  return s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0) > 0;
}

void without_icu(Tags& tags) {
  for (auto& [name, value] : tags) {
    if (valid_utf8(value)) continue;
    std::string out;
    for (const char c : value) {
      const uint8_t b = uint8_t(c);
      if (b < 0x80) {
        out += c;
      } else {
        out += char(0xc0 | b >> 6);
        out += char(0x80 | (b & 0x3f));
      }
    }
    value = std::move(out);
  }
}

}  // namespace

void detect_and_convert(Tags& tags) {
  if (tags.empty()) return;
  if (icu().loaded) with_icu(tags);
  else without_icu(tags);
  std::erase_if(tags, [](const auto& tag) { return tag.second.empty(); });
}

}  // namespace aa::bridge::media
