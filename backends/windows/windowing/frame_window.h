#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "framework-bridge/bridge.h"
#include "input/fingers.h"
#include "input/pc_keyboard.h"
#include "windows/windowing/input_method.h"

namespace aa::backend {

// A keyboard layout of Windows, for read_keyboard_layout.
LayoutSource windows_layout(HKL layout);

// The screen of the emulated device in a Win32 window (J8 of ADR-006): the
// frames that the real framework posts (bridge::PostedFrame, RGBA bytes
// premultiplied) shown scaled to the window, aspect ratio kept. The window
// lives on its own thread, with its own message loop; present() may be called
// from any thread. The mouse and the keyboard become the device's input
// (FrameInput), in display pixels and Android key codes.
class FrameWindow {
 public:
  // What the user does, called on the window's thread. Touch actions are
  // MotionEvent's (0 down, 1 up, 2 move, 3 cancel, and those of several fingers with `fingers`); the mouse has
  // MotionEvent.BUTTON_* held; a pinch is a change of scale, 0 at its end; scrolls are in notches
  // (+ right, + up); keys are those of the PC's keyboard (pc_keyboard.h) with META_* states; `layout` is the .kcm
  // overlay of its layout, given by set_input and each time the user chooses another one.
  struct FrameInput {
    std::function<void(int32_t action, float x, float y)> touch;
    std::function<void(Fingers::Event event)> fingers;
    std::function<void(float x, float y, int32_t buttons, int32_t meta_state)> mouse;
    std::function<void()> mouse_leave;
    std::function<void(float x, float y, float scale, int32_t meta_state)> pinch;
    std::function<void(float x, float y, float horizontal, float vertical, int32_t meta_state)> scroll;
    std::function<void(const KeyStroke& key, int32_t meta_state)> key;
    std::function<void(std::u16string text)> text;
    std::function<void(Composition composition)> compose;
    std::function<void(const std::string& overlay)> layout;
    std::function<void(bridge::HostDrag step, float x, float y, bridge::HostClip clip)> drag;  // from another program
  };

  // A window for a display of display_width x display_height pixels, sized to
  // fit the work area of the main monitor.
  FrameWindow(std::u16string title, int32_t display_width, int32_t display_height);
  ~FrameWindow();
  FrameWindow(const FrameWindow&) = delete;
  FrameWindow& operator=(const FrameWindow&) = delete;

  // False when the window could not be created (no desktop).
  bool ok() const { return hwnd_ != nullptr; }
  // Its HWND, for a question Windows asks in front of it (host_hello.h).
  void* handle() const { return hwnd_; }
  // Shows a frame of width x height pixels (rows packed); the last one stays.
  void present(int32_t width, int32_t height, const uint32_t* rgba);
  // Called on the window's thread when the user closes the window; without
  // it, the window is destroyed.
  void set_on_close(std::function<void()> fn);
  // The receivers of the user's input; none by default (input ignored). The
  // left button is a finger, the other ones and the hover are those of a mouse, the wheel scrolls (with Ctrl, and for
  // a touchpad's pinch, it zooms), Escape and the mouse's Back button are BACK; what an
  // input method or another program types is text, and what the input method composes goes to the editor (set_editor).
  void set_input(FrameInput input);
  // The pointer's shape over the image: PointerIcon.TYPE_*. Any thread.
  void set_pointer_icon(int32_t type);
  // The editor of the device that has the keyboard: the input methods of Windows work only for one that takes their
  // composed text, and show their candidates by its caret. Any thread.
  void set_editor(bridge::HostEditor editor);
  // The clipboard of Windows, for the device while this window has the keyboard; `changed` is called on the window's
  // thread when another program changed it meanwhile, and when the window gets the keyboard back.
  bridge::HostClipboard share_clipboard(std::function<void()> changed);

 private:
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
  LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
  void run(std::u16string title);
  void paint();
  // The rectangle of the window where the image is drawn, and the image's size.
  RECT image_rect(int32_t* width, int32_t* height);
  bool handle_mouse(UINT msg, WPARAM wp, LPARAM lp);
  // The fingers of a touchscreen (WM_POINTER*); false for a pen or a mouse, which Windows makes into mouse messages.
  bool handle_pointer(UINT msg, WPARAM wp);
  void enter_mouse();
  void leave_mouse(const FrameInput& in);
  void end_pinch(const FrameInput& in);
  bool show_pointer_icon();
  // A key message before its translation into characters; false when Windows keeps it.
  bool handle_key(const MSG& message);
  void handle_character(wchar_t c);
  // The messages of an input method; false for those that Windows keeps.
  bool handle_ime(UINT msg, WPARAM wp, LPARAM lp, LRESULT* result);
  void follow_editor();
  void place_caret();
  // What is being composed stays in the editor as it is (the user touches elsewhere), or is forgotten.
  void end_composition(bool keep);
  // The caret and the composed characters in client pixels; false when the caret is unknown.
  bool editor_areas(RECT* caret, std::vector<RECT>* composed);
  void release_keys();
  void tell_clipboard();
  // drop_target.h: false over the bands around the image, where the drag is out of the display.
  bool handle_drag(bridge::HostDrag step, POINT at, bridge::HostClip clip);
  void read_layout(HKL layout);
  FrameInput input();

  int32_t display_width_, display_height_;
  std::thread thread_;
  std::mutex lock_;
  std::condition_variable ready_cv_;
  bool ready_ = false;
  HWND hwnd_ = nullptr;
  std::function<void()> on_close_, clipboard_changed_;
  std::atomic<bool> focused_{false};
  // The frame shown, BGRA for GDI.
  int32_t frame_width_ = 0, frame_height_ = 0;
  std::vector<uint32_t> bgra_;
  // Input (window thread only, but the receivers and the layout's overlay): the finger held by the
  // left button and its last point, the keyboard, whether its left Ctrl is the one Windows adds to
  // AltGr, a high surrogate waiting for its pair.
  FrameInput input_;
  bool finger_down_ = false;
  float finger_x_ = 0, finger_y_ = 0;
  Fingers fingers_;
  int32_t mouse_buttons_ = 0;  // held, MotionEvent.BUTTON_*
  bool hovering_ = false, pinching_ = false;
  float drag_x_ = 0, drag_y_ = 0;
  POINT pinch_at_{};
  std::atomic<int32_t> pointer_icon_{1000};  // PointerIcon.TYPE_ARROW
  PcKeyboard keyboard_;
  std::string layout_overlay_;
  bool altgr_control_ = false;
  wchar_t high_surrogate_ = 0;
  // The editor (under the lock), then the one the input method works for (window thread only), whether it has an input
  // context, and the size of the window's caret, which programs such as the emoji panel look for.
  bridge::HostEditor editor_;
  uint32_t editor_turn_ = 0;
  bool ime_enabled_ = true, composing_ = false;
  SIZE caret_{};
};

}  // namespace aa::backend
