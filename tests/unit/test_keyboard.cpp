// The PC's keyboard as a hardware keyboard of the device (input/pc_keyboard.h): the .kcm overlay made from a layout,
// read back by libinput's KeyCharacterMap, and the window's key messages as Android keys.
#include <map>
#include <string>
#include <vector>

#include "framework-bridge/input_routing.h"
#include "framework-bridge/key_character_map.h"
#include "input/pc_keyboard.h"
#include "test.h"
#ifdef _WIN32
#include "windows/windowing/frame_window.h"
#endif

using namespace aa;
using backend::KeyMessage;
using backend::KeyStroke;
using bridge::KeyCharacterMap;

namespace {

constexpr int32_t kShift = 0x41, kCaps = 0x100000, kNumLock = 0x200000, kCtrl = 0x3000, kLeftAlt = 0x12, kAltGr = 0x22;

int32_t code(const char* label) { return bridge::key_code_from_label(label).value_or(-1); }

// A key of a layout: what it types alone, with Shift, with Caps Lock and with AltGr; `^` before an accent: a dead key.
struct Key {
  uint32_t virtual_key;
  std::u16string base, shift, caps, altgr;
};

// The French layout of Windows (KBDFR), the keys this test looks at.
const std::map<backend::ScanCode, Key>& french() {
  static const std::map<backend::ScanCode, Key> keys = {
      {0x02, {'1', u"&", u"1", u"1", u""}},   {0x03, {'2', u"é", u"2", u"2", u"^~"}},
      {0x07, {'6', u"-", u"6", u"6", u"|"}},  {0x0B, {'0', u"à", u"0", u"0", u"@"}},
      {0x0C, {0xDB, u")", u"°", u"°", u"]"}}, {0x0D, {0xBB, u"=", u"+", u"+", u"}"}},
      {0x10, {'A', u"a", u"A", u"A", u""}},   {0x12, {'E', u"e", u"E", u"E", u"€"}},
      {0x1A, {0xDD, u"^^", u"^¨", u"^¨", u""}}, {0x1B, {0xBA, u"$", u"£", u"£", u"¤"}},
      {0x1E, {'Q', u"q", u"Q", u"Q", u""}},   {0x27, {'M', u"m", u"M", u"M", u""}},
      {0x28, {0xC0, u"ù", u"%", u"%", u""}},  {0x29, {0xDE, u"²", u"", u"²", u""}},
      {0x2B, {0xDC, u"*", u"µ", u"µ", u""}},  {0x2C, {'W', u"w", u"W", u"W", u""}},
      {0x32, {0xBC, u",", u"?", u"?", u""}},  {0x33, {0xBE, u";", u".", u".", u""}},
      {0x34, {0xBF, u":", u"/", u"/", u""}},  {0x35, {0xDF, u"!", u"§", u"§", u""}},
      {0x56, {0xE2, u"<", u">", u"<", u""}}};
  return keys;
}

backend::LayoutSource source_of(const std::map<backend::ScanCode, Key>& keys) {
  backend::LayoutSource s;
  s.virtual_key = [&keys](backend::ScanCode scan) { return keys.count(scan) ? keys.at(scan).virtual_key : 0u; };
  s.typed = [&keys](uint32_t vk, backend::ScanCode scan, unsigned modifiers) {
    backend::TypedCharacters t;
    if (vk == 0x20) t.text = u" ";
    if (vk == 0x6E) t.text = u".";
    const auto it = keys.find(scan);
    if (it == keys.end()) return t;
    const Key& k = it->second;
    t.text = modifiers == 0 || modifiers == (backend::kTypeShift | backend::kTypeCapsLock) ? k.base
             : modifiers == backend::kTypeShift                                            ? k.shift
             : modifiers == backend::kTypeCapsLock                                         ? k.caps
             : modifiers == backend::kTypeAltGr                                            ? k.altgr
                                                                                           : u"";
    if (t.text.size() == 2 && t.text[0] == u'^') {
      t.dead = true;
      t.text.erase(0, 1);
    }
    return t;
  };
  return s;
}

// Generic.kcm's keys that an overlay replaces or keeps.
constexpr const char* kGeneric = R"(type FULL
key A {
    label: 'A'
    base: 'a'
    shift, capslock: 'A'
    shift+capslock: 'a'
}
key SPACE {
    label: ' '
    base: ' '
    alt, meta: fallback SEARCH
}
key NUMPAD_DOT {
    label: '.'
    base: fallback FORWARD_DEL
    numlock: '.'
}
)";

KeyCharacterMap map_of(const std::string& overlay) {
  std::string error;
  const auto lookup = [](std::string_view label) { return bridge::key_code_from_label(label); };
  auto base = KeyCharacterMap::load_contents("Generic.kcm", kGeneric, KeyCharacterMap::Format::kBase, lookup, &error);
  auto layout = KeyCharacterMap::load_contents("overlay", overlay, KeyCharacterMap::Format::kOverlay, lookup, &error);
  CHECK_EQ(error, std::string());
  base->combine(*layout);
  return *base;
}

}  // namespace

