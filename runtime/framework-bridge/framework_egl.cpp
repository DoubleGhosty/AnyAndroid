// com.google.android.gles_jni.EGLImpl (javax.microedition.khronos.egl, EGL 1.0 of JSR 239, which
// GLSurfaceView uses) over the host's OpenGL (ADR-014, gl_host.h), as
// com_google_android_gles_jni_EGLImpl.cpp over libEGL: one display, a few configurations,
// contexts of OpenGL 4.3 serving GLES 2.0 and 3.0, window surfaces whose eglSwapBuffers posts the
// read-back image to the Android Surface's buffer queue, pbuffers. Without a hardware OpenGL
// driver it behaves as Android's libEGL when no driver loads: eglGetDisplay answers
// EGL_NO_DISPLAY and every call on a display fails with EGL_BAD_DISPLAY (microG's
// DeviceConfiguration then lists no GL extension). android.opengl.EGL14, EGL15 and EGLExt share
// this core.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/gl_host.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

namespace {

// EGL 1.4 values (egl.h, eglext.h).
constexpr int32_t kEglSuccess = 0x3000, kEglNotInitialized = 0x3001, kEglBadAlloc = 0x3003,
                  kEglBadAttribute = 0x3004, kEglBadConfig = 0x3005, kEglBadContext = 0x3006,
                  kEglBadDisplay = 0x3008, kEglBadMatch = 0x3009, kEglBadNativeWindow = 0x300B,
                  kEglBadParameter = 0x300C, kEglBadSurface = 0x300D;
constexpr int32_t kBufferSize = 0x3020, kAlphaSize = 0x3021, kBlueSize = 0x3022, kGreenSize = 0x3023,
                  kRedSize = 0x3024, kDepthSize = 0x3025, kStencilSize = 0x3026, kConfigCaveat = 0x3027,
                  kConfigId = 0x3028, kLevel = 0x3029, kMaxPbufferHeight = 0x302A, kMaxPbufferPixels = 0x302B,
                  kMaxPbufferWidth = 0x302C, kNativeRenderable = 0x302D, kNativeVisualId = 0x302E,
                  kNativeVisualType = 0x302F, kSamples = 0x3031, kSampleBuffers = 0x3032, kSurfaceType = 0x3033,
                  kTransparentType = 0x3034, kNone = 0x3038, kBindToTextureRgb = 0x3039,
                  kBindToTextureRgba = 0x303A, kMinSwapInterval = 0x303B, kMaxSwapInterval = 0x303C,
                  kLuminanceSize = 0x303D, kAlphaMaskSize = 0x303E, kColorBufferType = 0x303F,
                  kRenderableType = 0x3040, kConformant = 0x3042, kRgbBuffer = 0x308E, kHeight = 0x3056,
                  kWidth = 0x3057, kContextClientVersion = 0x3098, kRenderBuffer = 0x3086,
                  kBackBuffer = 0x3084, kVendor = 0x3053, kVersion = 0x3054, kExtensions = 0x3055,
                  kClientApis = 0x308D, kRead = 0x305A, kOpenGlEsApi = 0x30A0, kRecordableAndroid = 0x3142, kFramebufferTargetAndroid = 0x3147,
                  kDontCare = -1;
// EGL 1.5 (sync objects, platform displays).
constexpr int32_t kPlatformAndroid = 0x3141, kSyncPriorCommandsComplete = 0x30F0, kSyncStatus = 0x30F1,
                  kSignaled = 0x30F2, kConditionSatisfied = 0x30F6, kSyncType = 0x30F7, kSyncCondition = 0x30F8,
                  kSyncFence = 0x30F9;
constexpr int32_t kWindowBit = 0x4, kPbufferBit = 0x1, kOpenGlEsBit = 0x1, kOpenGlEs2Bit = 0x4,
                  kOpenGlEs3Bit = 0x40;

thread_local int32_t g_egl_error = kEglSuccess;
// The EGL objects current on this thread (eglGetCurrentContext, eglGetCurrentSurface).
thread_local int64_t t_current_context = 0, t_current_draw = 0, t_current_read = 0;

uint64_t fail(int32_t error) {
  g_egl_error = error;
  return rt::ret_bool(false);
}

uint64_t fail_long(int32_t error) {
  g_egl_error = error;
  return rt::ret_long(0);
}

// The configurations offered (EGLConfig ids 1..): RGBA8888 and RGB888 with or without depth and
// stencil, RGB565 with a depth buffer, all rendering GLES 1 to 3 to windows and pbuffers.
struct Config {
  int32_t id, red, green, blue, alpha, depth, stencil;
};
constexpr Config kConfigs[] = {
    {1, 8, 8, 8, 8, 24, 8}, {2, 8, 8, 8, 0, 24, 8}, {3, 8, 8, 8, 8, 0, 0},
    {4, 8, 8, 8, 0, 0, 0},  {5, 5, 6, 5, 0, 16, 0}, {6, 8, 8, 8, 8, 16, 0},
};

const Config* config_of(int64_t id) {
  for (const Config& c : kConfigs) {
    if (c.id == id) return &c;
  }
  return nullptr;
}

int32_t attribute_of(const Config& c, int32_t attribute) {
  switch (attribute) {
    case kBufferSize: return c.red + c.green + c.blue + c.alpha;
    case kRedSize: return c.red;
    case kGreenSize: return c.green;
    case kBlueSize: return c.blue;
    case kAlphaSize: return c.alpha;
    case kDepthSize: return c.depth;
    case kStencilSize: return c.stencil;
    case kConfigId: return c.id;
    case kConfigCaveat: return kNone;
    case kLevel: return 0;
    case kMaxPbufferWidth: case kMaxPbufferHeight: return 8192;
    case kMaxPbufferPixels: return 8192 * 8192;
    case kNativeRenderable: return 0;
    case kNativeVisualId: return c.alpha ? 1 : (c.red == 5 ? 4 : 2);  // HAL_PIXEL_FORMAT_*
    case kNativeVisualType: return kNone;
    case kSamples: case kSampleBuffers: return 0;
    case kSurfaceType: return kWindowBit | kPbufferBit;
    case kTransparentType: return kNone;
    case kBindToTextureRgb: case kBindToTextureRgba: return 0;
    case kMinSwapInterval: return 0;
    case kMaxSwapInterval: return 1;
    case kLuminanceSize: case kAlphaMaskSize: return 0;
    case kColorBufferType: return kRgbBuffer;
    case kRenderableType: case kConformant: return kOpenGlEsBit | kOpenGlEs2Bit | kOpenGlEs3Bit;
    case kRecordableAndroid: case kFramebufferTargetAndroid: return 1;
    default: return -1;
  }
}

// eglChooseConfig's matching (EGL 1.4 table 3.4): at least the asked size, mask bits all
// present, exact identifiers; EGL_DONT_CARE matches anything.
bool matches(const Config& c, const std::vector<std::pair<int32_t, int32_t>>& wanted) {
  for (auto [attribute, value] : wanted) {
    if (value == kDontCare) continue;
    int32_t have = attribute_of(c, attribute);
    switch (attribute) {
      case kSurfaceType: case kRenderableType: case kConformant:
        if ((have & value) != value) return false;
        break;
      case kConfigId: case kNativeVisualType: case kTransparentType: case kColorBufferType: case kConfigCaveat:
      case kLevel: case kRecordableAndroid: case kFramebufferTargetAndroid: case kNativeRenderable:
        if (have != value) return false;
        break;
      default:
        if (have < 0 || have < value) return false;
    }
  }
  return true;
}

struct EglContext {
  std::shared_ptr<gl::Context> context;
  int32_t config = 0, client_version = 1;
};

struct EglSurface {
  std::shared_ptr<gl::Surface> surface;
  int32_t config = 0;
  bool window = false;
  int64_t native_surface = 0;  // the Android Surface's native object for a window surface
};

// A fence sync object: signalled from its creation, which waits for the commands before it.
struct EglSync {};

// Kind tags: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<EglContext>& contexts() {
  static auto* t = new HandleTable<EglContext>(0x113C);  // never destroyed
  return *t;
}

