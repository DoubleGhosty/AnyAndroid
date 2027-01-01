#include "input/pc_keyboard.h"

#include <algorithm>
#include <cstdio>
#include <set>

#include "framework-bridge/input_routing.h"

namespace aa::backend {

namespace {

// KeyEvent.KEYCODE_* of the keys that type.
constexpr int32_t kKey0 = 7, kKeyA = 29, kKeySpace = 62, kKeyNumpadDot = 158;

// The keys of a US keyboard that are neither letters nor digits, in the order of their scan codes, with what they type;
// then the keys it does not have: next to the left Shift (ISO), and the two of Japanese and Brazilian keyboards.
struct Place {
  ScanCode scan;
  int32_t key_code;
  char16_t character;
};
constexpr Place kPlaces[] = {
    {0x0C, 69, u'-'},   // MINUS
    {0x0D, 70, u'='},   // EQUALS
    {0x1A, 71, u'['},   // LEFT_BRACKET
    {0x1B, 72, u']'},   // RIGHT_BRACKET
    {0x27, 74, u';'},   // SEMICOLON
    {0x28, 75, u'\''},  // APOSTROPHE
    {0x29, 68, u'`'},   // GRAVE
    {0x2B, 73, u'\\'},  // BACKSLASH
    {0x33, 55, u','},   // COMMA
    {0x34, 56, u'.'},   // PERIOD
    {0x35, 76, u'/'},   // SLASH
    {0x56, 81, 0},      // PLUS, as in Android's ISO layouts
    {0x73, 217, 0},     // RO
    {0x7D, 216, 0},     // YEN
};

bool types(ScanCode scan) {
  return (scan >= 0x02 && scan <= 0x0D) || (scan >= 0x10 && scan <= 0x1B) || (scan >= 0x1E && scan <= 0x29) ||
         (scan >= 0x2B && scan <= 0x35) || scan == 0x56 || scan == 0x73 || scan == 0x7D;
}

// A dead key is written as its combining character (KeyCharacterMap.sCombiningToAccent); 0 for an accent Android does
// not have.
char16_t combining(char16_t accent) {
  switch (accent) {
    case u'`': return 0x0300;
    case 0x00B4: case u'\'': case 0x0384: return 0x0301;
    case u'^': return 0x0302;
    case u'~': return 0x0303;
    case 0x00AF: return 0x0304;
    case 0x02D8: return 0x0306;
    case 0x02D9: return 0x0307;
    case 0x00A8: case u'"': return 0x0308;
    case 0x02DA: case 0x00B0: return 0x030A;
    case 0x02DD: return 0x030B;
    case 0x02C7: return 0x030C;
    case 0x00B8: return 0x0327;
    case 0x02DB: return 0x0328;
    default: return accent >= 0x0300 && accent <= 0x036F ? accent : char16_t(0);
  }
}

char16_t character_of(const TypedCharacters& t) {
  if (t.text.size() != 1) return 0;
  const char16_t c = t.text[0];
  if (t.dead) return combining(c);
  return c >= 0x20 && c != 0x7F && !(c >= 0xD800 && c <= 0xDFFF) ? c : char16_t(0);
}

std::string literal(char16_t c) {
  if (c == 0) return "none";
  char out[16];
  std::snprintf(out, sizeof out, "'\\u%04x'", unsigned(c));
  return out;
}

// A key's label is its capital: of the letters below, which are those of the layouts' alphabets, by their distance.
char16_t capital(char16_t c) {
  const bool latin = (c >= u'a' && c <= u'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7);
  const bool greek = c >= 0x03B1 && c <= 0x03C9 && c != 0x03C2;
  const bool cyrillic = c >= 0x0430 && c <= 0x044F;
  if (latin || greek || cyrillic) return char16_t(c - 0x20);
  return c >= 0x0450 && c <= 0x045F ? char16_t(c - 0x50) : c;
}

// The lines of a key, the less specific first: KeyCharacterMap tries the last ones first.
struct Line {
  const char* name;
  unsigned modifiers;
};
constexpr Line kPlain[] = {{"base", 0}, {"shift", kTypeShift}, {"capslock", kTypeCapsLock},
                           {"shift+capslock", kTypeShift | kTypeCapsLock}};
constexpr Line kAltGr[] = {{"ralt", kTypeAltGr}, {"shift+ralt", kTypeShift | kTypeAltGr},
                           {"capslock+ralt", kTypeCapsLock | kTypeAltGr},
                           {"shift+capslock+ralt", kTypeShift | kTypeCapsLock | kTypeAltGr}};

}  // namespace

KeyboardLayout read_keyboard_layout(const LayoutSource& source) {
  struct Key {
    uint32_t virtual_key = 0;
    char16_t base = 0;
    int32_t code = 0;
  };
  std::map<ScanCode, Key> keys;
  std::set<int32_t> taken;
  const auto take = [&](Key& k, int32_t code) {
    if (k.code == 0 && taken.insert(code).second) k.code = code;
  };
  for (ScanCode scan = 0; scan < 0x80; scan++) {
    if (!types(scan)) continue;
    Key k;
    k.virtual_key = source.virtual_key(scan);
    if (k.virtual_key == 0) continue;
    const TypedCharacters base = source.typed(k.virtual_key, scan, 0);
    if (base.text.size() > 1 || source.typed(k.virtual_key, scan, kTypeShift).text.size() > 1) continue;
    k.base = base.dead ? char16_t(0) : character_of(base);
    if (k.virtual_key >= 'A' && k.virtual_key <= 'Z') take(k, kKeyA + int32_t(k.virtual_key - 'A'));
    if (k.virtual_key >= '0' && k.virtual_key <= '9') take(k, kKey0 + int32_t(k.virtual_key - '0'));
    keys.emplace(scan, k);
  }
  for (auto& [scan, k] : keys) {
    for (const Place& p : kPlaces) {
      if (p.character != 0 && p.character == k.base) take(k, p.key_code);
    }
  }
  for (auto& [scan, k] : keys) {
    for (const Place& p : kPlaces) {
      if (p.scan == scan) take(k, p.key_code);
    }
  }
  for (auto& [scan, k] : keys) {
    for (const Place& p : kPlaces) take(k, p.key_code);
  }

  KeyboardLayout out;
  out.overlay = "type OVERLAY\n";
  const auto lines = [&](const Key& k, ScanCode scan, const auto& which) {
    std::string text;
    bool any = false;
    for (const Line& line : which) {
      const char16_t c = character_of(source.typed(k.virtual_key, scan, line.modifiers));
      any = any || c != 0;
      text += std::string("    ") + line.name + ": " + literal(c) + "\n";
    }
    return any ? text : std::string();
  };
  for (const auto& [scan, k] : keys) {
    if (k.code == 0) continue;
    const std::string plain = lines(k, scan, kPlain), altgr = lines(k, scan, kAltGr);
    if (plain.empty() && altgr.empty()) continue;
    out.keys.emplace(scan, k.code);
    out.overlay += "key " + bridge::key_code_label(k.code) + " {\n";
    const TypedCharacters base = source.typed(k.virtual_key, scan, 0);
    if (base.text.size() == 1) out.overlay += "    label: " + literal(capital(base.text[0])) + "\n";
    out.overlay += plain + altgr + "}\n";
  }
  // The space bar keeps Generic.kcm's, unless the layout types something else with it; the decimal key of the keypad
  // types a comma in many layouts.
  constexpr ScanCode kSpace = 0x39, kDecimal = 0x53;
  constexpr uint32_t kVkSpace = 0x20, kVkDecimal = 0x6E;
  const Key space{kVkSpace, u' ', kKeySpace};
  const std::string altgr = lines(space, kSpace, kAltGr), plain = lines(space, kSpace, kPlain);
  const auto other = [&](unsigned modifiers) {
    const char16_t c = character_of(source.typed(kVkSpace, kSpace, modifiers));
    return c != 0 && c != u' ';
  };
  if (other(kTypeShift) || other(kTypeAltGr) || other(kTypeShift | kTypeAltGr)) {
    out.overlay += "key SPACE {\n    label: ' '\n" + plain + altgr + "}\n";
  }
  const char16_t decimal = character_of(source.typed(kVkDecimal, kDecimal, 0));
  if (decimal != 0 && decimal != u'.') {
    out.overlay += "key " + bridge::key_code_label(kKeyNumpadDot) + " {\n    label: " + literal(decimal) +
                   "\n    base: fallback FORWARD_DEL\n    numlock: " + literal(decimal) + "\n}\n";
  }
  return out;
}

int32_t linux_scan_code(ScanCode scan) {
  // Set 1 is the numbering of Linux's first codes (input-event-codes.h); the E0 keys have their own.
  if (scan <= 0x53 || (scan >= 0x56 && scan <= 0x58)) return scan;
  static const std::map<ScanCode, int32_t> others = {
      {0x73, 89},   {0x7D, 124},                                             // RO, YEN
      {0x11C, 96},  {0x11D, 97},  {0x135, 98},                               // keypad Enter, right Ctrl, keypad /
      {0x137, 99},  {0x138, 100}, {0x145, 69},                               // SysRq, right Alt, NumLock
      {0x146, 119}, {0x147, 102}, {0x148, 103}, {0x149, 104}, {0x14B, 105},  // Break, Home, Up, Page up, Left
      {0x14D, 106}, {0x14F, 107}, {0x150, 108}, {0x151, 109}, {0x152, 110},  // Right, End, Down, Page down, Insert
      {0x153, 111}, {0x15B, 125}, {0x15C, 126}, {0x15D, 127},                // Delete, Windows keys, Menu
      {0x169, 159}, {0x16A, 158}};                                           // browser forward, back
  const auto it = others.find(scan);
  return it == others.end() ? 0 : it->second;
}

namespace {

// The keys that type nothing, or the same in every layout, by virtual key; 0 for the others.
int32_t fixed_key(uint32_t vk, ScanCode scan) {
  const bool extended = (scan & kExtendedKey) != 0;
  if (vk >= 0x60 && vk <= 0x69) return 144 + int32_t(vk - 0x60);  // VK_NUMPAD0-9: NUMPAD_0-9
  if (vk >= 0x70 && vk <= 0x7B) return 131 + int32_t(vk - 0x70);  // VK_F1-F12: F1-F12
  switch (vk) {
    case 0x08: return 67;                      // VK_BACK: DEL
    case 0x09: return 61;                      // TAB
    case 0x0D: return extended ? 160 : 66;     // VK_RETURN: NUMPAD_ENTER, ENTER
    case 0x10: return scan == 0x36 ? 60 : 59;  // VK_SHIFT: SHIFT_RIGHT, SHIFT_LEFT
    case 0x11: return extended ? 114 : 113;    // VK_CONTROL: CTRL_RIGHT, CTRL_LEFT
    case 0x12: return extended ? 58 : 57;      // VK_MENU: ALT_RIGHT, ALT_LEFT
    case 0x13: return 121;                     // VK_PAUSE: BREAK
    case 0x14: return 115;                     // VK_CAPITAL: CAPS_LOCK
    case 0x1B: return 4;                       // VK_ESCAPE: BACK, the gesture a PC lacks
    case 0x20: return kKeySpace;
    case 0x21: return 92;                      // VK_PRIOR: PAGE_UP
    case 0x22: return 93;                      // VK_NEXT: PAGE_DOWN
    case 0x23: return 123;                     // VK_END: MOVE_END
    case 0x24: return 122;                     // VK_HOME: MOVE_HOME
    case 0x25: return 21;                      // VK_LEFT: DPAD_LEFT
    case 0x26: return 19;                      // VK_UP: DPAD_UP
    case 0x27: return 22;                      // VK_RIGHT: DPAD_RIGHT
    case 0x28: return 20;                      // VK_DOWN: DPAD_DOWN
    case 0x2C: return 120;                     // VK_SNAPSHOT: SYSRQ
    case 0x2D: return 124;                     // INSERT
    case 0x2E: return 112;                     // VK_DELETE: FORWARD_DEL
    case 0x5D: return 82;                      // VK_APPS: MENU
    case 0x6A: return 155;                     // NUMPAD_MULTIPLY
    case 0x6B: return 157;                     // NUMPAD_ADD
    case 0x6C: return 159;                     // VK_SEPARATOR: NUMPAD_COMMA
    case 0x6D: return 156;                     // NUMPAD_SUBTRACT
    case 0x6E: return kKeyNumpadDot;           // VK_DECIMAL
    case 0x6F: return 154;                     // NUMPAD_DIVIDE
    case 0x90: return 143;                     // NUM_LOCK
    case 0x91: return 116;                     // SCROLL_LOCK
    case 0xA6: return 4;                       // VK_BROWSER_BACK: BACK
    case 0xA7: return 125;                     // VK_BROWSER_FORWARD: FORWARD
    default: return 0;                         // the media keys are for whoever plays on the PC
  }
}

}  // namespace

std::optional<KeyStroke> PcKeyboard::translate(const KeyMessage& m) {
  // An input method took the key, or a program sends a character: text comes by WM_CHAR.
  constexpr uint32_t kProcessKey = 0xE5, kPacket = 0xE7;
  if (m.virtual_key == kProcessKey || m.virtual_key == kPacket) return std::nullopt;
  const auto held = held_.find(m.scan);
  if (!m.down) {
    if (held == held_.end()) return std::nullopt;
    KeyStroke up = held->second;
    held_.erase(held);
    up.down = false;
    up.repeat = 0;
    return up;
  }
  if (m.repeated && held != held_.end()) {
    ++held->second.repeat;
    return held->second;
  }
  KeyStroke s;
  s.key_code = fixed_key(m.virtual_key, m.scan);
  if (s.key_code == 0) {
    const auto typing = layout_.keys.find(m.scan);
    if (typing == layout_.keys.end()) return std::nullopt;
    s.key_code = typing->second;
  }
  s.scan_code = linux_scan_code(m.scan);
  s.down = true;
  held_.insert_or_assign(m.scan, s);
  return s;
}

std::vector<KeyStroke> PcKeyboard::release_all() {
  std::vector<KeyStroke> out;
  for (auto& [scan, s] : held_) {
    s.down = false;
    s.repeat = 0;
    out.push_back(s);
  }
  held_.clear();
  return out;
}

}  // namespace aa::backend
