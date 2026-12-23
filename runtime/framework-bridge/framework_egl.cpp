// com.google.android.gles_jni.EGLImpl (javax.microedition.khronos.egl, EGL 1.0 of JSR 239, which
// GLSurfaceView uses) over the host's OpenGL (ADR-014, gl_host.h), as
// com_google_android_gles_jni_EGLImpl.cpp over libEGL: one display, a few configurations,
// contexts of OpenGL 4.3 serving GLES 2.0 and 3.0, window surfaces whose eglSwapBuffers posts the
// read-back image to the Android Surface's buffer queue, pbuffers. Without a hardware OpenGL
// driver it behaves as Android's libEGL when no driver loads: eglGetDisplay answers
// EGL_NO_DISPLAY and every call on a display fails with EGL_BAD_DISPLAY (microG's
// DeviceConfiguration then lists no GL extension).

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
                  kClientApis = 0x308D, kRecordableAndroid = 0x3142, kFramebufferTargetAndroid = 0x3147,
                  kDontCare = -1;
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

// Kind tags: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<EglContext>& contexts() {
  static auto* t = new HandleTable<EglContext>(0x113C);  // never destroyed
  return *t;
}

HandleTable<EglSurface>& egl_surfaces() {
  static auto* t = new HandleTable<EglSurface>(0x113D);  // never destroyed
  return *t;
}

std::mutex g_display_lock;
int32_t g_init_count = 0;  // eglInitialize calls not yet terminated (getInitCount)

constexpr int64_t kDisplay = 1;

int64_t long_field_of(Runtime& rt, Handle object, const char* name) {
  if (object == kNull) return 0;
  rt::Object& o = rt.nonnull(object, "EGL");
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f) return 0;
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

