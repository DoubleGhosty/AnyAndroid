// AFont, AFontMatcher and ASystemFontIterator (libandroid; NDK android/font.h, font_matcher.h, system_fonts.h), after
// frameworks/base/native/android/system_fonts.cpp at android-17.0.0_r1. The fonts are those the framework registered
// (Typeface's font map, minikin's SystemFonts: framework_fonts.cpp), or, in a process where it has registered none,
// those /system/etc/fonts.xml and /product/etc/fonts_customization.xml name, as there.
//
// Android goes through an unordered set of the fonts: their order says nothing. Here it is that of their registration.
#include <expat.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "framework-bridge/native_symbols.h"

namespace aa::bridge {

namespace {

constexpr const char* kTag = "SystemFont";

// --- fonts.xml ------------------------------------------------------------------------------------

// Its <family lang> and their <font weight style index> file <axis tag stylevalue/> </font>.
struct FontsXml {
  std::string directory;
  std::vector<NativeFont> fonts;
  int depth = 0;
  bool in_family = false, in_font = false;
  std::optional<std::string> locale;
  NativeFont font;
};

const char* attribute(const XML_Char** attributes, std::string_view name) {
  for (; *attributes; attributes += 2) {
    if (attributes[0] == name) return attributes[1];
  }
  return nullptr;
}

void XMLCALL on_start(void* user, const XML_Char* name, const XML_Char** attributes) {
  auto& x = *static_cast<FontsXml*>(user);
  const std::string_view element = name;
  const int depth = x.depth++;
  if (depth == 1 && element == "family") {
    x.in_family = true;
    const char* lang = attribute(attributes, "lang");
    x.locale = lang ? std::optional<std::string>(lang) : std::nullopt;
  } else if (depth == 2 && x.in_family && element == "font") {
    x.in_font = true;
    x.font = {};
    const char *weight = attribute(attributes, "weight"), *style = attribute(attributes, "style"),
               *index = attribute(attributes, "index");
    x.font.weight = weight ? uint16_t(std::strtol(weight, nullptr, 10)) : 400;
    x.font.italic = style && std::string_view(style) == "italic";
    x.font.index = index ? uint32_t(std::strtol(index, nullptr, 10)) : 0;
    x.font.locale = x.locale;
  } else if (depth == 3 && x.in_font && element == "axis") {
    const char *tag = attribute(attributes, "tag"), *value = attribute(attributes, "stylevalue");
    if (!tag || std::string_view(tag).size() != 4 || !value) return;
    uint32_t packed = 0;
    for (int i = 0; i < 4; ++i) packed = packed << 8 | uint8_t(tag[i]);
    x.font.axes.emplace_back(packed, float(std::strtod(value, nullptr)));
  }
}

void XMLCALL on_text(void* user, const XML_Char* text, int length) {
  auto& x = *static_cast<FontsXml*>(user);
  if (x.in_font && x.depth == 3) x.font.path.append(text, size_t(length));
}

bool is_regular_file(const std::string& path) {
  // struct stat of x86_64, whose st_mode is at 24.
  alignas(8) unsigned char st[144] = {};
  if (shim_function<int AA_SYSV(const char*, void*)>("stat")(path.c_str(), st) != 0) return false;
  const uint32_t mode = uint32_t(st[24]) | uint32_t(st[25]) << 8;
  return (mode & 0170000) == 0100000;
}

void XMLCALL on_end(void* user, const XML_Char*) {
  auto& x = *static_cast<FontsXml*>(user);
  --x.depth;
  if (x.depth == 1) x.in_family = false;
  if (x.depth != 2 || !x.in_font) return;
  x.in_font = false;
  constexpr std::string_view kSpaces = " \r\n\t";
  std::string& path = x.font.path;
  const size_t first = path.find_first_not_of(kSpaces);
  path = x.directory + (first == std::string::npos ? "" : path.substr(first, path.find_last_not_of(kSpaces) - first + 1));
  if (is_regular_file(path)) x.fonts.push_back(std::move(x.font));
}

// The fonts of the file, none for one that is absent or not well-formed (xmlReadFile gives no document).
void read_fonts_xml(const char* path, const char* directory, std::vector<NativeFont>& out) {
  const int fd = shim_function<int AA_SYSV(const char*, int, ...)>("open")(path, 02000000 /* O_RDONLY | O_CLOEXEC */);
  if (fd < 0) return;
  FontsXml x;
  x.directory = directory;
  const std::unique_ptr<XML_ParserStruct, void (*)(XML_Parser)> parser(XML_ParserCreate(nullptr), &XML_ParserFree);
  if (parser) {
    XML_SetUserData(parser.get(), &x);
    XML_SetElementHandler(parser.get(), &on_start, &on_end);
    XML_SetCharacterDataHandler(parser.get(), &on_text);
  }
  std::vector<char> block(size_t(1) << 16);
  bool good = parser != nullptr;
  for (int64_t n = 1; good && n > 0;) {
    n = shim_function<int64_t AA_SYSV(int, void*, size_t)>("read")(fd, block.data(), block.size());
    good = n >= 0 && XML_Parse(parser.get(), block.data(), int(n), n == 0) == XML_STATUS_OK;
  }
  shim_function<int AA_SYSV(int)>("close")(fd);
  if (good) std::move(x.fonts.begin(), x.fonts.end(), std::back_inserter(out));
}

// --- The functions ---------------------------------------------------------------------------------

struct Iterator {
  std::vector<NativeFont> fonts;
  size_t index = 0;
};

Iterator* AA_SYSV iterator_open() {
  auto it = std::make_unique<Iterator>();
  with_native_runtime([&](rt::Runtime& rt) { it->fonts = native_system_fonts(rt); });
  if (it->fonts.empty()) {
    read_fonts_xml("/system/etc/fonts.xml", "/system/fonts/", it->fonts);
    read_fonts_xml("/product/etc/fonts_customization.xml", "/product/fonts/", it->fonts);
  }
  return it.release();
}
void AA_SYSV iterator_close(Iterator* it) { delete it; }
NativeFont* AA_SYSV iterator_next(Iterator* it) {
  if (!it) native_fatal(kTag, "nullptr has passed as iterator argument");
  return it->index < it->fonts.size() ? new NativeFont(it->fonts[it->index++]) : nullptr;
}

struct Matcher {
  uint16_t weight = 400;
  bool italic = false;
  std::string locales;
  bool variant = false;  // AFAMILY_VARIANT_*, in a bool as there: ELEGANT (2) is COMPACT (1)
};

Matcher* AA_SYSV matcher_create() { return new Matcher; }
void AA_SYSV matcher_destroy(Matcher* m) { delete m; }
void AA_SYSV matcher_style(Matcher* m, uint16_t weight, bool italic) { m->weight = weight, m->italic = italic; }
void AA_SYSV matcher_locales(Matcher* m, const char* tags) { m->locales = std::string_view(tags); }
void AA_SYSV matcher_variant(Matcher* m, uint32_t variant) { m->variant = variant != 0; }
NativeFont* AA_SYSV matcher_match(const Matcher* m, const char* family, const uint16_t* text, uint32_t length, uint32_t* run_length) {
  FontQuery query;
  query.family = std::string_view(family);
  query.locales = m->locales;
  query.weight = m->weight, query.italic = m->italic;
  query.compact = m->variant;
  query.text = {reinterpret_cast<const char16_t*>(text), length};
  std::optional<NativeFont> font;
  uint32_t end = 0;
  with_native_runtime([&](rt::Runtime& rt) { font = match_native_font(rt, query, end); });
  if (!font) native_fatal(kTag, "no default font");  // a null pointer there: the framework has not started
  if (run_length) *run_length = end;
  return new NativeFont(std::move(*font));
}

const NativeFont& checked(const NativeFont* font, const char* preposition = "as") {
  if (!font) native_fatal(kTag, std::string("nullptr has passed ") + preposition + " font argument");
  return *font;
}
void AA_SYSV font_close(NativeFont* f) { delete f; }
const char* AA_SYSV font_path(const NativeFont* f) { return checked(f).path.c_str(); }
uint16_t AA_SYSV font_weight(const NativeFont* f) { return checked(f).weight; }
bool AA_SYSV font_italic(const NativeFont* f) { return checked(f).italic; }
const char* AA_SYSV font_locale(const NativeFont* f) {
  const auto& locale = checked(f, "to").locale;
  return locale ? locale->c_str() : nullptr;
}
size_t AA_SYSV font_index(const NativeFont* f) { return checked(f, "to").index; }
size_t AA_SYSV font_axis_count(const NativeFont* f) { return checked(f, "to").axes.size(); }
const std::pair<uint32_t, float>& axis_of(const NativeFont* f, uint32_t index) {
  const auto& axes = checked(f, "to").axes;
  if (index >= axes.size()) native_fatal(kTag, "given axis index is out of bounds. (< " + std::to_string(axes.size()));
  return axes[index];
}
uint32_t AA_SYSV font_axis_tag(const NativeFont* f, uint32_t index) { return axis_of(f, index).first; }
float AA_SYSV font_axis_value(const NativeFont* f, uint32_t index) { return axis_of(f, index).second; }

}  // namespace

void* font_symbol(std::string_view name) {
  static const auto* all = new NativeSymbols{
      {"ASystemFontIterator_open", native_address(&iterator_open)},
      {"ASystemFontIterator_close", native_address(&iterator_close)},
      {"ASystemFontIterator_next", native_address(&iterator_next)},
      {"AFontMatcher_create", native_address(&matcher_create)},
      {"AFontMatcher_destroy", native_address(&matcher_destroy)},
      {"AFontMatcher_setStyle", native_address(&matcher_style)},
      {"AFontMatcher_setLocales", native_address(&matcher_locales)},
      {"AFontMatcher_setFamilyVariant", native_address(&matcher_variant)},
      {"AFontMatcher_match", native_address(&matcher_match)},
      {"AFont_close", native_address(&font_close)},
      {"AFont_getFontFilePath", native_address(&font_path)},
      {"AFont_getWeight", native_address(&font_weight)},
      {"AFont_isItalic", native_address(&font_italic)},
      {"AFont_getLocale", native_address(&font_locale)},
      {"AFont_getCollectionIndex", native_address(&font_index)},
      {"AFont_getAxisCount", native_address(&font_axis_count)},
      {"AFont_getAxisTag", native_address(&font_axis_tag)},
      {"AFont_getAxisValue", native_address(&font_axis_value)},
  };
  return native_symbol(*all, name);
}

}  // namespace aa::bridge
