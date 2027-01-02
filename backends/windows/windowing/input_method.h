#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <imm.h>

// The input methods of Windows (IMM32: Japanese, Chinese, Korean…, the emoji panel), which compose a text before they
// give it: what they tell the window, and where their own windows go.
namespace aa::backend {

// The text being composed: the caret in it and the clause being converted (none: both at 0).
struct Composition {
  std::u16string text;
  int32_t caret = 0, target_start = 0, target_end = 0;
  bool operator==(const Composition&) const = default;
};

// WM_IME_COMPOSITION, whose `changed` is its lParam: the text given for good, then the one being composed (empty: given
// up); nullopt for what it does not change.
struct ImeChange {
  std::optional<std::u16string> result;
  std::optional<Composition> composition;
};
ImeChange read_ime_change(HIMC context, LPARAM changed);

// The caret of the editor, in client pixels: the candidates are shown beside it, without hiding it.
void place_ime(HWND window, const RECT& caret);

// WM_IME_REQUEST, IMR_QUERYCHARPOSITION: where a character of the composed text is, else the caret (client pixels).
bool tell_character_position(HWND window, const RECT& caret, const std::vector<RECT>& composed, IMECHARPOSITION* asked);

}  // namespace aa::backend