HandleTable<EglSurface>& egl_surfaces() {
  static auto* t = new HandleTable<EglSurface>(0x113D);  // never destroyed
  return *t;
}

HandleTable<EglSync>& syncs() {
  static auto* t = new HandleTable<EglSync>(0x1140);  // never destroyed
  return *t;
}

std::mutex g_display_lock;
int32_t g_init_count = 0;  // eglInitialize calls not yet terminated (getInitCount)

constexpr int64_t kDisplay = 1;

// --- The EGL core, shared by EGL10 (EGLImpl) and EGL14: handles are the values Java holds. ---

bool core_display_ok(int64_t display) {
  if (display != kDisplay) {
    fail(kEglBadDisplay);
    return false;
  }
  std::lock_guard<std::mutex> guard(g_display_lock);
  if (g_init_count == 0) {
    fail(kEglNotInitialized);
    return false;
  }
  return true;
}

bool core_initialize(int64_t display) {
  if (display != kDisplay || !gl::available()) return fail(kEglBadDisplay), false;
  std::lock_guard<std::mutex> guard(g_display_lock);
  ++g_init_count;
  return true;
}

bool core_terminate(int64_t display) {
  if (display != kDisplay) return fail(kEglBadDisplay), false;
  std::lock_guard<std::mutex> guard(g_display_lock);
  g_init_count = 0;
  return true;
}

std::vector<const Config*> core_choose(const std::vector<std::pair<int32_t, int32_t>>& wanted) {
  std::vector<const Config*> found;
  for (const Config& c : kConfigs) {
    if (matches(c, wanted)) found.push_back(&c);
  }
  return found;
}

std::vector<const Config*> core_all_configs() {
  std::vector<const Config*> all;
  for (const Config& c : kConfigs) all.push_back(&c);
  return all;
}

int64_t core_create_context(int64_t config, int64_t share, const std::vector<std::pair<int32_t, int32_t>>& attribs) {
  const Config* c = config_of(config);
  if (!c) return fail_long(kEglBadConfig), 0;
  auto e = std::make_shared<EglContext>();
  e->config = c->id;
  for (auto [k, v] : attribs) {
    if (k == kContextClientVersion) e->client_version = v;
  }
  std::shared_ptr<gl::Context> shared;
  if (share) {
    auto s = contexts().get(share);
    if (!s) return fail_long(kEglBadContext), 0;
    shared = s->context;
  }
  e->context = gl::create_context(shared, e->client_version);
  if (!e->context) return fail_long(kEglBadAlloc), 0;
  return contexts().add(std::move(e));
}

int64_t core_create_window(int64_t config, int64_t native) {
  const Config* c = config_of(config);
  if (!c) return fail_long(kEglBadConfig), 0;
  int32_t w = 0, h = 0;
  if (!native || !native_surface_size(native, w, h)) return fail_long(kEglBadNativeWindow), 0;
  auto s = std::make_shared<EglSurface>();
  s->config = c->id;
  s->window = true;
  s->native_surface = native;
  s->surface = gl::create_surface(w, h, c->depth > 0 || c->stencil > 0);
  return egl_surfaces().add(std::move(s));
}

int64_t core_create_pbuffer(int64_t config, const std::vector<std::pair<int32_t, int32_t>>& attribs) {
  const Config* c = config_of(config);
  if (!c) return fail_long(kEglBadConfig), 0;
  int32_t w = 0, h = 0;
  for (auto [k, v] : attribs) {
    if (k == kWidth) w = v;
    if (k == kHeight) h = v;
  }
  auto s = std::make_shared<EglSurface>();
  s->config = c->id;
  s->surface = gl::create_surface(std::max(1, w), std::max(1, h), c->depth > 0 || c->stencil > 0);
  return egl_surfaces().add(std::move(s));
}

bool core_make_current(int64_t draw, int64_t read, int64_t ctx) {
  if (ctx == 0) {
    if (draw || read) return fail(kEglBadMatch), false;
    gl::make_current(nullptr, nullptr);
    t_current_context = t_current_draw = t_current_read = 0;
    return true;
  }
  auto c = contexts().get(ctx);
  if (!c) return fail(kEglBadContext), false;
  std::shared_ptr<gl::Surface> target;
  if (draw) {
    auto s = egl_surfaces().get(draw);
    if (!s) return fail(kEglBadSurface), false;
    target = s->surface;
  }
  if (!gl::make_current(c->context, target)) return fail(kEglBadContext), false;
  t_current_context = ctx, t_current_draw = draw, t_current_read = read;
  return true;
}