// The codes are those of Android's own keyboard_layout_french.kcm.
TEST(keyboard_layout_gives_each_key_its_android_code) {
  const backend::KeyboardLayout layout = backend::read_keyboard_layout(source_of(french()));
  const std::map<backend::ScanCode, const char*> expected = {
      {0x02, "1"},     {0x03, "2"},         {0x07, "6"},          {0x0B, "0"},           {0x0C, "MINUS"},
      {0x0D, "EQUALS"}, {0x10, "A"},        {0x12, "E"},          {0x1A, "LEFT_BRACKET"}, {0x1B, "RIGHT_BRACKET"},
      {0x1E, "Q"},     {0x27, "M"},         {0x28, "APOSTROPHE"}, {0x29, "GRAVE"},       {0x2B, "BACKSLASH"},
      {0x2C, "W"},     {0x32, "COMMA"},     {0x33, "SEMICOLON"},  {0x34, "PERIOD"},      {0x35, "SLASH"},
      {0x56, "PLUS"}};
  CHECK_EQ(layout.keys.size(), expected.size());
  for (const auto& [scan, label] : expected) CHECK_EQ(layout.keys.at(scan), code(label));
}

TEST(keyboard_layout_types_what_windows_types) {
  const KeyCharacterMap map = map_of(backend::read_keyboard_layout(source_of(french())).overlay);
  CHECK(map.keyboard_type() == KeyCharacterMap::KeyboardType::kFull);
  CHECK_EQ(map.character(code("A"), 0), u'a');
  CHECK_EQ(map.character(code("A"), kShift), u'A');
  CHECK_EQ(map.character(code("A"), kCaps), u'A');
  CHECK_EQ(map.character(code("A"), kShift | kCaps), u'a');
  CHECK_EQ(map.character(code("2"), 0), u'é');
  CHECK_EQ(map.character(code("2"), kShift), u'2');
  CHECK_EQ(map.character(code("2"), kCaps), u'2');
  CHECK_EQ(map.character(code("E"), kAltGr), u'€');
  CHECK_EQ(map.character(code("0"), kAltGr | kNumLock), u'@');
  // Dead keys are combining characters (KeyCharacterMap.COMBINING_ACCENT).
  CHECK_EQ(map.character(code("LEFT_BRACKET"), 0), char16_t(0x0302));
  CHECK_EQ(map.character(code("LEFT_BRACKET"), kShift), char16_t(0x0308));
  CHECK_EQ(map.character(code("2"), kAltGr), char16_t(0x0303));
  // A key that types nothing with these modifiers types nothing, not its plain character.
  CHECK_EQ(map.character(code("GRAVE"), kShift), char16_t(0));
  CHECK_EQ(map.character(code("A"), kAltGr), char16_t(0));
  CHECK_EQ(map.character(code("A"), kLeftAlt), char16_t(0));
  // Shortcuts: no character with Ctrl, the application has the key code.
  CHECK_EQ(map.character(code("A"), kCtrl), char16_t(0));
  CHECK_EQ(map.display_label(code("A")), u'A');
  CHECK_EQ(map.display_label(code("2")), u'É');
  // The keys the layout does not change stay Generic.kcm's, with their fallbacks.
  KeyCharacterMap::FallbackAction action;
  CHECK(map.fallback_action(code("SPACE"), kLeftAlt, &action) && action.key_code == code("SEARCH"));
  CHECK_EQ(map.character(code("NUMPAD_DOT"), kNumLock), u'.');
}

// A Cyrillic letter, a space bar that types an underscore (BÉPO), a decimal comma, a key of two characters (Arabic),
// two keys that type the same symbol.
TEST(keyboard_layout_of_other_alphabets) {
  std::map<backend::ScanCode, Key> keys = {{0x10, {'Q', u"й", u"Й", u"Й", u""}}, {0x30, {'B', u"\u0644\u0627", u"B", u"B", u""}},
                                           {0x2B, {0xDC, u"\\", u"|", u"\\", u""}}, {0x56, {0xE2, u"\\", u"|", u"\\", u""}}};
  backend::LayoutSource source = source_of(keys);
  const auto typed = source.typed;
  source.typed = [typed](uint32_t vk, backend::ScanCode scan, unsigned modifiers) {
    backend::TypedCharacters t = typed(vk, scan, modifiers);
    if (vk == 0x20 && modifiers == backend::kTypeAltGr) t.text = u"_";
    if (vk == 0x6E) t.text = u",";
    return t;
  };
  const backend::KeyboardLayout layout = backend::read_keyboard_layout(source);
  const KeyCharacterMap map = map_of(layout.overlay);
  CHECK_EQ(map.character(code("Q"), 0), u'й');
  CHECK_EQ(map.display_label(code("Q")), u'Й');
  CHECK_EQ(layout.keys.count(0x30), size_t(0));  // its characters come as text
  CHECK_EQ(layout.keys.at(0x2B), code("BACKSLASH"));
  CHECK_EQ(layout.keys.at(0x56), code("PLUS"));
  CHECK_EQ(map.character(code("SPACE"), kAltGr), u'_');
  CHECK_EQ(map.character(code("SPACE"), 0), u' ');
  CHECK_EQ(map.character(code("NUMPAD_DOT"), kNumLock), u',');
}

