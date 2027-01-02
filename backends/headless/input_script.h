#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "framework-bridge/bridge.h"

namespace aa::backend {

// A deterministic input script (J8 of ADR-006, `exec --input`): what a user
// does on the device's screen, sent through the bridge's input dispatcher.
// Steps, separated by ';' or line breaks:
//   after-frames N   wait until N frames were posted in total
//   tap X Y          a touch at (X, Y) display pixels: ACTION_DOWN then ACTION_UP
//   key NAME|CODE    a key pressed then released (KEYCODE_ label, with or
//                    without the prefix, or code)
//   keys [MOD+...]NAME|CODE [MS]
//                    a key of the PC's keyboard (bridge.h, inject_host_key) held MS milliseconds (0 without it) with
//                    the modifiers SHIFT, CTRL, ALT and ALTGR: each one is pressed before it and released after it
//   keyboard FILE    the user chooses another layout of that keyboard: a .kcm overlay (up to the next ';' or line break)
//   copy <chars>     another program of the PC copies this text (UTF-8, up to the next ';' or line break): a script
//                    with this step has a PC's clipboard of its own (share_script_clipboard), never that of Windows
//   copy-file FILE   it copies this file, as Explorer does (up to the next ';' or line break)
//   copy-image FILE  it copies the picture that this PNG file holds
//   drop-file X Y FILE
//                    the user drags this file there from another program of the PC, and drops it
//   wait-copy MS     wait until an application has copied something to the PC since the script's last copy, at most MS
//                    milliseconds (then the script fails)
//   text <chars>     typed text (UTF-8, up to the next ';' or line break)
//   commit <chars>   the PC's input method writes this text (UTF-8, up to the next ';' or line break): bridge.h, commit_text
//   compose [<chars>]
//                    the text it is composing takes the place of the one before (nothing: given up), with the caret at
//                    the '^' (without one, at the end) and the clause being converted between '[' and ']'
//   press X Y MS     a touch held MS milliseconds at (X, Y) (a long press: the shell's
//                    `input swipe X Y X Y MS`)
//   swipe X1 Y1 X2 Y2 [MS]
//                    a finger moved in a straight line in MS milliseconds (300 without it), as
//                    the shell's `input swipe`
//   drag X1 Y1 X2 Y2 [MS]
//                    the same after a long press of a second, as the shell's `input draganddrop`
//   pinch X Y FROM TO [MS]
//                    two fingers around (X, Y), on the same line, FROM then TO pixels apart after MS milliseconds
//                    (300 without it)
//   mouse X Y [BUTTON[+BUTTON...]]
//                    the PC's mouse moves to (X, Y) with the buttons left, right or middle held (none: it hovers): what
//                    changed since the step before is pressed or released there
//   mouse-leave      the mouse leaves the device's screen
//   wheel X Y NOTCHES [HORIZONTAL]
//                    the mouse's wheel turns at (X, Y), up when positive, and sideways, to the right when positive
//   zoom X Y SCALE   the pinch of a touchpad around the mouse at (X, Y), in five moves (the window's Ctrl and wheel)
//   sleep MS         wait MS milliseconds
//   settle MS        wait for the events sent to be finished, then for MS
//                    milliseconds without a new frame (the screen has settled)
//   wait-pixel X Y #RRGGBB MS
//                    wait until the latest frame has that color at (X, Y), at most MS
//                    milliseconds (then the script fails): for a screen whose content comes
//                    after an unknown time, and which never settles (a blinking caret)
//   rotate DEGREES   turns the device to 0, 90, 180 or 270 degrees (as its
//                    sensor would): later taps are in the rotated display's
//                    pixels (at 90 and 270, width and height swap)
//   quit             wait for the events sent to be finished, flush the
//                    standard streams and end the process (code 0)
struct InputStep {
  enum class Kind { kAfterFrames, kTap, kPress, kSwipe, kDrag, kKey, kKeys, kKeyboard, kCopy, kWaitCopy, kDropFile, kText, kCommit, kCompose, kPinch, kMouse, kMouseLeave, kWheel, kZoom, kSleep, kSettle, kWaitPixel, kRotate, kQuit };
  Kind kind = Kind::kQuit;
  uint64_t count = 0;    // after-frames: frames; press, swipe, drag, pinch, keys, sleep, settle, wait-pixel, wait-copy: milliseconds; rotate: Surface.ROTATION_*
  float x = 0, y = 0;    // tap, press, swipe, drag, pinch, mouse, wheel, zoom, drop-file, wait-pixel
  float to_x = 0, to_y = 0;  // swipe, drag; pinch: the distances between the fingers; wheel: horizontal, vertical; zoom: scale
  int32_t buttons = 0;       // mouse: MotionEvent.BUTTON_* held
  uint32_t rgb = 0;      // wait-pixel: 0xRRGGBB
  int32_t key_code = 0;  // key, keys
  std::vector<int32_t> modifiers;  // keys: their key codes
  std::u16string text;   // text, commit, compose, copy
  int32_t caret = 0, target_start = 0, target_end = 0;  // compose
  std::string layout;    // keyboard: the file's contents
  std::vector<bridge::HostClipFile> files;  // copy-file, copy-image, drop-file
  bool operator==(const InputStep&) const = default;
};

// Whether a step of the script needs the PC to have a mouse (bridge::set_host_mouse).
bool uses_mouse(const std::vector<InputStep>& steps);

// The steps of a script for a display of width x height pixels; nullopt with
// the reason (French) in *error when a step is malformed.
std::optional<std::vector<InputStep>> parse_input_script(std::string_view script, int32_t width, int32_t height,
                                                         std::string* error);

struct InputScriptHooks {
  // Waits until `frames` frames were posted in total; false on timeout.
  std::function<bool(uint64_t frames)> wait_for_frames;
  // Waits until no frame was posted for `quiet_ms` milliseconds; false on timeout.
  std::function<bool(uint64_t quiet_ms)> wait_for_quiet_frames;
  // Waits until the latest frame's pixel (x, y) is `rgb` (0xRRGGBB), at most `timeout_ms`
  // milliseconds; false on timeout, *seen then says what the pixel was (French).
  std::function<bool(int32_t x, int32_t y, uint32_t rgb, uint64_t timeout_ms, std::string* seen)> wait_for_pixel;
  // Ends the process with this code (the message, if any, already reported).
  std::function<void(int code)> quit;
  // Reports an error of the script's run (French).
  std::function<void(const std::string& message)> error;
};

// The PC's clipboard of a script's `copy` steps, for the device; `written` gets what the applications copy there.
void share_script_clipboard(std::function<void(const bridge::HostClip& clip)> written);

// Runs the steps on the calling thread; taps, keys and text go to the
// bridge's inject functions.
void run_input_script(const std::vector<InputStep>& steps, const InputScriptHooks& hooks);

}  // namespace aa::backend
