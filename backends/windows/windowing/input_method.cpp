#include "windows/windowing/input_method.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace aa::backend {

namespace {

// A string of the composition; nullopt when the input method does not answer.
std::optional<std::u16string> composition_string(HIMC context, DWORD which) {
  const LONG bytes = ImmGetCompositionStringW(context, which, nullptr, 0);
  if (bytes < 0) return std::nullopt;
  std::u16string text(size_t(bytes) / sizeof(char16_t), u'\0');
  if (!text.empty()) ImmGetCompositionStringW(context, which, text.data(), DWORD(bytes));
  return text;
}

}  // namespace

ImeChange read_ime_change(HIMC context, LPARAM changed) {
  ImeChange change;
  if (changed & GCS_RESULTSTR) change.result = composition_string(context, GCS_RESULTSTR);
  if (changed & GCS_COMPSTR) {
    Composition c;
    c.text = composition_string(context, GCS_COMPSTR).value_or(std::u16string());
    const int32_t length = int32_t(c.text.size());
    c.caret = length;
    if (changed & GCS_CURSORPOS) {
      const LONG caret = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
      if (caret >= 0) c.caret = std::min(int32_t(caret & 0xFFFF), length);
    }
    std::vector<BYTE> attributes(c.text.size());  // one for each character
    if (!attributes.empty()) {
      const LONG read = ImmGetCompositionStringW(context, GCS_COMPATTR, attributes.data(), DWORD(attributes.size()));
      attributes.resize(size_t(std::max<LONG>(read, 0)));
    }
    const auto converted = [](BYTE a) { return a == ATTR_TARGET_CONVERTED || a == ATTR_TARGET_NOTCONVERTED; };
    const auto start = std::find_if(attributes.begin(), attributes.end(), converted);
    if (start != attributes.end()) {
      c.target_start = int32_t(start - attributes.begin());
      c.target_end = int32_t(std::find_if_not(start, attributes.end(), converted) - attributes.begin());
    }
    change.composition = std::move(c);
  } else if (!(changed & GCS_RESULTSTR)) {
    change.composition.emplace();  // neither: given up
  }
  return change;
}

void place_ime(HWND window, const RECT& caret) {
  const HIMC context = ImmGetContext(window);
  if (!context) return;
  COMPOSITIONFORM composition{};
  composition.dwStyle = CFS_POINT;
  composition.ptCurrentPos = {caret.left, caret.top};
  ImmSetCompositionWindow(context, &composition);
  CANDIDATEFORM candidates{};
  candidates.dwStyle = CFS_EXCLUDE;
  candidates.ptCurrentPos = {caret.left, caret.bottom};
  candidates.rcArea = caret;
  ImmSetCandidateWindow(context, &candidates);
  ImmReleaseContext(window, context);
}

bool tell_character_position(HWND window, const RECT& caret, const std::vector<RECT>& composed, IMECHARPOSITION* asked) {
  if (!asked || asked->dwSize < sizeof(IMECHARPOSITION)) return false;
  const RECT at = asked->dwCharPos < composed.size() ? composed[asked->dwCharPos] : caret;
  asked->pt = {at.left, at.top};
  ClientToScreen(window, &asked->pt);
  asked->cLineHeight = UINT(std::max<LONG>(at.bottom - at.top, 1));
  GetClientRect(window, &asked->rcDocument);
  MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&asked->rcDocument), 2);
  return true;
}

}  // namespace aa::backend
