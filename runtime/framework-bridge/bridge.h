#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dex-engine/runtime.h"
#include "framework-bridge/ui_model.h"

namespace aa::vfs {
class Vfs;
}
namespace aa::bionic {
struct Process;
}
namespace aa::res {
class AssetManager;
}

// Native implementation of the Android framework subset supported by the
// prototype. Natives reach the outside world only through `Host`.
namespace aa::bridge {

class Host {
 public:
  virtual ~Host() = default;
  virtual ui::Backend* ui() = 0;  // nullptr in console mode
  virtual const std::string& package_name() const = 0;
  virtual void start_activity(rt::Handle caller, rt::Handle intent) = 0;
  virtual void finish_activity(rt::Handle activity) = 0;
  virtual void content_changed(rt::Handle activity) = 0;
  virtual void title_changed(rt::Handle activity) = 0;
  virtual void post(std::function<void()> task, uint32_t delay_ms) = 0;
  virtual void console(bool is_err, const std::string& utf8) = 0;  // System.out / System.err
  virtual void logcat(char level, const std::string& tag, const std::string& message) = 0;
  virtual rt::Handle application() = 0;
  // Resources of the application (its resources.arsc, device configuration
  // applied); nullptr when the APK has none.
  virtual const res::AssetManager* resources() { return nullptr; }
  // True on the thread that owns the views (Android's main/UI thread).
  virtual bool on_ui_thread() const { return true; }
};

// Host that refuses every interaction; used for static compatibility
// analysis, where natives are registered but never executed.
class NullHost final : public Host {
 public:
  ui::Backend* ui() override { return nullptr; }
  const std::string& package_name() const override { return package_; }
  void start_activity(rt::Handle, rt::Handle) override {}
  void finish_activity(rt::Handle) override {}
  void content_changed(rt::Handle) override {}
  void title_changed(rt::Handle) override {}
  void post(std::function<void()>, uint32_t) override {}
  void console(bool, const std::string&) override {}
  void logcat(char, const std::string&, const std::string&) override {}
  rt::Handle application() override { return rt::kNull; }

