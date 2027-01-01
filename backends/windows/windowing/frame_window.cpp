#include "windows/windowing/frame_window.h"

#include <windowsx.h>

#include <algorithm>

#include "common/text.h"
#include "windows/windowing/letterbox.h"
#include "windows/windowing/windows_clipboard.h"

namespace aa::backend {

namespace {

constexpr UINT kFrameMsg = WM_APP + 1;   // a new frame: repaint
constexpr UINT kCloseMsg = WM_APP + 2;   // the owner goes away: destroy the window
constexpr wchar_t kClass[] = L"AnyAndroidScreen";

using SetDpiContextFn = BOOL(WINAPI*)(HANDLE);

void enable_dpi_awareness() {
  static bool done = false;
  if (done) return;
  done = true;
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  auto set_ctx = user32 ? reinterpret_cast<SetDpiContextFn>(
                              reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")))
                        : nullptr;
  if (set_ctx) {
    set_ctx(reinterpret_cast<HANDLE>(-4));  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
  } else {
    SetProcessDPIAware();
  }
}

// The largest w x h rectangle of the frame's aspect ratio within `area`,
// centred.
RECT fit(const RECT& area, int32_t w, int32_t h) {
  Box b = fit_letterbox(Box{area.left, area.top, area.right, area.bottom}, w, h);
  return RECT{b.left, b.top, b.right, b.bottom};
}

Box box_of(const RECT& r) { return Box{r.left, r.top, r.right, r.bottom}; }

// KeyEvent.META_* of the modifiers held and of the locks.
int32_t meta_state(bool altgr_control) {
  auto held = [](int vk) { return (GetKeyState(vk) & 0x8000) != 0; };
  auto locked = [](int vk) { return (GetKeyState(vk) & 1) != 0; };
  int32_t meta = 0;
  if (held(VK_LSHIFT)) meta |= 0x1 | 0x40;                          // META_SHIFT_ON | META_SHIFT_LEFT_ON
  if (held(VK_RSHIFT)) meta |= 0x1 | 0x80;                          // META_SHIFT_RIGHT_ON
  if (held(VK_LCONTROL) && !altgr_control) meta |= 0x1000 | 0x2000;  // META_CTRL_ON | META_CTRL_LEFT_ON
  if (held(VK_RCONTROL)) meta |= 0x1000 | 0x4000;                   // META_CTRL_RIGHT_ON
  if (held(VK_LMENU)) meta |= 0x2 | 0x10;                           // META_ALT_ON | META_ALT_LEFT_ON
  if (held(VK_RMENU)) meta |= 0x2 | 0x20;                           // META_ALT_RIGHT_ON
  if (locked(VK_CAPITAL)) meta |= 0x100000;                         // META_CAPS_LOCK_ON
  if (locked(VK_NUMLOCK)) meta |= 0x200000;                         // META_NUM_LOCK_ON
  if (locked(VK_SCROLL)) meta |= 0x400000;                          // META_SCROLL_LOCK_ON
  return meta;
}

// Windows holds the left Ctrl for AltGr: the same instant, just before the right Alt.
bool is_altgr_control(const MSG& m) {
  if (m.wParam != VK_CONTROL || (HIWORD(m.lParam) & KF_EXTENDED)) return false;
  MSG next;
  return PeekMessageW(&next, m.hwnd, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE) &&
         (next.message == WM_KEYDOWN || next.message == WM_SYSKEYDOWN) && next.wParam == VK_MENU &&
         (HIWORD(next.lParam) & KF_EXTENDED) && next.time == m.time;
}

}  // namespace

FrameWindow::FrameWindow(std::u16string title, int32_t display_width, int32_t display_height)
    : display_width_(display_width), display_height_(display_height) {
  thread_ = std::thread([this, title = std::move(title)] { run(title); });
  std::unique_lock<std::mutex> guard(lock_);
  ready_cv_.wait(guard, [this] { return ready_; });
}

FrameWindow::~FrameWindow() {
  HWND hwnd;
  {
    std::lock_guard<std::mutex> guard(lock_);
    hwnd = hwnd_;
  }
  if (hwnd) PostMessageW(hwnd, kCloseMsg, 0, 0);
  if (thread_.joinable()) thread_.join();
}

void FrameWindow::set_on_close(std::function<void()> fn) {
  std::lock_guard<std::mutex> guard(lock_);
  on_close_ = std::move(fn);
}

void FrameWindow::set_input(FrameInput input) {
  std::string overlay;
  std::function<void(const std::string&)> layout = input.layout;
  {
    std::lock_guard<std::mutex> guard(lock_);
    input_ = std::move(input);
    overlay = layout_overlay_;
  }
  if (layout && !overlay.empty()) layout(overlay);
}

FrameWindow::FrameInput FrameWindow::input() {
  std::lock_guard<std::mutex> guard(lock_);
  return input_;
}

RECT FrameWindow::image_rect(int32_t* width, int32_t* height) {
  RECT client;
  GetClientRect(hwnd_, &client);
  std::lock_guard<std::mutex> guard(lock_);
  *width = frame_width_ > 0 ? frame_width_ : display_width_;
  *height = frame_height_ > 0 ? frame_height_ : display_height_;
  return fit(client, *width, *height);
}

// The left button is a finger on the image (captured while it is down, so
// that a drag out of the window keeps the gesture); the wheel scrolls at the
// pointer. Presses in the bands around the image are ignored.
bool FrameWindow::handle_mouse(UINT msg, WPARAM wp, LPARAM lp) {
  FrameInput in = input();
  int32_t w = 0, h = 0;
  RECT image = image_rect(&w, &h);
  switch (msg) {
    case WM_LBUTTONDOWN: {
      auto p = window_to_image(box_of(image), w, h, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
      if (!p || !in.touch) return true;
      SetCapture(hwnd_);
      finger_down_ = true;
      finger_x_ = p->x;
      finger_y_ = p->y;
      in.touch(0, p->x, p->y);
      return true;
    }
    case WM_MOUSEMOVE: {
      if (!finger_down_ || !in.touch) return true;
      ImagePoint p = window_to_image_clamped(box_of(image), w, h, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
      if (p.x == finger_x_ && p.y == finger_y_) return true;
      finger_x_ = p.x;
      finger_y_ = p.y;
      in.touch(2, p.x, p.y);
      return true;
    }
    case WM_LBUTTONUP: {
      if (!finger_down_) return true;
      ImagePoint p = window_to_image_clamped(box_of(image), w, h, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
      finger_down_ = false;  // before ReleaseCapture's WM_CAPTURECHANGED
      ReleaseCapture();
      if (in.touch) in.touch(1, p.x, p.y);
      return true;
    }
    case WM_CAPTURECHANGED:
      // The capture lost while the button is down: the gesture is cancelled.
      if (finger_down_) {
        finger_down_ = false;
        if (in.touch) in.touch(3, finger_x_, finger_y_);
      }
      return true;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};  // screen coordinates
      ScreenToClient(hwnd_, &pt);
      auto p = window_to_image(box_of(image), w, h, pt.x, pt.y);
      if (!p || !in.scroll) return true;
      float notches = float(GET_WHEEL_DELTA_WPARAM(wp)) / float(WHEEL_DELTA);
      if (msg == WM_MOUSEWHEEL) {
        in.scroll(p->x, p->y, 0.0f, notches);
      } else {
        in.scroll(p->x, p->y, notches, 0.0f);
      }
      return true;
    }
  }
  return false;
}

// The keys of the keyboard, whatever they type: their characters are in the key character map that Android has of it.
bool FrameWindow::handle_key(const MSG& m) {
  const bool down = m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN;
  // Alt+F4 and Alt+Space are the window's.
  if (m.message == WM_SYSKEYDOWN && (HIWORD(m.lParam) & KF_ALTDOWN) && (m.wParam == VK_F4 || m.wParam == VK_SPACE)) return false;
  if (down && is_altgr_control(m)) {
    altgr_control_ = true;
    return true;
  }
  if (!down && altgr_control_ && m.wParam == VK_CONTROL && !(HIWORD(m.lParam) & KF_EXTENDED)) {
    altgr_control_ = false;
    return true;
  }
  KeyMessage key;
  key.virtual_key = UINT(m.wParam);
  key.scan = ScanCode(HIWORD(m.lParam) & 0xFF);
  if (key.scan == 0) key.scan = ScanCode(MapVirtualKeyW(key.virtual_key, MAPVK_VK_TO_VSC));  // sent by a program
  if (HIWORD(m.lParam) & KF_EXTENDED) key.scan |= kExtendedKey;
  key.down = down;
  key.repeated = (HIWORD(m.lParam) & KF_REPEAT) != 0;
  const std::optional<KeyStroke> stroke = keyboard_.translate(key);
  if (!stroke) return false;
  if (FrameInput in = input(); in.key) in.key(*stroke, meta_state(altgr_control_));
  return true;
}

// WM_CHAR: what an input method or another program types.
void FrameWindow::handle_character(wchar_t c) {
  if (c >= 0xD800 && c <= 0xDBFF) {
    high_surrogate_ = c;
    return;
  }
  std::u16string text;
  if (c >= 0xDC00 && c <= 0xDFFF) {
    if (high_surrogate_ != 0) text = {char16_t(high_surrogate_), char16_t(c)};
  } else if (c >= 0x20 && c != 0x7F) {  // control characters come as keys
    text = {char16_t(c)};
  }
  high_surrogate_ = 0;
  if (text.empty()) return;
  if (FrameInput in = input(); in.text) in.text(std::move(text));
}

void FrameWindow::release_keys() {
  altgr_control_ = false;
  FrameInput in = input();
  for (const KeyStroke& key : keyboard_.release_all()) {
    if (in.key) in.key(key, 0);
  }
}

// What the keys of a layout type, without pressing any (ToUnicodeEx, which leaves the keyboard's state alone: 1 << 2).
LayoutSource windows_layout(HKL layout) {
  LayoutSource source;
  source.virtual_key = [layout](ScanCode scan) { return uint32_t(MapVirtualKeyExW(scan, MAPVK_VSC_TO_VK_EX, layout)); };
  source.typed = [layout](uint32_t vk, ScanCode scan, unsigned modifiers) {
    BYTE state[256] = {};
    if (modifiers & kTypeShift) state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
    if (modifiers & kTypeCapsLock) state[VK_CAPITAL] = 1;
    if (modifiers & kTypeAltGr) state[VK_CONTROL] = state[VK_LCONTROL] = state[VK_MENU] = state[VK_RMENU] = 0x80;
    wchar_t typed[8] = {};
    const int n = ToUnicodeEx(vk, scan, state, typed, 8, 1 << 2, layout);
    TypedCharacters t;
    t.dead = n < 0;
    for (int i = 0; i < (n < 0 ? 1 : std::min(n, 8)); i++) t.text.push_back(char16_t(typed[i]));
    return t;
  };
  return source;
}

void FrameWindow::read_layout(HKL layout) {
  keyboard_.set_layout(read_keyboard_layout(windows_layout(layout)));
  std::function<void(const std::string&)> changed;
  {
    std::lock_guard<std::mutex> guard(lock_);
    if (layout_overlay_ == keyboard_.layout().overlay) return;
    layout_overlay_ = keyboard_.layout().overlay;
    changed = input_.layout;
  }
  if (changed) changed(keyboard_.layout().overlay);
}

void FrameWindow::present(int32_t width, int32_t height, const uint32_t* rgba) {
  if (width <= 0 || height <= 0 || !rgba) return;
  size_t count = size_t(width) * size_t(height);
  std::vector<uint32_t> bgra(count);
  for (size_t i = 0; i < count; i++) {
    uint32_t p = rgba[i];  // bytes R, G, B, A: little-endian 0xAABBGGRR
    bgra[i] = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
  }
  HWND hwnd;
  {
    std::lock_guard<std::mutex> guard(lock_);
    frame_width_ = width;
    frame_height_ = height;
    bgra_.swap(bgra);
    hwnd = hwnd_;
  }
  if (hwnd) PostMessageW(hwnd, kFrameMsg, 0, 0);
}

void FrameWindow::run(std::u16string title) {
  enable_dpi_awareness();
  HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof wc;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;  // painted in WM_PAINT, without flicker
  wc.lpszClassName = kClass;
  wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
  RegisterClassExW(&wc);

  // A phone-shaped window: the display scaled to 85 % of the work area's height.
  RECT work{0, 0, 1280, 800};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  int work_h = work.bottom - work.top, work_w = work.right - work.left;
  int client_h = std::max(200, work_h * 85 / 100);
  int client_w = std::max(120, int(int64_t(client_h) * display_width_ / std::max(1, display_height_)));
  if (client_w > work_w) {
    client_w = work_w * 85 / 100;
    client_h = int(int64_t(client_w) * display_height_ / std::max(1, display_width_));
  }
  DWORD style = WS_OVERLAPPEDWINDOW;
  RECT r{0, 0, client_w, client_h};
  AdjustWindowRectEx(&r, style, FALSE, 0);
  int w = r.right - r.left, h = r.bottom - r.top;
  int x = work.left + (work_w - w) / 2, y = work.top + std::max(0, (work_h - h) / 2);
  HWND hwnd = CreateWindowExW(0, kClass, text::u16_to_wide(title).c_str(), style, x, y, w, h, nullptr, nullptr,
                              instance, this);
  read_layout(GetKeyboardLayout(0));
  {
    std::lock_guard<std::mutex> guard(lock_);
    hwnd_ = hwnd;
    ready_ = true;
  }
  ready_cv_.notify_all();
  if (!hwnd) return;
  ShowWindow(hwnd, SW_SHOWNORMAL);
  UpdateWindow(hwnd);
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN || msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP) {
      if (handle_key(msg)) continue;
      TranslateMessage(&msg);
    }
    DispatchMessageW(&msg);
  }
  std::lock_guard<std::mutex> guard(lock_);
  hwnd_ = nullptr;
}

LRESULT CALLBACK FrameWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
  }
  auto* self = reinterpret_cast<FrameWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self && self->hwnd_ == nullptr) self->hwnd_ = hwnd;  // messages before CreateWindowEx returns
  return self ? self->handle(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT FrameWindow::handle(UINT msg, WPARAM wp, LPARAM lp) {
  if (handle_mouse(msg, wp, lp)) return 0;
  switch (msg) {
    case WM_CHAR:
      handle_character(wchar_t(wp));
      return 0;
    case WM_SETFOCUS:
      focused_ = true;
      tell_clipboard();
      break;
    case WM_KILLFOCUS:
      focused_ = false;
      release_keys();
      break;
    case WM_CLIPBOARDUPDATE:
      if (focused_) tell_clipboard();
      return 0;
    case WM_INPUTLANGCHANGE:
      read_layout(reinterpret_cast<HKL>(lp));
      break;
    case kFrameMsg:
      InvalidateRect(hwnd_, nullptr, FALSE);
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_SIZE:
      InvalidateRect(hwnd_, nullptr, FALSE);
      return 0;
    case WM_PAINT:
      paint();
      return 0;
    case WM_DPICHANGED: {
      const RECT* r = reinterpret_cast<const RECT*>(lp);
      SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
    case WM_CLOSE: {
      std::function<void()> on_close;
      {
        std::lock_guard<std::mutex> guard(lock_);
        on_close = on_close_;
      }
      if (on_close) {
        on_close();
        return 0;
      }
      DestroyWindow(hwnd_);
      return 0;
    }
    case kCloseMsg:
      DestroyWindow(hwnd_);
      return 0;
    case WM_DESTROY:
      focused_ = false;
      RemoveClipboardFormatListener(hwnd_);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd_, msg, wp, lp);
}

void FrameWindow::tell_clipboard() {
  std::function<void()> changed;
  {
    std::lock_guard<std::mutex> guard(lock_);
    changed = clipboard_changed_;
  }
  if (changed) changed();
}

bridge::HostClipboard FrameWindow::share_clipboard(std::function<void()> changed) {
  HWND window;
  {
    std::lock_guard<std::mutex> guard(lock_);
    clipboard_changed_ = std::move(changed);
    window = hwnd_;
  }
  AddClipboardFormatListener(window);
  return {[this] { return focused_.load(); }, windows_clipboard_sequence,
          [window] { return read_windows_clipboard(window); },
          [window](const bridge::HostClip& clip) { return write_windows_clipboard(window, clip); }};
}

void FrameWindow::paint() {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(hwnd_, &ps);
  RECT client;
  GetClientRect(hwnd_, &client);
  std::lock_guard<std::mutex> guard(lock_);
  RECT image = fit(client, frame_width_ > 0 ? frame_width_ : display_width_,
                   frame_height_ > 0 ? frame_height_ : display_height_);
  // The bands around the image (letterbox), then the image over the rest.
  HBRUSH band = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
  RECT bands[4] = {{client.left, client.top, client.right, image.top},
                   {client.left, image.bottom, client.right, client.bottom},
                   {client.left, image.top, image.left, image.bottom},
                   {image.right, image.top, client.right, image.bottom}};
  for (const RECT& b : bands) {
    if (b.left < b.right && b.top < b.bottom) FillRect(dc, &b, band);
  }
  if (bgra_.empty()) {
    FillRect(dc, &image, band);
  } else {
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof bmi.bmiHeader;
    bmi.bmiHeader.biWidth = frame_width_;
    bmi.bmiHeader.biHeight = -frame_height_;  // top-down rows
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchDIBits(dc, image.left, image.top, image.right - image.left, image.bottom - image.top, 0, 0, frame_width_,
                  frame_height_, bgra_.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
  }
  EndPaint(hwnd_, &ps);
}

}  // namespace aa::backend