TEST(keyboard_messages_become_android_keys) {
  backend::PcKeyboard keyboard;
  keyboard.set_layout(backend::read_keyboard_layout(source_of(french())));
  const auto key = [&](uint32_t vk, backend::ScanCode scan, bool down, bool repeated = false) {
    return keyboard.translate(KeyMessage{vk, scan, down, repeated});
  };
  const auto stroke = [](const char* label, int32_t scan, bool down, int32_t repeat = 0) {
    return std::optional<KeyStroke>(KeyStroke{code(label), scan, down, repeat});
  };
  // A key held, as a game sees it: one press, repeats, one release.
  CHECK(key('W', 0x2C, true) == stroke("W", 44, true));
  CHECK(key('W', 0x2C, true, true) == stroke("W", 44, true, 1));
  CHECK(key('W', 0x2C, true, true) == stroke("W", 44, true, 2));
  CHECK(key('W', 0x2C, false) == stroke("W", 44, false));
  // Left and right, main keys and keypad.
  CHECK(key(0x10, 0x2A, true) == stroke("SHIFT_LEFT", 42, true));
  CHECK(key(0x10, 0x36, true) == stroke("SHIFT_RIGHT", 54, true));
  CHECK(key(0x11, 0x11D, true) == stroke("CTRL_RIGHT", 97, true));
  CHECK(key(0x12, 0x138, true) == stroke("ALT_RIGHT", 100, true));
  CHECK(key(0x0D, 0x1C, true) == stroke("ENTER", 28, true));
  CHECK(key(0x0D, 0x11C, true) == stroke("NUMPAD_ENTER", 96, true));
  CHECK(key(0x67, 0x47, true) == stroke("NUMPAD_7", 71, true));
  CHECK(key(0x24, 0x147, true) == stroke("MOVE_HOME", 102, true));
  CHECK(key(0x74, 0x3F, true) == stroke("F5", 63, true));
  CHECK(key(0x1B, 0x01, true) == stroke("BACK", 1, true));
  // The window loses the keyboard: everything held is released, and only once.
  const std::vector<KeyStroke> released = keyboard.release_all();
  CHECK_EQ(released.size(), size_t(10));
  for (const KeyStroke& k : released) CHECK(!k.down);
  CHECK(!key(0x1B, 0x01, false).has_value());
  // The layout changes while a key is held: its release is that of the key pressed.
  CHECK(key('A', 0x10, true) == stroke("A", 16, true));
  const std::map<backend::ScanCode, Key> us = {{0x10, {'Q', u"q", u"Q", u"Q", u""}}};
  keyboard.set_layout(backend::read_keyboard_layout(source_of(us)));
  CHECK(key('A', 0x10, false) == stroke("A", 16, false));
  CHECK(key('Q', 0x10, true) == stroke("Q", 16, true));
  // Text of an input method or of a program, the Windows keys and the volume: not keys of the device.
  CHECK(!key(0xE5, 0x1E, true).has_value());
  CHECK(!key(0xE7, 0x1E, true).has_value());
  CHECK(!key(0x5B, 0x15B, true).has_value());
  CHECK(!key(0xAF, 0x130, true).has_value());
}

#ifdef _WIN32
// The layout of this PC: a letter key types the letter that Windows finds on it.
TEST(keyboard_reads_the_active_layout_of_windows) {
  const HKL active = GetKeyboardLayout(0);
  const backend::LayoutSource source = backend::windows_layout(active);
  const backend::KeyboardLayout layout = backend::read_keyboard_layout(source);
  CHECK(layout.keys.size() >= 40u);
  const KeyCharacterMap map = map_of(layout.overlay);
  int letters = 0;
  for (const auto& [scan, key_code] : layout.keys) {
    if (key_code < code("A") || key_code > code("Z")) continue;
    const uint32_t vk = source.virtual_key(scan);
    const char16_t typed = map.character(key_code, 0), capital = map.character(key_code, kShift);
    if (typed == 0 || typed >= 0x0300) continue;
    CHECK_EQ(uint32_t(VkKeyScanExW(wchar_t(typed), active)), vk);
    if (capital != 0 && capital != typed) CHECK_EQ(uint32_t(VkKeyScanExW(wchar_t(capital), active)), vk | 0x100u);
    letters++;
  }
  CHECK(letters > 0 || map.character(code("A"), 0) >= 0x0300);
}
#endif
