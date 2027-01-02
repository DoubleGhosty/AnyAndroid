#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "dex-engine/runtime.h"
#include "framework-bridge/bridge.h"
#include "text/font_collection.h"
#include "text/layout.h"
#include "vfs/vfs.h"

namespace aa::res {
struct ResConfig;
}

namespace aa::bridge::sensors {
struct Limits;  // host_sensors.h
}

namespace aa::bridge {

struct HardwareBuffer;  // hardware_buffer.h

template <typename P>
P& peer_or_throw(rt::Runtime& rt, rt::Handle h, const char* what) {
  rt::Object& o = rt.nonnull(h, what);
  auto* p = dynamic_cast<P*>(o.peer.get());
  if (!p) {
    rt.throw_new("Ljava/lang/IllegalStateException;",
                 "[AnyAndroid] état natif absent pour " + o.klass->java_name() + " (constructeur non appelé ?)");
  }
  return *p;
}

struct BoxPeer final : rt::NativePeer {
  char type = 'I';  // primitive descriptor
  uint64_t bits = 0;
};

rt::Handle box(rt::Runtime& rt, char type, uint64_t bits);
// Reads a boxed number/char/boolean as int64 / double (for String.format).
bool unbox(rt::Runtime& rt, rt::Handle h, char& type, uint64_t& bits);
std::u16string java_format(rt::Runtime& rt, const std::u16string& fmt, rt::Handle args_array);
bool java_equals(rt::Runtime& rt, rt::Handle a, rt::Handle b);

void register_java_lang(rt::NativeRegistry& r, Host& host);
void register_java_util(rt::NativeRegistry& r, Host& host);
void register_java_reflect(rt::NativeRegistry& r, Host& host);
void register_android_app(rt::NativeRegistry& r, Host& host);
void register_android_widget(rt::NativeRegistry& r, Host& host);
void register_android_res(rt::NativeRegistry& r, Host& host);
void register_libcore_charsets(rt::NativeRegistry& r);
void register_libcore_files(rt::NativeRegistry& r);
void register_framework_natives(rt::NativeRegistry& r);
// aa.host.webkit.WebViewHost over WebView2 (android_webkit.cpp, ADR-010).
void register_android_webkit(rt::NativeRegistry& r);
// A CanvasProperty (framework_vector_drawable.cpp): its float, false if it holds none; its Paint's
// native handle, 0 if none.
bool canvas_property_float(int64_t handle, float& out);
int64_t canvas_property_paint(int64_t handle);
// The environment of the emulated Android process (Os.getenv, System.getenv; libcore_natives.cpp).
std::vector<std::pair<std::string, std::string>> process_environment();
// EGLImpl without an OpenGL driver (framework_egl.cpp).
void register_framework_egl(rt::NativeRegistry& r);
void register_framework_gles(rt::NativeRegistry& r);  // framework_gles.cpp (ADR-014)
void register_framework_gles30(rt::NativeRegistry& r);
void register_framework_glutils(rt::NativeRegistry& r);
void register_framework_gles_others(rt::NativeRegistry& r);
void register_framework_graphics(rt::NativeRegistry& r);
// Processes of the application (process_ipc.cpp, ADR-011).
void register_process_natives(rt::NativeRegistry& r);
// Paint (framework_paint.cpp), registered by register_framework_graphics.
void register_framework_paint(rt::NativeRegistry& r);
// Path (framework_path.cpp), registered by register_framework_graphics.
void register_framework_path(rt::NativeRegistry& r);
// The verbs (SkPath::Verb), point coordinates and conic weights of a Path
// (unit tests).
void path_contents(rt::Runtime& rt, int64_t handle, std::vector<uint8_t>& verbs, std::vector<float>& coords,
                   std::vector<float>& weights);
// The same, with the fill type (Path.FillType's native values, in
// SkPathFillType's order), read under one lock for drawing.
struct PathSnapshot {
  std::vector<uint8_t> verbs;
  std::vector<float> coords, weights;
  int32_t fill_type = 0;
};
PathSnapshot path_snapshot(rt::Runtime& rt, int64_t handle);
// An SVG path string as HWUI's PathParser keeps it (framework_path.cpp), shared
// with VectorDrawable: verb letters, the float count of each, the floats.
struct SvgPathData {
  std::vector<char> verbs;
  std::vector<size_t> sizes;
  std::vector<float> points;
  bool operator==(const SvgPathData&) const = default;
};
// Parses s[0, length) as PathParser::getPathDataFromAsciiString; on failure,
// false and HWUI's message.
bool parse_svg_path(const std::string& s, size_t length, SvgPathData& out, std::string& error);
// The contents of a PathParser.PathData handle (IllegalStateException if invalid).
SvgPathData svg_path_data(rt::Runtime& rt, int64_t handle);
// VectorDrawableUtils::verbsToPath: the path an SVG path data draws (empty if too big).
PathSnapshot svg_path_snapshot(const SvgPathData& data);
// Matrix (framework_matrix.cpp), registered by register_framework_graphics.
void register_framework_matrix(rt::NativeRegistry& r);
// PdfEditor (framework_pdf.cpp).
void register_framework_pdf(rt::NativeRegistry& r);
// SkMatrix (framework_matrix.cpp), shared with Canvas's current matrix.
namespace skmatrix {
using Values = std::array<float, 9>;  // Matrix.getValues's order
Values identity();
void pre_translate(Values& m, float dx, float dy);
void pre_scale(Values& m, float sx, float sy);
void pre_rotate(Values& m, float degrees);
void pre_skew(Values& m, float kx, float ky);
// SkMatrix::preRotate and preScale about a pivot.
void pre_rotate(Values& m, float degrees, float px, float py);
void pre_scale(Values& m, float sx, float sy, float px, float py);
void pre_concat(Values& m, const Values& other);
bool invert(const Values& m, Values& out);
bool is_scale_translate(const Values& m);
// Maps {left, top, right, bottom} in place, sorted; true when the result is
// exactly the mapped rectangle.
bool map_rect(const Values& m, std::array<float, 4>& rect);
// A Matrix handle's values, and their replacement (IllegalStateException if invalid).
Values of(rt::Runtime& rt, int64_t handle);
void assign(rt::Runtime& rt, int64_t handle, const Values& values);
}  // namespace skmatrix
// Images: ImageDecoder, Bitmap, NinePatch (framework_images.cpp), registered by register_framework_graphics.
void register_framework_images(rt::NativeRegistry& r);
// The divisions and colours of a NinePatch chunk handle (Res_png_9patch),
// IllegalStateException if invalid.
struct NinePatchDivs {
  std::vector<int32_t> x_divs, y_divs;
  std::vector<uint32_t> colors;
};
NinePatchDivs nine_patch_divs(rt::Runtime& rt, int64_t chunk);
// Pixels of a Bitmap or of a window buffer, shared with the canvases that
// draw into them: Skia's N32 layout (RGBA bytes, as Android), rows packed.
struct PixelBuffer {
  std::vector<uint32_t> data;
};
// Buffers for images that follow each other (a window's, the display's): one that nobody else holds
// any more is given again, instead of 8 MiB mapped and zeroed anew for every image of 1080x1920.
// For one thread at a time; `data` holds an older image.
class PixelBufferPool {
 public:
  std::shared_ptr<PixelBuffer> take(size_t pixels);

