#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

// The PC's keyboard as a hardware keyboard of the device. Android knows such a keyboard by its key character map: what
// each key types, alone and with the modifiers. Here the map comes from the active layout of Windows, as an overlay
// over the image's Generic.kcm, like those of Android's own layouts (packages/InputDevices). Every key then reaches the
// application as a KeyEvent, with its character, held keys and shortcuts included, whatever the layout.
namespace aa::backend {

// Where a key is: its code of set 1 as Windows gives it, with kExtendedKey for those of the E0 prefix.
using ScanCode = uint16_t;
constexpr ScanCode kExtendedKey = 0x100;

// What a key types (ToUnicodeEx): characters, or the accent of a dead key.
struct TypedCharacters {
  std::u16string text;
  bool dead = false;
};
enum TypingModifiers : unsigned { kTypeShift = 1, kTypeCapsLock = 2, kTypeAltGr = 4 };

// The layout asked about: Windows's active one (windows/windowing/frame_window.cpp), or a test's.
struct LayoutSource {
  std::function<uint32_t(ScanCode scan)> virtual_key;  // 0: no such key
  std::function<TypedCharacters(uint32_t virtual_key, ScanCode scan, unsigned modifiers)> typed;
};

struct KeyboardLayout {
  std::map<ScanCode, int32_t> keys;  // KEYCODE_* of the keys that type
  std::string overlay;               // their .kcm
  bool operator==(const KeyboardLayout&) const = default;
};

// A letter or a digit has its own key code wherever the layout puts it; the other keys take the code of what they type,
// else of their place on a US keyboard, else one left over (Android's layouts do the same with `map key`). A key that
// types several characters at once has none: they come as text.
KeyboardLayout read_keyboard_layout(const LayoutSource& source);

// Linux's code of a key (KeyEvent.getScanCode); 0 when it has none.
int32_t linux_scan_code(ScanCode scan);

// A WM_KEYDOWN or WM_KEYUP (or WM_SYSKEY*).
struct KeyMessage {
  uint32_t virtual_key = 0;
  ScanCode scan = 0;
  bool down = false;
  bool repeated = false;  // the key was already down
};
struct KeyStroke {
  int32_t key_code = 0;  // KeyEvent.KEYCODE_*
  int32_t scan_code = 0;
  bool down = false;
  int32_t repeat = 0;
  bool operator==(const KeyStroke&) const = default;
};

// The key messages of a window as Android's keys.
class PcKeyboard {
 public:
  void set_layout(KeyboardLayout layout) { layout_ = std::move(layout); }
  const KeyboardLayout& layout() const { return layout_; }
  // nullopt: not a key of the device. Windows keeps it, and the characters it types, if any, are text.
  std::optional<KeyStroke> translate(const KeyMessage& message);
  // The keys held, released: the window loses the keyboard.
  std::vector<KeyStroke> release_all();

 private:
  KeyboardLayout layout_;
  std::map<ScanCode, KeyStroke> held_;
};

}  // namespace aa::backend