bool core_query_context(int64_t ctx, int32_t attribute, int32_t& out) {
  auto c = contexts().get(ctx);
  if (!c) return fail(kEglBadContext), false;
  switch (attribute) {
    case kConfigId: out = c->config; return true;
    case kContextClientVersion: out = c->client_version; return true;
    case kRenderBuffer: out = kBackBuffer; return true;
    default: return fail(kEglBadAttribute), false;
  }
}

bool core_query_surface(int64_t surface, int32_t attribute, int32_t& out) {
  auto s = egl_surfaces().get(surface);
  if (!s) return fail(kEglBadSurface), false;
  switch (attribute) {
    case kWidth: out = gl::surface_width(*s->surface); return true;
    case kHeight: out = gl::surface_height(*s->surface); return true;
    case kConfigId: out = s->config; return true;
    case kRenderBuffer: out = kBackBuffer; return true;
    default: return fail(kEglBadAttribute), false;
  }
}

// eglSwapBuffers: the image read back into the Android Surface's buffer queue, which the
// compositor shows; the framebuffer then follows the window's size (a resized SurfaceView).
bool core_swap(Runtime& rt, int64_t handle) {
  auto s = egl_surfaces().get(handle);
  if (!s) return fail(kEglBadSurface), false;
  if (!s->window) return true;  // a pbuffer has no back buffer to show
  if (handle != t_current_draw) return fail(kEglBadSurface), false;
  int32_t w = gl::surface_width(*s->surface), h = gl::surface_height(*s->surface);
  std::vector<uint32_t> pixels = gl::read_back(*s->surface);
  post_native_surface_frame(rt, s->native_surface, std::move(pixels), w, h);
  int32_t now_w = 0, now_h = 0;
  if (native_surface_size(s->native_surface, now_w, now_h) && (now_w != w || now_h != h)) {
    gl::resize_surface(*s->surface, now_w, now_h);
  }
  return true;
}

bool core_destroy_context(int64_t h) {
  if (!contexts().get(h)) return fail(kEglBadContext), false;
  contexts().remove(h);  // a context current somewhere lives on (shared_ptr) until released
  return true;
}

bool core_destroy_surface(int64_t h) {
  if (!egl_surfaces().get(h)) return fail(kEglBadSurface), false;
  egl_surfaces().remove(h);
  return true;
}

void core_release_thread() {
  gl::make_current(nullptr, nullptr);
  t_current_context = t_current_draw = t_current_read = 0;
}

// --- Fences (EGL_KHR_fence_sync, EGL_KHR_wait_sync, EGL 1.5). Any thread may wait for an EGL fence,
// with or without a context, while a GL sync object is only known to its share group: creating the
// fence waits for the driver instead, and every later wait finds it signalled. eglSwapBuffers
// reads the image back and so waits for the driver at each frame already.
int64_t core_create_sync(Runtime& rt, int32_t type, bool has_attributes) {
  if (type != kSyncFence) return fail_long(kEglBadParameter), 0;
  if (has_attributes) return fail_long(kEglBadAttribute), 0;
  if (!t_current_context) return fail_long(kEglBadMatch), 0;
  using Finish = void (*)();
  auto finish = reinterpret_cast<Finish>(gl::proc("glFinish"));
  if (!finish) return fail_long(kEglBadAlloc), 0;
  rt.run_blocking([finish] { finish(); });
  return syncs().add(std::make_shared<EglSync>());
}

bool core_sync_ok(int64_t sync) { return syncs().get(sync) ? true : (fail(kEglBadParameter), false); }

bool core_sync_attribute(int64_t sync, int32_t attribute, int64_t& out) {
  if (!core_sync_ok(sync)) return false;
  switch (attribute) {
    case kSyncType: out = kSyncFence; return true;
    case kSyncStatus: out = kSignaled; return true;
    case kSyncCondition: out = kSyncPriorCommandsComplete; return true;
    default: return fail(kEglBadAttribute), false;
  }
}

bool core_wait_sync(int64_t sync, int32_t flags) {
  if (!t_current_context) return fail(kEglBadMatch), false;
  if (!core_sync_ok(sync)) return false;
  if (flags != 0) return fail(kEglBadParameter), false;
  return true;
}

// Only what has its code here, among the names Android's libEGL shows to applications
// (gBuiltinExtensionString, gExtensionString), which it ends with a space.
constexpr const char* kDisplayExtensions =
    "EGL_ANDROID_presentation_time EGL_ANDROID_recordable EGL_KHR_create_context EGL_KHR_fence_sync "
    "EGL_KHR_surfaceless_context EGL_KHR_wait_sync ";
constexpr const char* kClientExtensions = "EGL_EXT_client_extensions EGL_KHR_platform_android ";

const char* core_query_string(int32_t name) {
  switch (name) {
    case kVendor: return "Android";
    case kVersion: return "1.4 Android META-EGL";
    case kExtensions: return kDisplayExtensions;
    case kClientApis: return "OpenGL_ES";
    default: fail(kEglBadParameter); return nullptr;
  }
}

int64_t long_field_of(Runtime& rt, Handle object, const char* name) {
  if (object == kNull) return 0;
  rt::Object& o = rt.nonnull(object, "EGL");
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f) return 0;
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

bool display_ok(Runtime& rt, Handle display) { return core_display_ok(long_field_of(rt, display, "mEGLDisplay")); }

// The (attribute, value) pairs of an attribute list ended by EGL_NONE, from `offset`; false if
// it is malformed.
bool attributes(Runtime& rt, Handle list, std::vector<std::pair<int32_t, int32_t>>& out, int32_t offset = 0) {
  if (list == kNull) return true;
  rt::ArrayObject& a = rt.array(list, "int[]");
  const auto* v = reinterpret_cast<const int32_t*>(a.data.data());
  for (uint32_t i = uint32_t(std::max(0, offset)); i < a.length; i += 2) {
    if (v[i] == kNone) return true;
    if (i + 1 >= a.length) return false;
    out.emplace_back(v[i], v[i + 1]);
  }
  return false;
}