 private:
  std::vector<std::shared_ptr<PixelBuffer>> buffers_;
};
// A drawing target: width x height pixels, premultiplied unless said
// otherwise, opaque when its format has no alpha (SkImageInfo::isOpaque).
struct PixelTarget {
  std::shared_ptr<PixelBuffer> pixels;
  int32_t width = 0, height = 0;
  bool opaque = false, premultiplied = true;
  std::shared_ptr<void> owner;  // the Bitmap, when there is one
};
// The pixels of a Bitmap handle (IllegalStateException if invalid).
PixelTarget bitmap_pixels(rt::Runtime& rt, int64_t handle);
// Shader, ColorFilter, MaskFilter and PathEffect (framework_effects.cpp),
// registered by register_framework_graphics.
void register_framework_effects(rt::NativeRegistry& r);
// Canvas state (framework_canvas.cpp), registered by register_framework_graphics.
void register_framework_canvas(rt::NativeRegistry& r);
// Points a Java Canvas at a window buffer (none: no pixels), clipped to
// dirty (left, top, right, bottom) when given, as Surface's nativeLockCanvas
// sets an SkBitmap on the native canvas.
void canvas_target_surface(rt::Runtime& rt, rt::Handle canvas, const PixelTarget& target, const int32_t* dirty);
// Region and RegionIterator (framework_region.cpp), registered by register_framework_graphics.
void register_framework_region(rt::NativeRegistry& r);
// The rectangles of a Region handle (left, top, right, bottom), top to bottom
// and left to right (IllegalStateException if invalid).
std::vector<std::array<int32_t, 4>> region_rects(rt::Runtime& rt, int64_t handle);
// The transfer parameters (a, b, c, d, e, f, g) and RGB to XYZ (D50) matrix,
// in Java's order, of a ColorSpace.Rgb native handle; false if invalid.
bool color_space_params(int64_t handle, std::array<float, 7>& transfer, std::array<float, 9>& to_xyz);
// VectorDrawable and VirtualRefBasePtr (framework_vector_drawable.cpp), registered by register_framework_graphics.
void register_framework_vector_drawable(rt::NativeRegistry& r);
// AnimatedVectorDrawable's animator sets, for the unit tests: animators, their total durations
// and key frame counts, infinite repetition, the target tree (0 if none).
struct AnimatorSetInfo {
  size_t animators = 0;
  bool infinite = false;
  int64_t tree = 0;
  std::vector<int64_t> total_durations;
  std::vector<size_t> data_sizes;
};
std::optional<AnimatorSetInfo> animator_set_info(int64_t handle);
bool vector_drawable_tree_alive(int64_t handle);
// SurfaceControl, its Transaction and Surface (framework_surface.cpp), registered by register_framework_graphics.
void register_framework_surface(rt::NativeRegistry& r);
// The display composed across processes (ADR-012 M2a): a child sends its layers' messages to the
// first process (process_ipc.cpp), which hands them to the compositor (framework_surface.cpp).
bool surface_send_to_parent(const std::string& payload);
void surface_message(uint32_t from, const std::string& payload);
void surface_child_died(uint32_t pid);
// How long a layer without a SurfaceControl left is kept (2 s), for the unit tests.
void keep_unheld_layers_for(int64_t nanos);
// Input across processes (ADR-012 M2b): the messages of the dispatcher of the first process and of
// a child's receivers (input_dispatcher.cpp), over their link (process_ipc.cpp). `pid` 0: the parent.
bool input_send(uint32_t pid, const std::string& payload);
void input_message(uint32_t from, const std::string& payload);
void input_peer_died(uint32_t pid);
// android.graphics.Interpolator (framework_interpolator.cpp), registered by register_framework_graphics.
void register_framework_interpolator(rt::NativeRegistry& r);
// HWUI's uirenderer::Interpolator handles of NativeInterpolatorFactory (framework_interpolator.cpp):
// whether one is live, its release by the animator that owns it, and its value at an input.
bool ui_interpolator_exists(int64_t handle);
void ui_interpolator_release(int64_t handle);
std::optional<float> ui_interpolate(int64_t handle, float input);
// The display's vsync period (60 Hz), in nanoseconds; vsyncs fall on its multiples of the
// monotonic clock.
constexpr int64_t kVsyncPeriod = 16666667;
// Runs fn on the thread of a MessageQueue (its mPtr), from its nativePollOnce,
// once `deadline` (monotonic nanoseconds) passes, as Looper::pollOnce runs the
// callbacks of watched descriptors (framework_natives.cpp). Wakes the poller.
void post_queue_callback(rt::Runtime& rt, int64_t queue_ptr, int64_t deadline, std::function<void(rt::Runtime&)> fn);
// The MessageQueue (mPtr) the calling OS thread made in Looper.prepare, 0 if none (ALooper).
int64_t current_message_queue();
// The size of a Surface's (its native object's) buffer queue, and a frame of raw pixels (0xAARRGGBB,
// premultiplied, top row first) posted to it as unlockCanvasAndPost posts a canvas (eglSwapBuffers).
// Neither needs the runtime's lock. What the post returns, when it is not empty, is to be called
// once with it: the listeners of the transactions shown with this frame.
bool native_surface_size(int64_t handle, int32_t& width, int32_t& height);
// ValidateFrameRate (libgui, for an application): the frame rate of a surface, its compatibility and change strategy.
bool valid_frame_rate(float rate, int32_t compatibility, int32_t strategy);
std::function<void(rt::Runtime&)> post_native_surface_frame(int64_t handle, std::shared_ptr<PixelBuffer> pixels,
                                                            int32_t width, int32_t height);
// A reference of a Surface's native object (Surface::incStrong, decStrong), which outlives
// Surface.release() for an EGLSurface or an ANativeWindow; false when it is already gone.
bool retain_native_surface(int64_t handle);
void release_native_surface(int64_t handle);
// Another Surface of the same buffer queue (Surface(IGraphicBufferProducer)), 0 if there is none.
int64_t another_native_surface(int64_t handle);

// A buffer of the producer's (ImageWriter) that goes with an image: the producer has it back once the last holder of the
// image lets it go, which the destructor tells it. That may be on any thread and with the consumer's lock: the
// destructor calls no consumer. A consumer that keeps the buffer for itself (detachBuffer) takes `buffer` out first.
struct LentBuffer {
  virtual ~LentBuffer() = default;
  std::shared_ptr<HardwareBuffer> buffer;
};
struct CropRect {
  int32_t left = 0, top = 0, right = 0, bottom = 0;
  bool empty() const { return right <= left || bottom <= top; }
};
// An image queued to a consumer that is not a window: a BufferItem.
struct QueuedImage {
  // RGBA bytes, top row first; not written to any more. Null when the image is the lent buffer itself, for a consumer
  // that takes_buffer().
  std::shared_ptr<PixelBuffer> pixels;
  std::shared_ptr<LentBuffer> lent;
  int32_t width = 0, height = 0;
  CropRect crop;            // the part to show, with a lent buffer; empty: all of it
  int32_t scaling_mode = 0;  // NATIVE_WINDOW_SCALING_MODE_*
  int64_t timestamp = 0;   // nanoseconds: the producer's, or when it was queued
  uint32_t transform = 0;  // NATIVE_WINDOW_TRANSFORM_*, for whoever shows it
  int32_t data_space = 0;  // android_dataspace, 0 when the producer gives none
  bool droppable = true;   // replaced by the next image when that one comes before it was taken
};
// What a producer reads of a queue (IGraphicBufferProducer::query, getConsumerUsage).
struct QueueDefaults {
  uint32_t format = 1;        // NATIVE_WINDOW_FORMAT: AHARDWAREBUFFER_FORMAT_*
  int32_t data_space = 0;     // NATIVE_WINDOW_DEFAULT_DATASPACE
  uint64_t usage = 0x100;     // the consumer's: GRALLOC_USAGE_HW_TEXTURE
  int32_t undequeued = 1;     // NATIVE_WINDOW_MIN_UNDEQUEUED_BUFFERS: what the consumer may hold
};
// The consumer of a queue whose images no window shows (SurfaceTexture, framework_surface_texture.cpp).
// Any thread may call it, with or without the runtime's lock.
class ImageConsumer {
 public:
  virtual ~ImageConsumer() = default;
  // setDefaultBufferSize: the size of a producer that has none of its own (a Canvas, EGL); false
  // once nobody consumes any more (an abandoned queue).
  virtual bool default_size(int32_t& width, int32_t& height) = 0;
  // setDefaultBufferFormat, among those a window can have: AHARDWAREBUFFER_FORMAT_*.
  virtual int32_t window_format() { return 1; }  // RGBA_8888, a BufferQueue's default
  virtual QueueDefaults defaults() { return {}; }
  // Whether an image may be a lent buffer of this format, rather than RGBA pixels.
  virtual bool takes_buffer(uint32_t) { return false; }
  // What it returns, when it is not empty, is to be called once with the runtime's lock.
  virtual std::function<void(rt::Runtime&)> queue_image(QueuedImage image) = 0;
  // Whether an image that must not be dropped can be queued now, after waiting at most `nanos`;
  // true too when nobody consumes any more. Without the runtime's lock.
  virtual bool has_room(int64_t nanos) = 0;
  // Whether every producer waits for room (without the runtime's lock) before it queues an image: none is
  // ever replaced. An encoder's input surface (video_input.h).
  virtual bool paces_producers() { return false; }
};
// A Surface that draws into the consumer's queue (one reference), and the consumer of a Surface,
// null for a window's.
int64_t consumer_surface(std::shared_ptr<ImageConsumer> consumer);
std::shared_ptr<ImageConsumer> native_surface_consumer(int64_t handle);
// What a producer reads of any Surface, a window's too; false when it is gone, or nobody consumes any more. `queue`: the
// same number for all the Surfaces of a queue.
bool native_surface_defaults(int64_t handle, QueueDefaults& defaults, uint64_t* queue = nullptr);
// The Surface's native object an ANativeWindow draws into, and the runtime native code draws for
// (gles_native.cpp).
int64_t native_window_surface(void* window);
// The ANativeWindow of a Surface's native object, one reference taken; null once the Surface is gone.
void* native_window_of(int64_t surface);
void release_native_window(void* window);  // null: nothing
rt::Runtime& native_graphics_runtime();
// android.graphics.SurfaceTexture (framework_surface_texture.cpp), registered by
// register_framework_graphics; the Surface of its producer (mProducer), 0 once it is finalized.
void register_framework_surface_texture(rt::NativeRegistry& r);
int64_t surface_texture_producer(rt::Runtime& rt, rt::Handle surface_texture);
// The ASurfaceTexture_* functions of libandroid, by name; null for any other.
void* surface_texture_symbol(std::string_view name);
// The functions of libEGL, libGLESv2 and libandroid's ANativeWindow for native code, by name
// (gles_native.cpp); null for any other name. They run on the runtime attached.
void* graphics_symbol(std::string_view name);
void attach_native_graphics(rt::Runtime& rt);
// The same for the rest of libandroid: ANativeActivity, AInputQueue, AInputEvent, AAssetManager,
// AConfiguration (framework_native_activity.cpp).
void* activity_symbol(std::string_view name);
void attach_native_activities(rt::Runtime& rt);
void register_framework_native_activity(rt::NativeRegistry& r);
// The same for libmediandk (mediandk_native.cpp); its functions need no runtime.
void* media_symbol(std::string_view name);
// Its AImageReader and AImage (native_image_reader.cpp), on the runtime attached.
void* image_reader_symbol(std::string_view name);
// The same for libOpenSLES (opensles_engine.cpp).
void* opensles_symbol(std::string_view name);
// libcamera2ndk (camera2ndk_native.cpp).
void* camera_symbol(std::string_view name);
// The same for libaaudio (aaudio_native.cpp).
void* aaudio_symbol(std::string_view name);
// What AAssetManager and AConfiguration read of an AssetManager's native object
// (framework_resources.cpp): an asset's bytes, where a file of assets/ lies in its APK, the names
// of the files directly in a directory of assets/, the configuration in use.
struct AssetLocation {
  std::string apk;
  bool stored = false;
  int64_t offset = 0;
};
std::optional<std::vector<uint8_t>> open_native_asset(int64_t manager, const std::string& name);
std::optional<AssetLocation> locate_native_asset(int64_t manager, const std::string& name);
std::vector<std::string> native_asset_files(int64_t manager, const std::string& dir);
std::optional<res::ResConfig> native_configuration(int64_t manager);
// Linux poll revents of each (descriptor, events) at once, without waiting; -1 for one that is not
// a socket or pipe, which epoll would refuse (libcore_net.cpp).
std::vector<int32_t> poll_watched_now(const std::vector<std::pair<int32_t, int16_t>>& fds);
// Returns pointer to open AssetStream bytes, or nullptr.
const std::vector<uint8_t>* asset_data(int64_t handle);
// Typeface and fonts (framework_fonts.cpp), registered by register_framework_graphics.
void register_framework_fonts(rt::NativeRegistry& r);
// Minikin's locale list ids (LocaleListCache): 0 is the empty list, then ids
// in order of first use of a list of language tags (a bounded registry:
// IllegalArgumentException when full).
int32_t minikin_locale_list_id(rt::Runtime& rt, const std::u16string& tags);
bool minikin_locale_list_valid(int32_t id);
// HWUI's Typeface::resolveDefault: the minikin collection and style of a
// Typeface handle (0: the default typeface).
struct TypefaceInfo {
  std::shared_ptr<const text::FontCollection> collection;
  text::FontStyle style;
  int32_t api_style = 0;
};
TypefaceInfo resolve_typeface(rt::Runtime& rt, int64_t handle);
// Returns or registers a bridge Font handle for an engine Font (framework_fonts.cpp).
int64_t font_handle_from_engine(rt::Runtime& rt, const std::shared_ptr<const text::Font>& engine_font);
int64_t font_clone_handle(rt::Runtime& rt, int64_t font_handle);
// Installs the text engine's Unicode services over the ICU4J of the libcore
// (text_services.cpp), answering through `rt`. Called before using the engine.
void ensure_text_services(rt::Runtime& rt);
// The minikin paint of a Paint handle (MinikinUtils::prepareMinikinPaint, in
// framework_paint.cpp) and the locale list id of the paint.
text::Paint minikin_paint_of(rt::Runtime& rt, int64_t paint);
uint32_t paint_locale_list_id(rt::Runtime& rt, int64_t paint);
// android.graphics.text.MeasuredText and LineBreaker (framework_text.cpp),
// registered by register_framework_graphics.
void register_framework_text(rt::NativeRegistry& r);
void register_parcel_natives(rt::NativeRegistry& r);
// libbinder's int32 and String8 in a Java Parcel (its mNativePtr), for the
// natives that marshal their own state; a read past the end clears *ok.
int32_t parcel_read_i32(rt::Runtime& rt, rt::Handle parcel, bool* ok);
void parcel_write_i32(rt::Runtime& rt, rt::Handle parcel, int32_t v);
std::string parcel_read_string8(rt::Runtime& rt, rt::Handle parcel, bool* ok);
void parcel_write_string8(rt::Runtime& rt, rt::Handle parcel, const std::string& v);
// Parcel::read and writeInplace: `n` bytes, padded to 4; a read past the end returns false.
bool parcel_read_raw(rt::Runtime& rt, rt::Handle parcel, void* out, uint32_t n);
void parcel_write_raw(rt::Runtime& rt, rt::Handle parcel, const void* data, uint32_t n);
// libbinder's int64 and byte vector (int32 length, then the bytes); a null
// or truncated vector clears *ok.
int64_t parcel_read_i64(rt::Runtime& rt, rt::Handle parcel, bool* ok);
void parcel_write_i64(rt::Runtime& rt, rt::Handle parcel, int64_t v);
std::vector<uint8_t> parcel_read_byte_vector(rt::Runtime& rt, rt::Handle parcel, bool* ok);
void parcel_write_byte_vector(rt::Runtime& rt, rt::Handle parcel, const std::vector<uint8_t>& v);
// File descriptors: written, the parcel owns `fd` from then on; read, the parcel's own, or -1.
bool parcel_allows_fds(rt::Runtime& rt, rt::Handle parcel);
void parcel_write_fd(rt::Runtime& rt, rt::Handle parcel, int32_t fd);
int32_t parcel_read_fd(rt::Runtime& rt, rt::Handle parcel);
// Parcels between processes (process_ipc.cpp, ADR-011), under the runtime's lock.
int64_t parcel_native_create();
void parcel_native_destroy(int64_t ptr);
int64_t parcel_native_ptr(rt::Runtime& rt, rt::Handle parcel);
std::vector<uint8_t> parcel_wire_data(rt::Runtime& rt, int64_t ptr, std::vector<std::pair<uint32_t, rt::Handle>>& binders,
                                      std::vector<std::pair<uint32_t, int32_t>>& fds);
void parcel_wire_load(rt::Runtime& rt, int64_t ptr, std::vector<uint8_t> data,
                      const std::vector<std::pair<uint32_t, rt::Handle>>& binders,
                      const std::vector<std::pair<uint32_t, int32_t>>& fds);
// Binder identity across processes (process_ipc.cpp): the sender of the transaction the current
// thread executes (-1 outside one), and the uid a transaction sent by this thread carries.
int32_t remote_calling_uid();
int32_t remote_calling_pid();
int32_t outgoing_uid(rt::Runtime& rt);
// The cleared calling identity of the current thread (clearCallingIdentity), saved and reset for a
// transaction of another process, then put back (framework_natives.cpp).
struct SavedIdentity {
  int32_t uid;
  uint32_t depth;
  size_t first;  // of this transaction's, among those put aside by clearCallingIdentity
};
SavedIdentity begin_transaction_identity();
void end_transaction_identity(const SavedIdentity& saved);
// In a child process (ADR-011): the parent's service manager (handle 0); kNull in the first one.
rt::Handle child_context_object(rt::Runtime& rt);
// The first process's own service manager (framework_natives.cpp).
rt::Handle host_service_manager(rt::Runtime& rt);
// ApplicationSharedMemory regions across processes (framework_appmem.cpp, ADR-011): the mapping a
// descriptor names ("" if none), and a new descriptor for a region of another process.
std::string appmem_region_name(int32_t fd);
int32_t appmem_attach_region(rt::Runtime& rt, const std::string& name, bool read_only);
// Sockets and pipe ends across processes (libcore_net.cpp, ADR-011): the socket duplicated for
// the process `target_pid` ("" if `fd` is not a socket), and a descriptor for it there (-1).
std::string net_socket_export(int32_t fd, uint32_t target_pid);
int32_t net_socket_import(const std::string& spec);
// KeyCharacterMap, KeyEvent (framework_input.cpp), registered by register_framework_natives.
void register_framework_input(rt::NativeRegistry& r);
// The packages of the system image (framework_packages.cpp), for the host's PackageService.
void register_framework_packages(rt::NativeRegistry& r);
// android.os.Debug memory natives on the host's memory (framework_debug.cpp).
void register_framework_debug(rt::NativeRegistry& r);
// StrictJarFile, for v1 signatures (framework_jar.cpp).
void register_framework_jar(rt::NativeRegistry& r);
// android.drm.DrmManagerClient without DRM engine (framework_drm.cpp).
void register_framework_drm(rt::NativeRegistry& r);
// SystemSensorManager on the sensors of the host (framework_sensors.cpp).
void register_framework_sensors(rt::NativeRegistry& r);
// The voices of the PC, for the speech engine (framework_voices.cpp).
void register_framework_voices(rt::NativeRegistry& r);
// The printers of the PC, for the print service (framework_printers.cpp).
void register_framework_printers(rt::NativeRegistry& r);
// The recognizers of the PC, for the recognition service (framework_recognizers.cpp).
void register_framework_recognizers(rt::NativeRegistry& r);
// Windows Hello, for the "auth" service (framework_hello.cpp).
void register_framework_hello(rt::NativeRegistry& r);
// What SensorService allows `package`, of this process; from then on, it also says when the process is out of sight.
sensors::Limits sensor_limits(rt::Runtime& rt, const std::string& package);
// MotionEvent (framework_motion_event.cpp), registered by register_framework_natives.
void register_framework_motion_event(rt::NativeRegistry& r);
class MotionEvent;
// android_view_MotionEvent_obtainAsCopy: a Java MotionEvent (MotionEvent.obtain())
// holding a copy of `event` with its history, for the input receivers.
rt::Handle obtain_motion_event(rt::Runtime& rt, const MotionEvent& event);
// android_view_MotionEvent_getNativePtr: the event of a Java MotionEvent
// (nullptr for null or a recycled one).
std::shared_ptr<MotionEvent> motion_event_of(rt::Runtime& rt, rt::Handle event);
// android_view_KeyEvent_obtainAsCopy: a Java KeyEvent (KeyEvent.obtain()).
rt::Handle obtain_key_event(rt::Runtime& rt, int32_t device_id, int32_t key_code, int32_t meta_state, bool down,
                            int64_t time);
void register_appmem_natives(rt::NativeRegistry& r);
void register_resource_natives(rt::NativeRegistry& r);
// Android system properties of the emulated device (build.prop and
// AnyAndroid's identity), as android.os.SystemProperties sees them.
std::optional<std::string> system_property(const std::string& key);
std::vector<std::string> system_property_names();
// The language tag of the device (AndroidRuntime.cpp, readLocale): persist.sys.locale, else the
// product's, else "en-US".
std::string device_locale();
// ICU's default locale (uloc_getDefault); under the GIL.
std::string icu_default_locale();
// Gives it to the image's own ICU, when native code runs it (native_libraries.cpp).
void update_native_icu_locale(rt::Runtime& rt);
// The network interfaces of the libcore's NetworkInterface (libcore_net.cpp), for the bionic shims'
// getifaddrs and if_nametoindex.
std::vector<aa::bionic::NetInterface> native_interfaces();
// The name NetworkInterface gives the interface of a Windows index, "" for none (libcore_net.cpp).
std::string native_interface_name(uint32_t windows_index);
// The PC's network as aa.host.services.ConnectivityService reads it, line by line; none without a default
// route (host_network.cpp).
std::optional<std::vector<std::string>> host_network_state();
// How many changes of its network Windows announced since the first call, which asks it for them.
int64_t host_network_changes();
void register_host_network(rt::NativeRegistry& r);
// The PC's position (host_location.h).
void register_host_location(rt::NativeRegistry& r);
// File system of the emulated process (/dev only when none is configured).
vfs::Vfs& libcore_vfs();
// Runtime.nativeLoad of an application's .so (native_libraries.cpp, G4-J6): loads `path` (a VFS
// path) and its dependencies on the bionic shims, runs JNI_OnLoad; "" or the error ART reports.
// `module`: that of a library of the system image, which runs in its namespace.
std::string load_native_library(rt::Runtime& rt, const std::string& path, const std::string& module = {});
// Runtime.nativeLoad of one of the platform's: without effect when its natives are the bridge's. `application`: asked by a class of
// an application, which may be one of the image that has its library there.
std::string load_platform_library(rt::Runtime& rt, const std::string& name, bool application);
// ClassLoaderFactory.createClassloaderNamespace: the directories where an application's libraries are searched, and those it
// may load from, separated by colons.
void open_library_namespace(const std::string& search, const std::string& permitted);
// Whether an application reaches this library of the system by name (/system/etc/public.libraries.txt; libcore_natives.cpp).
bool public_library(const std::string& name);
// A function of a library of /system/lib64 of the image, run as it is, for the bridge to call; nullptr if there is none.
void* image_symbol(rt::Runtime& rt, const std::string& library, const std::string& symbol);
// dlopen and dlsym for NativeActivity, which does not call JNI_OnLoad: the function, or null with
// dlerror's message in `error`.
void* native_library_symbol(rt::Runtime& rt, const std::string& path, const std::string& symbol, std::string& error);
// The shims of the platform's native libraries ready (bionic::attach), before any .so is loaded.
void attach_native_libraries(rt::Runtime& rt);

// Descriptor I/O of the emulated process (libcore_files.cpp): 0-2 are the
// host's standard streams, the other descriptors go through the Vfs. Errors
// are thrown as vfs::VfsError, for the caller to report the way its Java API
// expects (ErrnoException, UnixException, IOException).
// open(2) of the Vfs, FIFO nodes included (libcore_net.cpp: they wait, GIL released, for
// the other end).
int32_t open_path(rt::Runtime& rt, const std::string& path, int32_t flags, uint32_t mode);
// The data of a new FIFO node: unique to this process run.
std::string new_fifo_identity();
size_t read_fd(int32_t fd, std::span<uint8_t> out);
size_t write_fd(int32_t fd, std::span<const uint8_t> data);
vfs::VStat fstat_fd(int32_t fd);
// Private copy of `length` bytes of a file from `offset`, in emulated native
// memory (mmap without MAP_SHARED); ENOMEM beyond 2 GiB, checked first. A
// read-only mapping is read when first touched, as the pages of a real one.
int64_t map_fd_copy(rt::Runtime& rt, int32_t fd, uint64_t offset, uint64_t length, bool writable);
// A FileDescriptor object for `fd`, and the byte range of an I/O buffer
// argument (byte[], or a direct or heap ByteBuffer), bounds-checked.
rt::Handle new_file_descriptor(rt::Runtime& rt, int32_t fd);
std::span<uint8_t> extract_io_buffer(rt::Runtime& rt, rt::Handle buffer, int32_t offset, int32_t count, bool write);

// Sockets of the process (libcore_net.cpp), for the descriptor natives of
// libcore_files.cpp; nullopt when `fd` is no socket. Reads and writes block
// like read(2) and write(2) on a socket, the GIL released.
std::optional<size_t> socket_read(rt::Runtime& rt, int32_t fd, std::span<uint8_t> out);
std::optional<size_t> socket_write(rt::Runtime& rt, int32_t fd, std::span<const uint8_t> data);
// readNoThrow on a socket: bytes, or -1 and the Linux errno in `err` (EBADF
// when a close is signalled).
std::optional<int64_t> socket_read_nothrow(rt::Runtime& rt, int32_t fd, std::span<uint8_t> out, int32_t& err);
// ioctl(FIONREAD) of a socket.
std::optional<int32_t> socket_available(rt::Runtime& rt, int32_t fd);
// A descriptor of the process for a Windows pipe handle it takes over (a child process's
// standard stream, UNIXProcess.forkAndExec): the read end of a pipe (parent_reads) or its write
// end, relayed to the handle by a thread; `on_end` runs on that thread once the relay is over
// (EOF or a closed side). 0, else a Linux errno (the handle is closed).
int32_t install_host_pipe(void* handle, bool parent_reads, std::function<void()> on_end, int32_t& fd);
// fcntl(F_SETFL) on a socket: its O_NONBLOCK.
void socket_status_flags(int32_t fd, int32_t flags);
// AsynchronousCloseMonitor.signalBlockedThreads: the threads blocked on the
// socket stop waiting (SocketException "Socket closed").
void signal_socket(int32_t fd);
// NIO's read/readv or write/writev of a socket or pipe (FileDispatcherImpl,
// IOUtil.c convertReturnVal): bytes, or IOStatus EOF, UNAVAILABLE (would
// block) or INTERRUPTED (NativeThread.signal); nullopt when `fd` is neither.
std::optional<int64_t> nio_socket_io(rt::Runtime& rt, int32_t fd, std::span<const std::span<uint8_t>> buffers, bool reading);
// The buffers of an array of `count` struct iovec in native memory.
std::vector<std::span<uint8_t>> native_iovecs(rt::Runtime& rt, int64_t address, int32_t count, bool write);

void register_libcore_nio(rt::NativeRegistry& r);
void register_libcore_zip(rt::NativeRegistry& r);
// System.loadLibrary("javacrypto"): conscrypt's JNI_OnLoad (third_party/conscrypt), once.
bool load_javacrypto(rt::Runtime& rt);
void register_libcore_dex(rt::NativeRegistry& r);
void register_libcore_expat(rt::NativeRegistry& r);
void register_libcore_regex(rt::NativeRegistry& r);
void register_libcore_lang(rt::NativeRegistry& r);
void register_libcore_math(rt::NativeRegistry& r);
void register_libcore_icu(rt::NativeRegistry& r);
void register_libcore_net(rt::NativeRegistry& r);

// Class loaders (libcore_dex.cpp, ADR-006 J2). The defining loader of a class
// as Class.getClassLoader() reports it (boot space: BootClassLoader, or null
// when boot_as_null, as ART's internal view).
rt::Handle class_loader_of(rt::Runtime& rt, rt::Class* cls, bool boot_as_null);
// VMClassLoader.findLoadedClass: the class `loader` would answer for a binary
// name without running Java code, or nullptr.
rt::Class* find_loaded_class(rt::Runtime& rt, rt::Handle loader, const std::string& name);
// Class.classForName: through `loader` (null or BootClassLoader: boot space).
// Throws ClassNotFoundException.
rt::Class* class_for_name(rt::Runtime& rt, rt::Handle name, rt::Handle loader);
// Class::IsInSamePackage (java_reflect.cpp): the same defining loader and the
// same package.
bool in_same_package(rt::Runtime& rt, rt::Class* a, rt::Class* b);

// Helpers of the libcore natives (libcore_natives.cpp).
rt::Field* find_field(rt::Class* cls, std::string_view name, std::string_view type);
int32_t fd_of(rt::Runtime& rt, rt::Handle file_descriptor);
// Creates an object of a (bytecode) class by running one of its constructors.
rt::Handle construct(rt::Runtime& rt, std::string_view cls, std::string_view sig, std::vector<uint32_t> args);
// Throws android.system.ErrnoException(function, err).
[[noreturn]] void throw_errno(rt::Runtime& rt, const char* function, int32_t err);
// strerror(3) text of a Linux errno value, as bionic words it.
std::string strerror_text(int32_t err);
rt::Handle string_array(rt::Runtime& rt, const std::vector<std::string>& items);
// Native "free functions" of libcore.util.NativeAllocationRegistry: the
// getNativeFinalizer() natives return these bounded ids instead of C function
// pointers, and applyFreeFunction(id, ptr) calls the matching function.
int64_t register_free_function(std::function<void(int64_t)> fn);

// AF_UNIX for native code (libcore_net.cpp): the libcore's sockets through bionic's shims.
bionic::UnixSockets unix_socket_hooks(rt::Runtime& rt);
// libjnigraphics: Process::bitmap and Process::unlock_bitmap (framework_images.cpp).
std::pair<std::function<bool(void*, void*, bool, bionic::BitmapPixels*)>, std::function<bool(void*, void*)>>
bitmap_hooks(rt::Runtime& rt);
// Process::compress_image: AndroidBitmap_compress, by the encoder of Bitmap.compress (framework_images.cpp).
int compress_native_image(const bionic::BitmapPixels& image, int32_t format, int32_t quality,
                          const std::function<bool(const void*, size_t)>& write);
// Process::image_decoder: AImageDecoder (native_image_decoder.cpp).
int open_native_image(std::span<const uint8_t> file, std::unique_ptr<bionic::ImageDecoder>& out);

}  // namespace aa::bridge