bool display_ok(Runtime& rt, Handle display) {
  if (long_field_of(rt, display, "mEGLDisplay") != kDisplay) {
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

// The (attribute, value) pairs of an attribute list ended by EGL_NONE; false if it is malformed.
bool attributes(Runtime& rt, Handle list, std::vector<std::pair<int32_t, int32_t>>& out) {
  if (list == kNull) return true;
  rt::ArrayObject& a = rt.array(list, "int[]");
  const auto* v = reinterpret_cast<const int32_t*>(a.data.data());
  for (uint32_t i = 0; i < a.length; i += 2) {
    if (v[i] == kNone) return true;
    if (i + 1 >= a.length) return false;
    out.emplace_back(v[i], v[i + 1]);
  }
  return false;
}

void require_attributes(Runtime& rt, Handle list, std::vector<std::pair<int32_t, int32_t>>& out) {
  if (!attributes(rt, list, out)) rt.throw_new("Ljava/lang/IllegalArgumentException;", "attrib_list must contain EGL_NONE!");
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

void write_int(Runtime& rt, Handle array, int32_t value) {
  if (array == kNull) return;
  rt::ArrayObject& a = rt.array(array, "int[]");
  if (a.length < 1) rt.throw_new("Ljava/lang/IllegalArgumentException;", "length - offset < 1");
  std::memcpy(a.data.data(), &value, sizeof value);
}

// eglGetConfigs, eglChooseConfig: EGLConfigImpl objects into the array (null: only the count).
void fill_configs(Runtime& rt, const std::vector<const Config*>& found, Handle configs, int32_t size, Handle count) {
  int32_t n = int32_t(found.size());
  if (configs != kNull) {
    uint32_t length = rt.array(configs, "EGLConfig[]").length;
    if (size < 0 || uint32_t(size) > length) rt.throw_new("Ljava/lang/IllegalArgumentException;", "length - offset < config_size");
    n = std::min(n, size);
    for (int32_t i = 0; i < n; ++i) {
      Handle c = new_impl(rt, "Lcom/google/android/gles_jni/EGLConfigImpl;", found[size_t(i)]->id);
      std::memcpy(rt.array(configs, "EGLConfig[]").data.data() + size_t(i) * 4, &c, 4);
    }
  }
  write_int(rt, count, n);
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
    if (long_field_of(rt, a.h(1), "mEGLDisplay") != kDisplay || !gl::available()) return fail(kEglBadDisplay);
    if (a.h(2) != kNull) {
      rt::ArrayObject& v = rt.array(a.h(2), "int[]");
      if (v.length < 2) rt.throw_new("Ljava/lang/IllegalArgumentException;", "major_minor.length < 2");
      const int32_t version[2] = {1, 4};
      std::memcpy(v.data.data(), version, sizeof version);
    }
    std::lock_guard<std::mutex> guard(g_display_lock);
    ++g_init_count;
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglTerminate", sig({"(", D, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (long_field_of(rt, a.h(1), "mEGLDisplay") != kDisplay) return fail(kEglBadDisplay);
    std::lock_guard<std::mutex> guard(g_display_lock);
    g_init_count = 0;
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglQueryString", sig({"(", D, "I)Ljava/lang/String;"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_obj(kNull);
    switch (a.i32(2)) {
      case kVendor: return rt::ret_obj(rt.new_string_utf8("Android"));
      case kVersion: return rt::ret_obj(rt.new_string_utf8("1.4 Android META-EGL"));
      case kExtensions:
        return rt::ret_obj(rt.new_string_utf8("EGL_KHR_create_context EGL_KHR_surfaceless_context "
                                              "EGL_ANDROID_recordable EGL_ANDROID_framebuffer_target"));
      case kClientApis: return rt::ret_obj(rt.new_string_utf8("OpenGL_ES"));
      default: fail(kEglBadParameter); return rt::ret_obj(kNull);
    }
  });
  r.bind(egl, "eglGetConfigs", sig({"(", D, "[", C, "I[I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    std::vector<const Config*> all;
    for (const Config& c : kConfigs) all.push_back(&c);
    fill_configs(rt, all, a.h(2), a.i32(3), a.h(4));
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglChooseConfig", sig({"(", D, "[I[", C, "I[I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    std::vector<std::pair<int32_t, int32_t>> wanted;
    require_attributes(rt, a.h(2), wanted);
    std::vector<const Config*> found;
    for (const Config& c : kConfigs) {
      if (matches(c, wanted)) found.push_back(&c);
    }
    fill_configs(rt, found, a.h(3), a.i32(4), a.h(5));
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
    const Config* c = config_of(long_field_of(rt, a.h(2), "mEGLConfig"));
    if (!c) return fail_long(kEglBadConfig);
    std::vector<std::pair<int32_t, int32_t>> attribs;
    require_attributes(rt, a.h(4), attribs);
    auto e = std::make_shared<EglContext>();
    e->config = c->id;
    for (auto [k, v] : attribs) {
      if (k == kContextClientVersion) e->client_version = v;
    }
    std::shared_ptr<gl::Context> share;
    if (int64_t s = long_field_of(rt, a.h(3), "mEGLContext")) {
      auto shared = contexts().get(s);
      if (!shared) return fail_long(kEglBadContext);
      share = shared->context;
    }
    e->context = gl::create_context(share, e->client_version);
    if (!e->context) return fail_long(kEglBadAlloc);
    return rt::ret_long(contexts().add(std::move(e)));
  }, S::kPartial, "contexte OpenGL 4.3 du pilote (ADR-014)");
  r.bind(egl, "_eglCreateWindowSurface", sig({"(", D, C, "Ljava/lang/Object;[I)J"}),
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (!display_ok(rt, a.h(1))) return rt::ret_long(0);
           const Config* c = config_of(long_field_of(rt, a.h(2), "mEGLConfig"));
           if (!c) return fail_long(kEglBadConfig);
           int64_t native = native_surface_of(rt, a.h(3));
           int32_t w = 0, h = 0;
           if (!native || !native_surface_size(native, w, h)) return fail_long(kEglBadNativeWindow);
           auto s = std::make_shared<EglSurface>();
           s->config = c->id;
           s->window = true;
           s->native_surface = native;
           s->surface = gl::create_surface(w, h, c->depth > 0 || c->stencil > 0);
           return rt::ret_long(egl_surfaces().add(std::move(s)));
         }, S::kPartial, "framebuffer de l'hôte relu dans la Surface à chaque eglSwapBuffers");
  r.bind(egl, "_eglCreateWindowSurfaceTexture", sig({"(", D, C, "Ljava/lang/Object;[I)J"}),
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (!display_ok(rt, a.h(1))) return rt::ret_long(0);
           return fail_long(kEglBadNativeWindow);  // a SurfaceTexture: ADR-014, GL2
         }, S::kPartial, "SurfaceTexture non prise en charge (ADR-014, GL2)");
  r.bind(egl, "_eglCreatePbufferSurface", sig({"(", D, C, "[I)J"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_long(0);
    const Config* c = config_of(long_field_of(rt, a.h(2), "mEGLConfig"));
    if (!c) return fail_long(kEglBadConfig);
    std::vector<std::pair<int32_t, int32_t>> attribs;
    require_attributes(rt, a.h(3), attribs);
    int32_t w = 0, h = 0;
    for (auto [k, v] : attribs) {
      if (k == kWidth) w = v;
      if (k == kHeight) h = v;
    }
    auto s = std::make_shared<EglSurface>();
    s->config = c->id;
    s->surface = gl::create_surface(std::max(1, w), std::max(1, h), c->depth > 0 || c->stencil > 0);
    return rt::ret_long(egl_surfaces().add(std::move(s)));
  });
  r.bind(egl, "_eglCreatePixmapSurface", sig({"(", F, D, C, "Ljava/lang/Object;[I)V"}),
         [](Runtime&, NativeArgs&) -> uint64_t {
           g_egl_error = kEglBadMatch;  // no native pixmap on Android either
           return 0;
         });
  r.bind(egl, "eglMakeCurrent", sig({"(", D, F, F, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    int64_t draw = long_field_of(rt, a.h(2), "mEGLSurface"), read = long_field_of(rt, a.h(3), "mEGLSurface");
    int64_t ctx = long_field_of(rt, a.h(4), "mEGLContext");
    if (ctx == 0) {
      if (draw || read) return fail(kEglBadMatch);
      gl::make_current(nullptr, nullptr);
      t_current_context = t_current_draw = t_current_read = 0;
      return rt::ret_bool(true);
    }
    auto c = contexts().get(ctx);
    if (!c) return fail(kEglBadContext);
    std::shared_ptr<gl::Surface> target;
    if (draw) {
      auto s = egl_surfaces().get(draw);
      if (!s) return fail(kEglBadSurface);
      target = s->surface;
    }
    if (!gl::make_current(c->context, target)) return fail(kEglBadContext);
    t_current_context = ctx, t_current_draw = draw, t_current_read = read;
    return rt::ret_bool(true);
  });
  r.bind(egl, "_eglGetCurrentContext", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(t_current_context);
  });
  r.bind(egl, "_eglGetCurrentDisplay", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(t_current_context ? kDisplay : 0);
  });
  r.bind(egl, "_eglGetCurrentSurface", "(I)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    constexpr int32_t kRead = 0x305A;
    return rt::ret_long(a.i32(1) == kRead ? t_current_read : t_current_draw);
  });
  r.bind(egl, "eglQueryContext", sig({"(", D, X, "I[I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    auto c = contexts().get(long_field_of(rt, a.h(2), "mEGLContext"));
    if (!c) return fail(kEglBadContext);
    switch (a.i32(3)) {
      case kConfigId: write_int(rt, a.h(4), c->config); break;
      case kContextClientVersion: write_int(rt, a.h(4), c->client_version); break;
      case kRenderBuffer: write_int(rt, a.h(4), kBackBuffer); break;
      default: return fail(kEglBadAttribute);
    }
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglQuerySurface", sig({"(", D, F, "I[I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    auto s = egl_surfaces().get(long_field_of(rt, a.h(2), "mEGLSurface"));
    if (!s) return fail(kEglBadSurface);
    switch (a.i32(3)) {
      case kWidth: write_int(rt, a.h(4), gl::surface_width(*s->surface)); break;
      case kHeight: write_int(rt, a.h(4), gl::surface_height(*s->surface)); break;
      case kConfigId: write_int(rt, a.h(4), s->config); break;
      case kRenderBuffer: write_int(rt, a.h(4), kBackBuffer); break;
      default: return fail(kEglBadAttribute);
    }
    return rt::ret_bool(true);
  });
  // eglSwapBuffers: the image read back into the Android Surface's buffer queue, which the
  // compositor shows; the framebuffer then follows the window's size (a resized SurfaceView).
  r.bind(egl, "eglSwapBuffers", sig({"(", D, F, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    int64_t handle = long_field_of(rt, a.h(2), "mEGLSurface");
    auto s = egl_surfaces().get(handle);
    if (!s) return fail(kEglBadSurface);
    if (!s->window) return rt::ret_bool(true);  // a pbuffer has no back buffer to show
    if (handle != t_current_draw) return fail(kEglBadSurface);
    int32_t w = gl::surface_width(*s->surface), h = gl::surface_height(*s->surface);
    std::vector<uint32_t> pixels = gl::read_back(*s->surface);
    post_native_surface_frame(rt, s->native_surface, std::move(pixels), w, h);
    int32_t now_w = 0, now_h = 0;
    if (native_surface_size(s->native_surface, now_w, now_h) && (now_w != w || now_h != h)) {
      gl::resize_surface(*s->surface, now_w, now_h);
    }
    return rt::ret_bool(true);
  }, S::kPartial, "image relue (glReadPixels) et postée dans la file de la Surface");
  r.bind(egl, "eglDestroyContext", sig({"(", D, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    int64_t h = long_field_of(rt, a.h(2), "mEGLContext");
    if (!contexts().get(h)) return fail(kEglBadContext);
    contexts().remove(h);  // a context current somewhere lives on (shared_ptr) until released
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglDestroySurface", sig({"(", D, F, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    int64_t h = long_field_of(rt, a.h(2), "mEGLSurface");
    if (!egl_surfaces().get(h)) return fail(kEglBadSurface);
    egl_surfaces().remove(h);
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglCopyBuffers", sig({"(", D, F, "Ljava/lang/Object;)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return fail(kEglBadMatch);  // no native pixmap
  });
  r.bind(egl, "eglReleaseThread", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    gl::make_current(nullptr, nullptr);
    t_current_context = t_current_draw = t_current_read = 0;
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglWaitGL", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(egl, "eglWaitNative", "(ILjava/lang/Object;)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
}

}  // namespace aa::bridge