 private:
  std::string package_;
};

// --- Native state of framework objects ----------------------------------------

struct Extra {
  enum class Kind { kString, kInt, kLong, kBool, kFloat, kDouble } kind = Kind::kString;
  std::u16string s;
  int64_t i = 0;
  double d = 0;
};
using Extras = std::map<std::u16string, Extra>;

struct ActivityPeer final : rt::NativePeer {
  std::string class_name;  // descriptor
  std::u16string title;
  rt::Handle content_view = rt::kNull;
  rt::Handle intent = rt::kNull;
  bool finishing = false;
  bool super_called = false;
  void trace(std::vector<rt::Handle>& out) const override {
    out.push_back(content_view);
    out.push_back(intent);
  }
};

struct ViewPeer final : rt::NativePeer {
  std::unique_ptr<ui::Node> node;
  rt::Handle click_listener = rt::kNull;
  rt::Handle context = rt::kNull;
  rt::Handle tag = rt::kNull;
  rt::Handle layout_params = rt::kNull;
  void trace(std::vector<rt::Handle>& out) const override;
  void on_collect(const std::function<bool(rt::Handle)>& is_live) override;
};

struct IntentPeer final : rt::NativePeer {
  std::u16string action;
  std::string component;  // class descriptor of the target activity
  Extras extras;
  int32_t flags = 0;
};

struct BundlePeer final : rt::NativePeer {
  Extras values;
};

// Registers java.lang/java.util extras, the android.* subset and the native
// methods of AOSP's libcore (used when a boot class path is loaded).
void install(rt::NativeRegistry& registry, Host& host);

// Values the libcore natives report about the emulated VM (G2).
struct LibcoreConfig {
  std::string boot_class_path;          // "/apex/com.android.art/javalib/core-oj.jar:..."
  std::string class_path;               // application class path
  std::vector<std::string> properties;  // VMRuntime.properties(): "key=value" (-D options)
  std::shared_ptr<vfs::Vfs> vfs;        // file system of the process (ADR-005); /dev only if unset
  // The device's settings (persist.sys.timezone, an id of the tz database, and persist.sys.locale, a
  // language tag). "": unset, as on a device never configured, which is in GMT and in English.
  std::string time_zone, locale;
  // Internet sockets allowed: android.permission.INTERNET, without which
  // Android leaves the process out of the inet group and socket() fails
  // with EACCES for AF_INET and AF_INET6.
  bool internet = true;
  // The application's uid (getuid, Process.myUid, the Binder identity of its code): 10000
  // (u0_a0), or that of the system's shared user its manifest declares (android:sharedUserId
  // android.uid.system: 1000), as PackageManagerService assigns it.
  int32_t uid = 10000;
  // Processes (ADR-011). How to start another process of this application: the executable
  // and the exec options to repeat (start-up path, image, sandbox, host DEX), then the APK.
  std::wstring child_executable;
  std::vector<std::string> child_options;
  std::string child_apk;
  // In a child process: its name (android:process) and the named pipe to its parent.
  std::string process_name;
  std::string binder_pipe;
  // Each android:process of the application is a process of its own (ADR-011); with
  // exec --single-process, they all run in the first one.
  bool processes = false;
  // exec --system-server (ADR-012 M2e): the first process is system_server alone, the
  // application's main process one of the others (started, and restarted, as they are).
  bool system_server = false;
  // This process is system_server alone: none of the application's code runs in it.
  bool is_system_server = false;
};
// A process prepared in advance (ADR-011), as Android's "unspecialized application process"
// (Zygote.usapMain): it has its boot class path, its libcore and what every application uses
// (ZygoteInit.preload), and waits to be told who it is.
// In the first process: starts one, in the background; the first application process asked for
// takes it. libcore_config().child_executable and child_options must be set.
void prepare_process();
// The first process of the device this one belongs to (system_server), itself for that one: what the memory shared by all
// of them, whatever their package, is named after. Known before await_identity.
uint32_t device_process_id();
struct ProcessIdentity {
  std::string name;   // android:process
  std::string apk;    // as `exec` takes it
  int32_t uid = -1;   // -1: the one its manifest gives
};
// In that process: waits for its identity; false when the first process ended without giving one.
bool await_identity(rt::Runtime& rt, ProcessIdentity& identity);
// The uid of one of the system's shared users (Process.*_UID), -1 for any other name.
int32_t shared_user_uid(const std::string& shared_user_id);
LibcoreConfig& libcore_config();
// What native code has here from the device and the application, in an application's process or in that of
// a program it started (elf-exec): its uid, the properties, the network interfaces, the programs it starts
// (posix_spawn), as libcore_config() says.
void attach_device(bionic::Process& p);
void register_libcore_natives(rt::NativeRegistry& registry);
// A function of the platform's native libraries that this bridge provides (libEGL, libGLESv2, most of
// libandroid; the others are runtime/bionic's), null for any other name: bionic::Process::symbols.
void* platform_symbol(std::string_view name);
// Start-up sequence of ART for the boot class path: initialises the classes
// libcore expects to be ready first (java.lang.System before anything that
// reaches dalvik.system.VMRuntime). Call inside a Runtime::Scope.
void start_libcore(rt::Runtime& rt);
// The display, as the host's DisplayService reports it (1080 x 1920 pixels at
// 420 dpi).
constexpr int32_t kDisplayWidth = 1080, kDisplayHeight = 1920, kDisplayDensityDpi = 420;
// The display's rotation (Surface.ROTATION_0 to ROTATION_270), as the host's
// DisplayService sets it (DisplayRotation): at 90 or 270 the logical display is
// kDisplayHeight x kDisplayWidth, and so are the composed frames.
int32_t display_rotation();
int32_t display_width();
int32_t display_height();
// Asks the window manager to rotate the display (the input script's `rotate`,
// like a sensor change): DisplayService picks it up on its own thread.
void request_display_rotation(int32_t rotation);
// A frame of the display: the windows' layers composed as SurfaceFlinger
// does, presented when a buffer is posted (Surface.unlockCanvasAndPost) or a
// transaction changes what shows. width x height pixels, RGBA bytes
// premultiplied (Skia's N32 as Android lays it out), rows packed. A copy, for
// the host to show or record.
struct PostedFrame {
  int32_t layer_id = 0;
  std::string layer_name;
  int64_t frame_number = 0;
  int32_t width = 0, height = 0;
  bool opaque = false;
  std::shared_ptr<const std::vector<uint32_t>> pixels;
};
// Called on the presenting thread for every frame; none by default (the
// frames are then not composed).
void set_frame_listener(std::function<void(const PostedFrame&)> listener);
// Android notifications shown by Windows (host_notifications.cpp): off by default (headless).
void enable_host_notifications(bool on);
// A click on the Windows notification of that key (NotificationRecord key), as the shell reports it.
void simulate_notification_click(const std::string& key);

// --- The host's clipboard --------------------------------------------------------
//
// What is copied on the PC is pasted in the applications, and the reverse: ClipboardService keeps no clip of its own that
// the host's clipboard does not have. Without a HostClipboard (by default), the device has its own clipboard.
struct HostClipFile {
  std::u16string name;
  std::string type;            // its MIME type; empty: that of its name
  std::filesystem::path path;  // empty: `bytes`
  std::vector<uint8_t> bytes;
};
struct HostClip {
  std::u16string text;
  std::u16string html;     // the same with its formatting, or empty
  bool sensitive = false;  // a password: ClipDescription.EXTRA_IS_SENSITIVE
  // Without a text: the files copied on the PC, or a picture (PNG). From an application: a picture, in its own format.
  std::vector<HostClipFile> files;
};
// Called from any thread.
struct HostClipboard {
  std::function<bool()> focused;                        // the window has the keyboard: else no application reads
  std::function<uint32_t()> sequence;                   // never 0, another one after each change
  std::function<std::optional<HostClip>()> read;        // nullopt: another program keeps it
  std::function<uint32_t(const HostClip& clip)> write;  // the sequence after it, 0 when refused
};
void set_host_clipboard(HostClipboard clipboard);
// Another program changed the clipboard, or the window got the keyboard back.
void host_clipboard_changed();
// What the user drags from another program of the PC over the screen: a drag of Android's, which its windows may take (the
// clip as it enters). kLeave: it left the screen, or the user gave up.
enum class HostDrag : int32_t { kEnter = 0, kMove = 1, kDrop = 2, kLeave = 3 };
void host_drag(HostDrag step, float x, float y, HostClip clip = {});

// --- Input from the host (J8 of ADR-006) --------------------------------------
//
// The host's events reach the application's windows as Android's
// InputDispatcher delivers them (input_dispatcher.cpp): the inject functions
// may be called from any host thread and return at once; a dispatcher thread
// routes each event to a window of the window manager's list (kept by the
// host's WindowService) and hands it to that window's InputEventReceiver on
// its Looper. Touches and scrolls go to the topmost touchable window under
// the point, keys and text to the focused window (the topmost focusable one).
// Coordinates are display pixels; each window gets them in its own space.
// Event times come from the common monotonic clock (common/clock.h), the one
// of SystemClock.uptimeMillis.

// MotionEvent.ACTION_* of a touch.
enum class TouchAction : int32_t { kDown = 0, kUp = 1, kMove = 2, kCancel = 3 };
// One finger of a touchscreen (SOURCE_TOUCHSCREEN, TOOL_TYPE_FINGER); the
// events of a gesture keep the time of its ACTION_DOWN.
void inject_touch(TouchAction action, float x, float y);
// The fingers on the touchscreen, all of them, the one that goes down or up included, by ascending id: `action` is
// MotionEvent's (ACTION_POINTER_DOWN and ACTION_POINTER_UP with the index of their finger).
struct TouchPointer {
  int32_t id = 0;
  float x = 0, y = 0;
  bool operator==(const TouchPointer&) const = default;
};
void inject_fingers(int32_t action, std::vector<TouchPointer> fingers);
// The phone's touchscreen (an InputDevice), whose fingers are the left button and those on the PC's.
constexpr int32_t kTouchscreen = 1;
// The PC's mouse (kHostMouse, SOURCE_MOUSE) at a point with MotionEvent.BUTTON_* held: the events of CursorInputMapper,
// hover without a button, else ACTION_DOWN, BUTTON_PRESS, MOVE, BUTTON_RELEASE and UP.
constexpr int32_t kHostMouse = 3;
void inject_mouse(float x, float y, int32_t buttons, int32_t meta_state = 0);
// The mouse left the screen, or something else took its buttons: ACTION_HOVER_EXIT or ACTION_CANCEL.
void inject_mouse_leave();
// The two fingers of a touchpad's pinch around the mouse, as UncapturedGestureConverter sends them (SOURCE_MOUSE,
// CLASSIFICATION_PINCH): the first call starts it, `scale` is the change since the call before. The end lets the mouse
// hover again; any other event of the mouse ends it too.
void inject_pinch(float x, float y, float scale, int32_t meta_state = 0);
void inject_pinch_end();
// The PC has a mouse: an InputDevice (kHostMouse) for the applications. `icon` gets the pointer's shape over the window
// under it, PointerIcon.TYPE_* (InputManagerService.setPointerIcon). Before the framework starts.
void set_host_mouse(std::function<void(int32_t type)> icon);
// A key of the virtual keyboard (device -1): KeyEvent.KEYCODE_*, META_* state,
// repeat count of an auto-repeated ACTION_DOWN.
void inject_key(int32_t key_code, bool down, int32_t meta_state = 0, int32_t repeat = 0);
// The PC's keyboard as a hardware keyboard of the device (kHostKeyboard, an InputDevice): the image's Generic.kcm with
// `overlay`, the .kcm overlay of its layout ("type OVERLAY", KEYCODE_ labels). Given before the runtime starts, the
// device has such a keyboard (Configuration.keyboard); given again when the layout changes, as Android does when the
// user chooses another one.
constexpr int32_t kHostKeyboard = 2;
void set_host_keyboard(std::string overlay);
// A key of it: the same, with Linux's code of the key (KeyEvent.getScanCode).
void inject_host_key(int32_t key_code, int32_t scan_code, bool down, int32_t meta_state, int32_t repeat = 0);
// Typed text (UTF-16), as the key strokes of the virtual keyboard's key
// character map (Virtual.kcm); characters no key types arrive as a KeyEvent
// ACTION_MULTIPLE with KEYCODE_UNKNOWN and the characters, as Android does.
void inject_text(std::u16string text);
// What the PC's input method does (an IME, the emoji panel): a text for good, or the one being composed, which takes the
// place of the one before (empty: given up), with the caret in it and the clause being converted. They go to the editor
// by its input connection, as those of an input method of Android, in the order of the keys. Where no editor takes them,
// a text for good is typed (inject_text).
void commit_text(std::u16string text);
void compose_text(std::u16string text, int32_t caret, int32_t target_start = 0, int32_t target_end = 0);
// The editor they go to, for that input method.
struct HostEditor {
  struct Area {  // display pixels
    float left = 0, top = 0, right = 0, bottom = 0;
  };
  bool active = false;    // there is one
  bool composes = false;  // it takes a text being composed: not a password, nor a number
  uint32_t turn = 0;      // another one when the editor changes, or the application its text: what was composed is over
  std::optional<Area> caret;
  std::vector<Area> composed;  // the characters of the text being composed
};
// `changed` is called from any thread, and must not call the bridge back. Before the framework starts.
void set_host_input_method(std::function<void(const HostEditor& editor)> changed);
// A mouse wheel at (x, y): MotionEvent ACTION_SCROLL (SOURCE_MOUSE) with
// AXIS_HSCROLL (+ right) and AXIS_VSCROLL (+ up), in notches.
void inject_scroll(float x, float y, float horizontal, float vertical, int32_t meta_state = 0);

// An event as the dispatcher delivered it.
struct InputEventInfo {
  enum class Type { kTouch, kKey, kCharacters, kScroll, kMouse, kPinch } type = Type::kKey;
  int32_t action = 0;                                // MotionEvent or KeyEvent action
  float x = 0, y = 0;                                // touch, scroll, mouse: display pixels
  std::vector<TouchPointer> fingers;                 // touch with several fingers, pinch: all of them
  float scale = 0;                                   // pinch: AXIS_GESTURE_PINCH_SCALE_FACTOR
  int32_t buttons = 0, action_button = 0;            // mouse: MotionEvent.BUTTON_* held, pressed or released
  float horizontal = 0, vertical = 0;                // scroll
  int32_t key_code = 0, meta_state = 0, repeat = 0;  // key
  int32_t device_id = -1, scan_code = 0;             // key: its keyboard (KeyCharacterMap.VIRTUAL_KEYBOARD)
  std::u16string characters;                         // ACTION_MULTIPLE
};
// The fate of an event: finished by its window (InputEventReceiver
// .finishInputEvent's `handled`), or dropped, never finished by a window
// (`reason` in French).
struct InputFinished {
  uint32_t seq = 0;  // the connection's sequence number; 0 when dropped before
  bool handled = false;
  bool dropped = false;
  std::string reason;
  std::string window;  // name of the target window, if any
  InputEventInfo event;
};
// Called once per injected event (focus changes are not reported), on the
// window's Looper thread or the dispatcher's; none by default.
void set_input_finished_listener(std::function<void(const InputFinished&)> listener);
// Waits until every injected event is finished or dropped; false on timeout.
bool wait_for_input_idle(int64_t timeout_ms);
// The event in a few French words ("appui 540,127", "appui sur la touche BACK").
std::string describe_input_event(const InputEventInfo& event);
// A PNG read by the decoder of ImageDecoder (framework_images.cpp): width x
// height pixels 0xAARRGGBB, unpremultiplied, rows packed. False when the data
// is not a PNG it reads. For the host: frames written as PNG read back.
struct DecodedPng {
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> pixels;
};
bool decode_png_pixels(const uint8_t* data, size_t size, DecodedPng& out);
// JPEG, BMP, ICO and HEIF (image_codecs.cpp): the first frame, straight 0xAARRGGBB, and the MIME
// type BitmapFactory reports. GIF and WebP work too where Windows has a codec, but the framework
// reads them with Android's own decoders (image_animation.h).
struct DecodedImage {
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> pixels;
  std::string mime;
};
// `bounds_only`: the size and the MIME type, without decoding the pixels.
bool decode_with_platform_codec(const uint8_t* data, size_t size, DecodedImage& out, bool bounds_only = false);
// Whether this Windows has a working decoder for the MIME type (WebP and HEIF are optional
// components: Windows Server lists a WebP decoder that cannot be created).
bool platform_codec_available(const char* mime);
// Why the last decode_with_platform_codec of this thread failed (the WIC step and its HRESULT).
std::string platform_codec_last_error();
// Bitmap.compress's JPEG (quality 0-100, opaque: the pixels composited on black as Skia's encoder
// reads premultiplied colours) and PNG (straight alpha) by the platform's encoders; empty on failure.
enum class EncodedFormat { kJpeg, kPng };
std::vector<uint8_t> encode_with_platform_codec(EncodedFormat format, int32_t quality, uint32_t width, uint32_t height,
                                                const uint32_t* argb);
// Opaque sun.misc.Unsafe offset of an instance field slot (Field.getOffset()).
int64_t unsafe_field_offset(uint32_t slot);

// Helpers shared with the lifecycle module.
ActivityPeer* activity_peer(rt::Runtime& rt, rt::Handle activity);
ViewPeer* view_peer(rt::Runtime& rt, rt::Handle view);
IntentPeer* intent_peer(rt::Runtime& rt, rt::Handle intent);
ui::Node* find_view_by_id(ui::Node* root, int32_t id);

}  // namespace aa::bridge