void require_attributes(Runtime& rt, Handle list, std::vector<std::pair<int32_t, int32_t>>& out, int32_t offset = 0) {
  if (!attributes(rt, list, out, offset)) rt.throw_new("Ljava/lang/IllegalArgumentException;", "attrib_list must contain EGL_NONE!");
}

// The Android Surface behind the native window object (a Surface, a SurfaceHolder's surface),
// as android_view_Surface_getNativeWindow; 0 for anything else (a SurfaceTexture: GL2).
int64_t native_surface_of(Runtime& rt, Handle window) {
  if (window == kNull) return 0;
  rt::Object& o = rt.nonnull(window, "window");
  const std::string& cls = o.klass->descriptor;
  if (cls == "Landroid/view/Surface;") return long_field_of(rt, window, "mNativeObject");
  if (cls == "Landroid/graphics/SurfaceTexture;") return 0;
  Handle surface = Handle(rt.call_virtual(window, "getSurface", "()Landroid/view/Surface;", {}));
  return surface != kNull ? long_field_of(rt, surface, "mNativeObject") : 0;
}

Handle new_impl(Runtime& rt, const char* cls, int64_t value) {
  return construct(rt, cls, "(J)V", {uint32_t(uint64_t(value)), uint32_t(uint64_t(value) >> 32)});
}

void write_int(Runtime& rt, Handle array, int32_t value, int32_t offset = 0) {
  if (array == kNull) return;
  rt::ArrayObject& a = rt.array(array, "int[]");
  if (offset < 0) rt.throw_new("Ljava/lang/IllegalArgumentException;", "offset < 0");
  if (uint32_t(offset) + 1 > a.length) rt.throw_new("Ljava/lang/IllegalArgumentException;", "length - offset < 1");
  std::memcpy(a.data.data() + size_t(offset) * 4, &value, sizeof value);
}

// eglGetConfigs, eglChooseConfig: config objects of `cls` into the array (null: only the count).
void fill_configs(Runtime& rt, const std::vector<const Config*>& found, Handle configs, int32_t offset, int32_t size,
                  Handle count, int32_t count_offset, const char* cls) {
  int32_t n = int32_t(found.size());
  if (configs != kNull) {
    uint32_t length = rt.array(configs, "EGLConfig[]").length;
    if (offset < 0 || size < 0 || uint32_t(offset) + uint32_t(size) > length) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "length - configsOffset < config_size < needed");
    }
    n = std::min(n, size);
    for (int32_t i = 0; i < n; ++i) {
      Handle c = new_impl(rt, cls, found[size_t(i)]->id);
      std::memcpy(rt.array(configs, "EGLConfig[]").data.data() + size_t(offset + i) * 4, &c, 4);
    }
  }
  write_int(rt, count, n, count_offset);
}

// android.opengl.EGL14 (android_opengl_EGL14.cpp) over the same core: its EGLDisplay, EGLConfig,
// EGLContext and EGLSurface hold the handle in EGLObjectHandle.mHandle; EGL_NO_* are the objects
// _nativeClassInit makes, given back for a null handle (toEGLHandle); arrays come with offsets.
const char* const kEgl14 = "Landroid/opengl/EGL14;";
const char* const kDisplayCls = "Landroid/opengl/EGLDisplay;";
const char* const kConfigCls = "Landroid/opengl/EGLConfig;";
const char* const kContextCls = "Landroid/opengl/EGLContext;";
const char* const kSurfaceCls = "Landroid/opengl/EGLSurface;";

int64_t handle_of(Runtime& rt, Handle object) { return long_field_of(rt, object, "mHandle"); }

Handle egl14_static(Runtime& rt, const char* name, const char* type) {
  rt::Class* c = rt.find_class(kEgl14);
  rt::Field* f = c ? c->declared_field(name, type) : nullptr;
  return f ? Handle(c->statics.at(f->slot)) : kNull;
}

// toEGLHandle: EGL_NO_* for a null handle, else a new object of the class.
Handle to_handle(Runtime& rt, const char* cls, int64_t handle) {
  if (handle == 0) {
    if (cls == kDisplayCls) return egl14_static(rt, "EGL_NO_DISPLAY", kDisplayCls);
    if (cls == kContextCls) return egl14_static(rt, "EGL_NO_CONTEXT", kContextCls);
    if (cls == kSurfaceCls) return egl14_static(rt, "EGL_NO_SURFACE", kSurfaceCls);
  }
  return new_impl(rt, cls, handle);
}

bool display14_ok(Runtime& rt, Handle display) { return core_display_ok(handle_of(rt, display)); }

void register_egl14(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* k = kEgl14;
  auto sig = [](std::initializer_list<const char*> parts) {
    std::string s;
    for (const char* p : parts) s += p;
    return s;
  };
  const char* D = kDisplayCls;
  const char* C = kConfigCls;
  const char* X = kContextCls;
  const char* F = kSurfaceCls;
  r.bind(k, "_nativeClassInit", "()V", [](Runtime& rt, NativeArgs&) -> uint64_t {
    rt::Class* c = rt.find_class(kEgl14);
    const std::pair<const char*, const char*> none[] = {
        {"EGL_NO_CONTEXT", kContextCls}, {"EGL_NO_DISPLAY", kDisplayCls}, {"EGL_NO_SURFACE", kSurfaceCls}};
    for (auto [name, cls] : none) {
      Handle o = new_impl(rt, cls, 0);
      if (rt::Field* f = c->declared_field(name, cls)) c->statics.at(f->slot) = o;
    }
    return 0;
  });
  r.bind(k, "eglGetError", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    int32_t e = g_egl_error;
    g_egl_error = kEglSuccess;
    return rt::ret_int(e);
  });
  auto get_display = [](Runtime& rt, int64_t id) -> uint64_t {
    return rt::ret_obj(to_handle(rt, kDisplayCls, id == 0 && gl::available() ? kDisplay : 0));
  };
  r.bind(k, "eglGetDisplay", "(I)Landroid/opengl/EGLDisplay;", [get_display](Runtime& rt, NativeArgs& a) -> uint64_t {
    return get_display(rt, a.i32(0));
  }, S::kPartial, "OpenGL du pilote (ADR-014) ; EGL_NO_DISPLAY sans pilote");
  r.bind(k, "eglGetDisplay", "(J)Landroid/opengl/EGLDisplay;", [get_display](Runtime& rt, NativeArgs& a) -> uint64_t {
    return get_display(rt, a.i64(0));
  });
  r.bind(k, "eglInitialize", sig({"(", D, "[II[II)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!core_initialize(handle_of(rt, a.h(0)))) return rt::ret_bool(false);
    write_int(rt, a.h(1), 1, a.i32(2));
    write_int(rt, a.h(3), 4, a.i32(4));
    return rt::ret_bool(true);
  });
  r.bind(k, "eglTerminate", sig({"(", D, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(core_terminate(handle_of(rt, a.h(0))));
  });
  r.bind(k, "eglQueryString", sig({"(", D, "I)Ljava/lang/String;"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (handle_of(rt, a.h(0)) == 0 && a.i32(1) == kExtensions) return rt::ret_obj(rt.new_string_utf8(kClientExtensions));
    if (!display14_ok(rt, a.h(0))) return rt::ret_obj(kNull);
    const char* v = core_query_string(a.i32(1));
    return rt::ret_obj(v ? rt.new_string_utf8(v) : kNull);
  });
  r.bind(k, "eglGetConfigs", sig({"(", D, "[", C, "II[II)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    fill_configs(rt, core_all_configs(), a.h(1), a.i32(2), a.i32(3), a.h(4), a.i32(5), kConfigCls);
    return rt::ret_bool(true);
  });
  r.bind(k, "eglChooseConfig", sig({"(", D, "[II[", C, "II[II)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    std::vector<std::pair<int32_t, int32_t>> wanted;
    require_attributes(rt, a.h(1), wanted, a.i32(2));
    fill_configs(rt, core_choose(wanted), a.h(3), a.i32(4), a.i32(5), a.h(6), a.i32(7), kConfigCls);
    return rt::ret_bool(true);
  });
  r.bind(k, "eglGetConfigAttrib", sig({"(", D, C, "I[II)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    const Config* c = config_of(handle_of(rt, a.h(1)));
    if (!c) return fail(kEglBadConfig);
    int32_t v = attribute_of(*c, a.i32(2));
    if (v == -1) return fail(kEglBadAttribute);
    write_int(rt, a.h(3), v, a.i32(4));
    return rt::ret_bool(true);
  });
  r.bind(k, "eglCreateContext", sig({"(", D, C, X, "[II)", X}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_obj(to_handle(rt, kContextCls, 0));
    std::vector<std::pair<int32_t, int32_t>> attribs;
    require_attributes(rt, a.h(3), attribs, a.i32(4));
    return rt::ret_obj(to_handle(rt, kContextCls, core_create_context(handle_of(rt, a.h(1)), handle_of(rt, a.h(2)), attribs)));
  }, S::kPartial, "contexte OpenGL 4.3 du pilote (ADR-014)");
  r.bind(k, "_eglCreateWindowSurface", sig({"(", D, C, "Ljava/lang/Object;[II)", F}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_obj(to_handle(rt, kSurfaceCls, 0));
    return rt::ret_obj(to_handle(rt, kSurfaceCls, core_create_window(handle_of(rt, a.h(1)), native_surface_of(rt, a.h(2)))));
  });
  r.bind(k, "_eglCreateWindowSurfaceTexture", sig({"(", D, C, "Ljava/lang/Object;[II)", F}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (display14_ok(rt, a.h(0))) fail(kEglBadNativeWindow);  // a SurfaceTexture: ADR-014, GL2
    return rt::ret_obj(to_handle(rt, kSurfaceCls, 0));
  }, S::kPartial, "SurfaceTexture non prise en charge (ADR-014, GL2)");
  r.bind(k, "eglCreatePbufferSurface", sig({"(", D, C, "[II)", F}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_obj(to_handle(rt, kSurfaceCls, 0));
    std::vector<std::pair<int32_t, int32_t>> attribs;
    require_attributes(rt, a.h(2), attribs, a.i32(3));
    return rt::ret_obj(to_handle(rt, kSurfaceCls, core_create_pbuffer(handle_of(rt, a.h(1)), attribs)));
  });
  // Pixmaps and client buffers do not exist on Android either.
  r.bind(k, "eglCreatePixmapSurface", sig({"(", D, C, "I[II)", F}), [](Runtime& rt, NativeArgs&) -> uint64_t {
    fail(kEglBadMatch);
    return rt::ret_obj(to_handle(rt, kSurfaceCls, 0));
  });
  for (const char* s14 : {"(Landroid/opengl/EGLDisplay;IILandroid/opengl/EGLConfig;[II)Landroid/opengl/EGLSurface;",
                          "(Landroid/opengl/EGLDisplay;IJLandroid/opengl/EGLConfig;[II)Landroid/opengl/EGLSurface;"}) {
    r.bind(k, "eglCreatePbufferFromClientBuffer", s14, [](Runtime& rt, NativeArgs&) -> uint64_t {
      fail(kEglBadParameter);
      return rt::ret_obj(to_handle(rt, kSurfaceCls, 0));
    });
  }
  r.bind(k, "eglMakeCurrent", sig({"(", D, F, F, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    return rt::ret_bool(core_make_current(handle_of(rt, a.h(1)), handle_of(rt, a.h(2)), handle_of(rt, a.h(3))));
  });
  r.bind(k, "eglGetCurrentContext", sig({"()", X}), [](Runtime& rt, NativeArgs&) -> uint64_t {
    return rt::ret_obj(to_handle(rt, kContextCls, t_current_context));
  });
  r.bind(k, "eglGetCurrentDisplay", sig({"()", D}), [](Runtime& rt, NativeArgs&) -> uint64_t {
    return rt::ret_obj(to_handle(rt, kDisplayCls, t_current_context ? kDisplay : 0));
  });
  r.bind(k, "eglGetCurrentSurface", sig({"(I)", F}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(to_handle(rt, kSurfaceCls, a.i32(0) == kRead ? t_current_read : t_current_draw));
  });
  r.bind(k, "eglQueryContext", sig({"(", D, X, "I[II)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    int32_t v = 0;
    if (!core_query_context(handle_of(rt, a.h(1)), a.i32(2), v)) return rt::ret_bool(false);
    write_int(rt, a.h(3), v, a.i32(4));
    return rt::ret_bool(true);
  });
  r.bind(k, "eglQuerySurface", sig({"(", D, F, "I[II)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    int32_t v = 0;
    if (!core_query_surface(handle_of(rt, a.h(1)), a.i32(2), v)) return rt::ret_bool(false);
    write_int(rt, a.h(3), v, a.i32(4));
    return rt::ret_bool(true);
  });
  r.bind(k, "eglSwapBuffers", sig({"(", D, F, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    return rt::ret_bool(core_swap(rt, handle_of(rt, a.h(1))));
  });
  r.bind(k, "eglDestroyContext", sig({"(", D, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    return rt::ret_bool(core_destroy_context(handle_of(rt, a.h(1))));
  });
  r.bind(k, "eglDestroySurface", sig({"(", D, F, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    return rt::ret_bool(core_destroy_surface(handle_of(rt, a.h(1))));
  });
  r.bind(k, "eglCopyBuffers", sig({"(", D, F, "I)Z"}), [](Runtime&, NativeArgs&) -> uint64_t { return fail(kEglBadMatch); });
  r.bind(k, "eglBindTexImage", sig({"(", D, F, "I)Z"}), [](Runtime&, NativeArgs&) -> uint64_t { return fail(kEglBadMatch); });
  r.bind(k, "eglReleaseTexImage", sig({"(", D, F, "I)Z"}), [](Runtime&, NativeArgs&) -> uint64_t { return fail(kEglBadMatch); });
  r.bind(k, "eglSurfaceAttrib", sig({"(", D, F, "II)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(display14_ok(rt, a.h(0)));
  });
  r.bind(k, "eglSwapInterval", sig({"(", D, "I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(display14_ok(rt, a.h(0)));
  });
  r.bind(k, "eglBindAPI", "(I)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (a.i32(0) == kOpenGlEsApi) return rt::ret_bool(true);
    return fail(kEglBadParameter);  // only OpenGL ES, as Android
  });
  r.bind(k, "eglQueryAPI", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(kOpenGlEsApi); });
  r.bind(k, "eglReleaseThread", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    core_release_thread();
    return rt::ret_bool(true);
  });
  for (const char* name : {"eglWaitClient", "eglWaitGL"}) {
    r.bind(k, name, "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  }
  r.bind(k, "eglWaitNative", "(I)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
}

// fromEGLHandle of EGL15 and EGLExt.
int64_t required_handle(Runtime& rt, Handle object) {
  if (object == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;", "Object is set to null.");
  return handle_of(rt, object);
}

// A long[] and its offset (attrib_list, value): AOSP's checks, then the elements after the offset
// (AOSP reads past a short array; a list without EGL_NONE ends with it here).
std::vector<int64_t> long_elements(Runtime& rt, Handle array, int32_t offset, const char* null_message) {
  if (array == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;", null_message);
  if (offset < 0) rt.throw_new("Ljava/lang/IllegalArgumentException;", "offset < 0");
  rt::ArrayObject& a = rt.array(array, "long[]");
  std::vector<int64_t> out;
  if (uint32_t(offset) < a.length) {
    out.resize(a.length - uint32_t(offset));
    std::memcpy(out.data(), a.data.data() + size_t(offset) * 8, out.size() * 8);
  }
  return out;
}

// android.opengl.EGL15 (android_opengl_EGL15.cpp): sync objects and the platform display. Images
// and native windows in a buffer are not made.
void register_egl15(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* k = "Landroid/opengl/EGL15;";
  r.bind(k, "_nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(k, "eglCreateSync", "(Landroid/opengl/EGLDisplay;I[JI)Landroid/opengl/EGLSync;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t display = required_handle(rt, a.h(0));
    auto attributes = long_elements(rt, a.h(2), a.i32(3), "attrib_list == null");
    bool some = !attributes.empty() && attributes[0] != kNone;
    int64_t sync = core_display_ok(display) ? core_create_sync(rt, a.i32(1), some) : 0;
    return rt::ret_obj(new_impl(rt, "Landroid/opengl/EGLSync;", sync));
  }, S::kPartial, "la création attend le pilote (glFinish) : la barrière est signalée aussitôt");
  r.bind(k, "eglDestroySync", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLSync;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t display = required_handle(rt, a.h(0)), sync = required_handle(rt, a.h(1));
    if (!core_display_ok(display) || !core_sync_ok(sync)) return rt::ret_bool(false);
    syncs().remove(sync);
    return rt::ret_bool(true);
  });
  r.bind(k, "eglClientWaitSync", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLSync;IJ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t display = required_handle(rt, a.h(0)), sync = required_handle(rt, a.h(1));
    return rt::ret_int(core_display_ok(display) && core_sync_ok(sync) ? kConditionSatisfied : 0);
  });
  r.bind(k, "eglWaitSync", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLSync;I)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t display = required_handle(rt, a.h(0)), sync = required_handle(rt, a.h(1));
    return rt::ret_bool(core_display_ok(display) && core_wait_sync(sync, a.i32(2)));
  });
  r.bind(k, "eglGetSyncAttrib", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLSync;I[JI)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t display = required_handle(rt, a.h(0)), sync = required_handle(rt, a.h(1));
    bool room = !long_elements(rt, a.h(3), a.i32(4), "value == null").empty();
    int64_t value = 0;
    if (!core_display_ok(display) || !core_sync_attribute(sync, a.i32(2), value)) return rt::ret_bool(false);
    if (!room) rt.throw_new("Ljava/lang/IllegalArgumentException;", "length - offset < 1 < needed");  // AOSP writes past the end
    std::memcpy(rt.array(a.h(3), "long[]").data.data() + size_t(a.i32(4)) * 8, &value, sizeof value);
    return rt::ret_bool(true);
  });
  r.bind(k, "eglGetPlatformDisplay", "(IJ[JI)Landroid/opengl/EGLDisplay;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    long_elements(rt, a.h(3), a.i32(4), "attrib_list == null");
    int64_t display = 0;
    if (a.i32(0) != kPlatformAndroid || a.i64(1) != 0) {
      fail(kEglBadParameter);
    } else if (gl::available()) {
      display = kDisplay;
    }
    return rt::ret_obj(new_impl(rt, kDisplayCls, display));
  });
  r.bind(k, "eglCreatePlatformWindowSurface",
         "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLConfig;Ljava/nio/Buffer;[JI)Landroid/opengl/EGLSurface;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int64_t display = required_handle(rt, a.h(0));
           required_handle(rt, a.h(1));
           if (a.h(2) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;", "native_window == null");
           long_elements(rt, a.h(3), a.i32(4), "attrib_list == null");
           if (core_display_ok(display)) fail(kEglBadNativeWindow);
           return rt::ret_obj(new_impl(rt, kSurfaceCls, 0));
         }, S::kUnsupported, "ANativeWindow dans un tampon : EGL_BAD_NATIVE_WINDOW (EGL14 prend la Surface)");
  r.bind(k, "eglCreatePlatformPixmapSurface",
         "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLConfig;Ljava/nio/Buffer;[JI)Landroid/opengl/EGLSurface;",
         [](Runtime& rt, NativeArgs&) -> uint64_t {
           rt.throw_new("Ljava/lang/UnsupportedOperationException;", "eglCreatePlatformPixmapSurface");
         }, S::kUnsupported, "refusée par AOSP aussi");
  // EGL_KHR_image_base is not announced: no source of an image is known.
  r.bind(k, "eglCreateImage", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLContext;IJ[JI)Landroid/opengl/EGLImage;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int64_t display = required_handle(rt, a.h(0));
           required_handle(rt, a.h(1));
           long_elements(rt, a.h(5), a.i32(6), "attrib_list == null");
           if (core_display_ok(display)) fail(kEglBadParameter);
           rt::Class* c = rt.find_class("Landroid/opengl/EGL15;");
           rt::Field* f = c->declared_field("EGL_NO_IMAGE", "Landroid/opengl/EGLImage;");
           return rt::ret_obj(f ? Handle(c->statics.at(f->slot)) : kNull);
         }, S::kUnsupported, "images EGL non prises en charge : EGL_NO_IMAGE, EGL_BAD_PARAMETER");
  r.bind(k, "eglDestroyImage", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLImage;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t display = required_handle(rt, a.h(0));
    required_handle(rt, a.h(1));
    if (core_display_ok(display)) fail(kEglBadParameter);  // no image exists
    return rt::ret_bool(false);
  });
}

// android.opengl.EGLExt (android_opengl_EGLExt.cpp).
void register_egl_ext(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* k = "Landroid/opengl/EGLExt;";
  r.bind(k, "_nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // The timestamp of the next buffer of a window.
  r.bind(k, "eglPresentationTimeANDROID", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLSurface;J)Z",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int64_t display = required_handle(rt, a.h(0)), surface = required_handle(rt, a.h(1));
           if (!core_display_ok(display)) return rt::ret_bool(false);
           auto s = egl_surfaces().get(surface);
           if (!s || !s->window) return fail(kEglBadSurface);
           return rt::ret_bool(true);
         }, S::kPartial, "heure acceptée ; l'image est montrée dès eglSwapBuffers, sans horodatage");
  // EGL_ANDROID_native_fence_sync is not announced and no fence here has a descriptor:
  // EGL_NO_NATIVE_FENCE_FD_ANDROID, of which EGLExt makes an empty SyncFence.
  r.bind(k, "eglDupNativeFenceFDANDROIDImpl", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLSync;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int64_t display = required_handle(rt, a.h(0)), sync = required_handle(rt, a.h(1));
           if (core_display_ok(display) && core_sync_ok(sync)) fail(kEglBadParameter);
           return rt::ret_int(-1);
         });
  r.bind(k, "eglGetNativeClientBufferANDROID", "(Landroid/hardware/HardwareBuffer;)J", [](Runtime&, NativeArgs&) -> uint64_t {
    return fail_long(kEglBadParameter);
  }, S::kUnsupported, "HardwareBuffer sans tampon GPU : EGL_BAD_PARAMETER");
}

}  // namespace

void register_framework_egl(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* egl = "Lcom/google/android/gles_jni/EGLImpl;";
  const char* D = "Ljavax/microedition/khronos/egl/EGLDisplay;";
  const char* C = "Ljavax/microedition/khronos/egl/EGLConfig;";
  const char* X = "Ljavax/microedition/khronos/egl/EGLContext;";
  const char* F = "Ljavax/microedition/khronos/egl/EGLSurface;";
  auto sig = [](std::initializer_list<const char*> parts) {
    std::string s;
    for (const char* p : parts) s += p;
    return s;
  };
  const char* config_impl = "Lcom/google/android/gles_jni/EGLConfigImpl;";
  r.bind(egl, "_nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // GLImpl (GL10 and its extensions, ES 1.x): only its class initialisation (EGLContext's GL).
  r.bind("Lcom/google/android/gles_jni/GLImpl;", "_nativeClassInit", "()V",
         [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(egl, "getInitCount", sig({"(", D, ")I"}), [](Runtime&, NativeArgs&) -> uint64_t {
    std::lock_guard<std::mutex> guard(g_display_lock);
    return rt::ret_int(g_init_count);
  });
  r.bind(egl, "eglGetError", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    int32_t e = g_egl_error;
    g_egl_error = kEglSuccess;  // eglGetError resets the error of the thread
    return rt::ret_int(e);
  });
  // The default display, if the host has an OpenGL driver (EGL_NO_DISPLAY otherwise).
  r.bind(egl, "_eglGetDisplay", "(Ljava/lang/Object;)J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(gl::available() ? kDisplay : 0);
  }, S::kPartial, "OpenGL du pilote (ADR-014) ; EGL_NO_DISPLAY sans pilote");
  r.bind(egl, "eglInitialize", sig({"(", D, "[I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!core_initialize(long_field_of(rt, a.h(1), "mEGLDisplay"))) return rt::ret_bool(false);
    if (a.h(2) != kNull) {
      rt::ArrayObject& v = rt.array(a.h(2), "int[]");
      if (v.length < 2) rt.throw_new("Ljava/lang/IllegalArgumentException;", "major_minor.length < 2");
      const int32_t version[2] = {1, 4};
      std::memcpy(v.data.data(), version, sizeof version);
    }
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglTerminate", sig({"(", D, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(core_terminate(long_field_of(rt, a.h(1), "mEGLDisplay")));
  });
  r.bind(egl, "eglQueryString", sig({"(", D, "I)Ljava/lang/String;"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_obj(kNull);
    const char* v = core_query_string(a.i32(2));
    return rt::ret_obj(v ? rt.new_string_utf8(v) : kNull);
  });
  r.bind(egl, "eglGetConfigs", sig({"(", D, "[", C, "I[I)Z"}), [config_impl](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    fill_configs(rt, core_all_configs(), a.h(2), 0, a.i32(3), a.h(4), 0, config_impl);
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglChooseConfig", sig({"(", D, "[I[", C, "I[I)Z"}), [config_impl](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    std::vector<std::pair<int32_t, int32_t>> wanted;
    require_attributes(rt, a.h(2), wanted);
    fill_configs(rt, core_choose(wanted), a.h(3), 0, a.i32(4), a.h(5), 0, config_impl);
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglGetConfigAttrib", sig({"(", D, C, "I[I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    const Config* c = config_of(long_field_of(rt, a.h(2), "mEGLConfig"));
    if (!c) return fail(kEglBadConfig);
    int32_t v = attribute_of(*c, a.i32(3));
    if (v == -1) return fail(kEglBadAttribute);
    write_int(rt, a.h(4), v);
    return rt::ret_bool(true);
  });
  r.bind(egl, "_eglCreateContext", sig({"(", D, C, X, "[I)J"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_long(0);
    std::vector<std::pair<int32_t, int32_t>> attribs;
    require_attributes(rt, a.h(4), attribs);
    return rt::ret_long(core_create_context(long_field_of(rt, a.h(2), "mEGLConfig"),
                                            long_field_of(rt, a.h(3), "mEGLContext"), attribs));
  }, S::kPartial, "contexte OpenGL 4.3 du pilote (ADR-014)");
  r.bind(egl, "_eglCreateWindowSurface", sig({"(", D, C, "Ljava/lang/Object;[I)J"}),
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (!display_ok(rt, a.h(1))) return rt::ret_long(0);
           return rt::ret_long(core_create_window(long_field_of(rt, a.h(2), "mEGLConfig"), native_surface_of(rt, a.h(3))));
         }, S::kPartial, "framebuffer de l'hôte relu dans la Surface à chaque eglSwapBuffers");
  r.bind(egl, "_eglCreateWindowSurfaceTexture", sig({"(", D, C, "Ljava/lang/Object;[I)J"}),
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (!display_ok(rt, a.h(1))) return rt::ret_long(0);
           return fail_long(kEglBadNativeWindow);  // a SurfaceTexture: ADR-014, GL2
         }, S::kPartial, "SurfaceTexture non prise en charge (ADR-014, GL2)");
  r.bind(egl, "_eglCreatePbufferSurface", sig({"(", D, C, "[I)J"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_long(0);
    std::vector<std::pair<int32_t, int32_t>> attribs;
    require_attributes(rt, a.h(3), attribs);
    return rt::ret_long(core_create_pbuffer(long_field_of(rt, a.h(2), "mEGLConfig"), attribs));
  });
  r.bind(egl, "_eglCreatePixmapSurface", sig({"(", F, D, C, "Ljava/lang/Object;[I)V"}),
         [](Runtime&, NativeArgs&) -> uint64_t {
           g_egl_error = kEglBadMatch;  // no native pixmap on Android either
           return 0;
         });
  r.bind(egl, "eglMakeCurrent", sig({"(", D, F, F, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return rt::ret_bool(core_make_current(long_field_of(rt, a.h(2), "mEGLSurface"), long_field_of(rt, a.h(3), "mEGLSurface"),
                                          long_field_of(rt, a.h(4), "mEGLContext")));
  });
  r.bind(egl, "_eglGetCurrentContext", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(t_current_context); });
  r.bind(egl, "_eglGetCurrentDisplay", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(t_current_context ? kDisplay : 0);
  });
  r.bind(egl, "_eglGetCurrentSurface", "(I)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_long(a.i32(1) == kRead ? t_current_read : t_current_draw);
  });
  r.bind(egl, "eglQueryContext", sig({"(", D, X, "I[I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    int32_t v = 0;
    if (!core_query_context(long_field_of(rt, a.h(2), "mEGLContext"), a.i32(3), v)) return rt::ret_bool(false);
    write_int(rt, a.h(4), v);
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglQuerySurface", sig({"(", D, F, "I[I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    int32_t v = 0;
    if (!core_query_surface(long_field_of(rt, a.h(2), "mEGLSurface"), a.i32(3), v)) return rt::ret_bool(false);
    write_int(rt, a.h(4), v);
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglSwapBuffers", sig({"(", D, F, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return rt::ret_bool(core_swap(rt, long_field_of(rt, a.h(2), "mEGLSurface")));
  }, S::kPartial, "image relue (glReadPixels) et postée dans la file de la Surface");
  r.bind(egl, "eglDestroyContext", sig({"(", D, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return rt::ret_bool(core_destroy_context(long_field_of(rt, a.h(2), "mEGLContext")));
  });
  r.bind(egl, "eglDestroySurface", sig({"(", D, F, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return rt::ret_bool(core_destroy_surface(long_field_of(rt, a.h(2), "mEGLSurface")));
  });
  r.bind(egl, "eglCopyBuffers", sig({"(", D, F, "Ljava/lang/Object;)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return fail(kEglBadMatch);  // no native pixmap
  });
  r.bind(egl, "eglReleaseThread", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    core_release_thread();
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglWaitGL", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(egl, "eglWaitNative", "(ILjava/lang/Object;)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  register_egl14(r);
  register_egl15(r);
  register_egl_ext(r);
}

}  // namespace aa::bridge
