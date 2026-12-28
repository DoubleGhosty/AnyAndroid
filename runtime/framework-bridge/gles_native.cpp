// libEGL.so, libGLESv2.so, libGLESv3.so, libGLESv1_CM.so and the ANativeWindow part of
// libandroid.so for the application's native code (ADR-014, GL3): the same EGL (egl_core.h) and the
// same OpenGL ES (gles_host.h) as the framework's bindings, so a context made by GLSurfaceView is
// the current one of the native code its Renderer calls. The functions take System V arguments, as
// the .so's of lib/x86_64 pass them; those of lib/arm64-v8a reach them through the translator, which
// converts their integer, floating-point and stack arguments alike. After Android's libEGL
// (frameworks/native/opengl/libs/EGL/eglApi.cpp, GLES2/gl2.cpp) and native_window.cpp.
//
// Native code runs without the runtime's lock: only what touches the runtime (posting a frame,
// the Java Surface of a window) takes it.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/log.h"
#include "dex-engine/jni.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/egl_core.h"
#include "framework-bridge/egl_image.h"
#include "framework-bridge/gl_host.h"
#include "framework-bridge/gles_host.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

using namespace egl;

namespace {

rt::Runtime* g_runtime = nullptr;

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

// --- OpenGL ES ---------------------------------------------------------------------------------------

void no_context(const char* name) {
  thread_local bool logged = false;
  if (logged) return;
  logged = true;
  aa::log::print_error("E/libEGL: call to OpenGL ES API with no current context (logged once per thread) (%s)\n", name);
}

void no_function(const char* name) {
  aa::log::print_error("E/libEGL: called unimplemented OpenGL ES API (%s)\n", name);
}

template <typename R>
R nothing() {
  if constexpr (!std::is_void_v<R>) return R{};
}

#define AA_GL(R, name, params, args)                                   \
  R AA_SYSV es_##name params {                                         \
    if (!gl::current_context()) return no_context(#name), nothing<R>(); \
    static constinit gl::GlProc<R(*) params> f(#name);                 \
    if (!f) return no_function(#name), nothing<R>();                   \
    return f args;                                                     \
  }
#include "framework-bridge/gles_native_generated.inc"
// GL_OES_EGL_image, which is in none of the headers the generator reads.
AA_GL(void, glEGLImageTargetTexture2DOES, (uint32_t target, void* image), (target, image))
AA_GL(void, glEGLImageTargetRenderbufferStorageOES, (uint32_t target, void* image), (target, image))
#undef AA_GL

// The debug callback is the application's: the driver calls one of ours, with the host's calling
// convention, which calls it.
using DebugCallback = void(AA_SYSV*)(uint32_t source, uint32_t type, uint32_t id, uint32_t severity, int32_t length,
                                     const char* message, const void* user);
struct DebugTarget {
  DebugCallback callback;
  const void* user;
};
void debug_message(uint32_t source, uint32_t type, uint32_t id, uint32_t severity, int32_t length, const char* message,
                   const void* user) {
  const auto* target = static_cast<const DebugTarget*>(user);
  target->callback(source, type, id, severity, length, message, target->user);
}
void AA_SYSV es_glDebugMessageCallback(DebugCallback callback, const void* user) {
  if (!gl::current_context()) return no_context("glDebugMessageCallback");
  static constinit gl::GlProc<void (*)(decltype(&debug_message), const void*)> f("glDebugMessageCallback");
  if (!f) return no_function("glDebugMessageCallback");
  if (!callback) return f(nullptr, nullptr);
  // Kept for the process: the driver may still hold the previous one in another context.
  static std::mutex lock;
  static auto* targets = new std::map<std::pair<DebugCallback, const void*>, DebugTarget>;
  std::lock_guard<std::mutex> guard(lock);
  auto it = targets->try_emplace({callback, user}, DebugTarget{callback, user}).first;
  f(&debug_message, &it->second);
}

void AA_SYSV es_glGetVertexAttribPointerv(uint32_t index, uint32_t name, void** pointer) {
  if (!gl::current_context()) return no_context("glGetVertexAttribPointerv");
  static constinit gl::GlProc<void (*)(uint32_t, uint32_t, void**)> f("glGetVertexAttribPointerv");
  if (!f) return no_function("glGetVertexAttribPointerv");
  f(index, name, pointer);
}

// --- ANativeWindow ------------------------------------------------------------------------------------

constexpr int32_t kBadValue = -22, kInvalidOperation = -38;  // status_t: -EINVAL, -ENOSYS
constexpr int32_t kRgba8888 = 1, kRgbx8888 = 2, kRgb565 = 4;  // AHARDWAREBUFFER_FORMAT_*

// The window of an Android Surface. One object per Surface, as on Android, where the Surface is
// the window: two ANativeWindow_fromSurface of a Surface give the same pointer.
struct NativeWindow {
  int64_t surface = 0;  // the Surface's native object, one reference of it held
  int32_t refs = 0;     // of native code, guarded by g_windows_lock
  std::mutex lock;
  int32_t format = kRgba8888;
  std::shared_ptr<WindowGeometry> geometry = std::make_shared<WindowGeometry>();
  // ANativeWindow_lock: the pixels in `format`, kept from one frame to the next.
  bool locked = false;
  int32_t locked_width = 0, locked_height = 0, locked_format = 0;
  std::vector<uint8_t> pixels;
};

struct WindowBuffer {  // ANativeWindow_Buffer
  int32_t width, height, stride, format;
  void* bits;
  uint32_t reserved[6];
};
struct Rect {  // ARect
  int32_t left, top, right, bottom;
};

std::mutex g_windows_lock;
std::map<int64_t, NativeWindow*>& windows() {
  static auto* m = new std::map<int64_t, NativeWindow*>;  // never destroyed
  return *m;
}

// Under the runtime's lock. No C++ exception may cross the native frames that called us: one that
// ends `work` (the runtime shuts down) leaves the call unfinished.
void with_runtime(const std::function<void()>& work) {
  if (!g_runtime) return work();  // native code tested on its own
  try {
    rt::NativeAccess access(*g_runtime);
    work();
  } catch (...) {
  }
}

int64_t surface_field(JNIEnv* e, jobject surface) {
  const JNINativeInterface* f = e->functions;
  jclass cls = f->FindClass(e, "android/view/Surface");
  if (!cls) {
    f->ExceptionClear(e);
    return 0;
  }
  int64_t native = 0;
  if (f->IsInstanceOf(e, surface, cls)) {
    if (jfieldID id = f->GetFieldID(e, cls, "mNativeObject", "J")) native = f->GetLongField(e, surface, id);
  }
  f->DeleteLocalRef(e, cls);
  return native;
}

NativeWindow* window_of(int64_t native);

NativeWindow* AA_SYSV aw_from_surface(JNIEnv* env, jobject surface) {
  if (!env || !surface) return nullptr;
  return window_of(surface_field(env, surface));
}

NativeWindow* window_of(int64_t native) {
  if (native == 0) return nullptr;  // released, or not a Surface
  std::lock_guard<std::mutex> guard(g_windows_lock);
  auto it = windows().find(native);
  if (it == windows().end()) {
    if (!retain_native_surface(native)) return nullptr;
    auto* w = new NativeWindow;
    w->surface = native;
    if (auto consumer = native_surface_consumer(native)) w->format = consumer->window_format();
    it = windows().emplace(native, w).first;
  }
  ++it->second->refs;
  return it->second;
}

jobject AA_SYSV aw_to_surface(JNIEnv* env, NativeWindow* w) {
  if (!env || !w) return nullptr;
  // android_view_Surface_createFromSurface: a Java Surface with its own reference.
  const JNINativeInterface* f = env->functions;
  jclass cls = f->FindClass(env, "android/view/Surface");
  jmethodID init = cls ? f->GetMethodID(env, cls, "<init>", "(J)V") : nullptr;
  if (!init || !retain_native_surface(w->surface)) return nullptr;
  jvalue arg;
  arg.j = w->surface;
  jobject surface = f->NewObjectA(env, cls, init, &arg);
  if (!surface) with_runtime([&] { release_native_surface(w->surface); });
  f->DeleteLocalRef(env, cls);
  return surface;
}

void AA_SYSV aw_acquire(NativeWindow* w) {
  if (!w) return;
  std::lock_guard<std::mutex> guard(g_windows_lock);
  ++w->refs;
}

void AA_SYSV aw_release(NativeWindow* w) {
  if (!w) return;
  {
    std::lock_guard<std::mutex> guard(g_windows_lock);
    if (--w->refs > 0) return;
    windows().erase(w->surface);
  }
  with_runtime([&] { release_native_surface(w->surface); });
  delete w;
}

// The size of the window's next buffers.
bool window_size(NativeWindow* w, int32_t& width, int32_t& height) {
  if (!w || !native_surface_size(w->surface, width, height)) return false;
  if (w->geometry->width > 0 && w->geometry->height > 0) width = w->geometry->width, height = w->geometry->height;
  return true;
}

int32_t AA_SYSV aw_width(NativeWindow* w) {
  int32_t width = 0, height = 0;
  return window_size(w, width, height) ? width : kBadValue;
}
int32_t AA_SYSV aw_height(NativeWindow* w) {
  int32_t width = 0, height = 0;
  return window_size(w, width, height) ? height : kBadValue;
}
int32_t AA_SYSV aw_format(NativeWindow* w) {
  if (!w) return kBadValue;
  std::lock_guard<std::mutex> guard(w->lock);
  return w->format;
}

int32_t AA_SYSV aw_set_geometry(NativeWindow* w, int32_t width, int32_t height, int32_t format) {
  if (!w || width < 0 || height < 0 || (width == 0) != (height == 0)) return kBadValue;
  std::lock_guard<std::mutex> guard(w->lock);
  w->format = format == 0 ? kRgba8888 : format;
  w->geometry->width = width, w->geometry->height = height;
  return 0;
}

int32_t AA_SYSV aw_set_transform(NativeWindow* w, int32_t transform) {
  // Only the identity: the compositor draws a frame as it is.
  return !w ? kBadValue : transform == 0 ? 0 : kInvalidOperation;
}
int32_t AA_SYSV aw_set_data_space(NativeWindow* w, int32_t) { return w ? 0 : kBadValue; }
int32_t AA_SYSV aw_data_space(NativeWindow* w) { return w ? 0 : kBadValue; }
int32_t AA_SYSV aw_set_frame_rate(NativeWindow* w, float rate, int8_t compatibility) {
  return !w || !(rate >= 0) || compatibility < 0 || compatibility > 1 ? kBadValue : 0;
}
int32_t AA_SYSV aw_set_frame_rate_strategy(NativeWindow* w, float rate, int8_t compatibility, int8_t strategy) {
  return strategy < 0 || strategy > 1 ? kBadValue : aw_set_frame_rate(w, rate, compatibility);
}
void AA_SYSV aw_allocate(NativeWindow*) {}

int32_t bytes_per_pixel(int32_t format) {
  switch (format) {
    case kRgba8888: case kRgbx8888: return 4;
    case kRgb565: return 2;
    default: return 0;
  }
}

int32_t AA_SYSV aw_lock(NativeWindow* w, WindowBuffer* out, Rect* dirty) {
  if (!w || !out) return kBadValue;
  int32_t width = 0, height = 0;
  if (!window_size(w, width, height)) return -19;  // -ENODEV: an abandoned queue (NO_INIT)
  std::lock_guard<std::mutex> guard(w->lock);
  if (w->locked) return kInvalidOperation;
  int32_t bpp = bytes_per_pixel(w->format);
  if (bpp == 0) return kBadValue;
  const bool same = w->locked_width == width && w->locked_height == height && w->locked_format == w->format;
  if (!same) {
    w->pixels.assign(size_t(width) * size_t(height) * size_t(bpp), 0);
    w->locked_width = width, w->locked_height = height, w->locked_format = w->format;
  }
  if (dirty) {
    // The previous frame is kept outside the dirty area; without one, all of it is dirty.
    if (!same || dirty->left >= dirty->right || dirty->top >= dirty->bottom) {
      *dirty = {0, 0, width, height};
    } else {
      *dirty = {std::max(dirty->left, 0), std::max(dirty->top, 0), std::min(dirty->right, width),
                std::min(dirty->bottom, height)};
    }
  }
  w->locked = true;
  *out = {width, height, width, w->format, w->pixels.data(), {}};
  return 0;
}

int32_t AA_SYSV aw_post(NativeWindow* w) {
  if (!w) return kBadValue;
  Frame frame;
  {
    std::lock_guard<std::mutex> guard(w->lock);
    if (!w->locked) return kInvalidOperation;
    w->locked = false;
    frame.native = w->surface;
    frame.width = w->locked_width, frame.height = w->locked_height;
    frame.pixels = std::make_shared<PixelBuffer>();
    std::vector<uint32_t>& pixels = frame.pixels->data;
    pixels.resize(size_t(frame.width) * size_t(frame.height));
    if (w->locked_format == kRgb565) {
      for (size_t i = 0; i < pixels.size(); ++i) {
        uint16_t p;
        std::memcpy(&p, &w->pixels[i * 2], 2);
        const uint32_t r = p >> 11, g = (p >> 5) & 0x3F, b = p & 0x1F;
        pixels[i] = 0xFF000000u | ((b << 3 | b >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (r << 3 | r >> 2);
      }
    } else {
      std::memcpy(pixels.data(), w->pixels.data(), w->pixels.size());
      if (w->locked_format == kRgbx8888) {
        for (uint32_t& p : pixels) p |= 0xFF000000u;
      }
    }
  }
  if (auto listeners = core_post(std::move(frame))) with_runtime([&] { listeners(*g_runtime); });
  return 0;
}

// --- EGL ------------------------------------------------------------------------------------------------
// Handles are pointers for native code: the 64-bit values of egl_core.h as they are.

using EglHandle = int64_t;
using EglBool = uint32_t;

EglBool as_bool(bool ok) { return ok ? 1 : 0; }
EglBool refused(int32_t error) { return EglBool(fail(error)); }

template <typename Int>
Attributes attributes(const Int* list) {
  Attributes out;
  for (; list && list[0] != kNone; list += 2) out.emplace_back(int32_t(list[0]), int32_t(list[1]));
  return out;
}

EglHandle AA_SYSV eg_GetDisplay(void* native) { return native ? 0 : core_get_display(); }
EglHandle AA_SYSV eg_GetPlatformDisplay(uint32_t platform, void* native, const intptr_t* attribs) {
  if (native) return EglHandle(fail(kEglBadParameter));
  if (platform != uint32_t(kPlatformAndroid)) return EglHandle(fail(kEglBadParameter));
  if (attribs && attribs[0] != kNone) return EglHandle(fail(kEglBadAttribute));
  return core_get_display();
}
EglBool AA_SYSV eg_Initialize(EglHandle display, int32_t* major, int32_t* minor) {
  if (!core_initialize(display)) return 0;
  if (major) *major = 1;
  if (minor) *minor = 4;
  return 1;
}
EglBool AA_SYSV eg_Terminate(EglHandle display) { return as_bool(core_terminate(display)); }
const char* AA_SYSV eg_QueryString(EglHandle display, int32_t name) {
  if (display == 0 && name == kExtensions) return kClientExtensions;
  return core_display_ok(display) ? core_query_string(name) : nullptr;
}
int32_t AA_SYSV eg_GetError() { return core_take_error(); }

EglBool give_configs(const std::vector<const Config*>& found, EglHandle* configs, int32_t size, int32_t* count) {
  if (!count) return refused(kEglBadParameter);
  int32_t n = int32_t(found.size());
  if (configs) {
    n = std::min(n, std::max(size, 0));
    for (int32_t i = 0; i < n; ++i) configs[i] = found[size_t(i)]->id;
  }
  *count = n;
  return 1;
}
EglBool AA_SYSV eg_GetConfigs(EglHandle display, EglHandle* configs, int32_t size, int32_t* count) {
  return core_display_ok(display) ? give_configs(core_all_configs(), configs, size, count) : 0;
}
EglBool AA_SYSV eg_ChooseConfig(EglHandle display, const int32_t* attribs, EglHandle* configs, int32_t size,
                                int32_t* count) {
  return core_display_ok(display) ? give_configs(core_choose(attributes(attribs)), configs, size, count) : 0;
}
EglBool AA_SYSV eg_GetConfigAttrib(EglHandle display, EglHandle config, int32_t attribute, int32_t* value) {
  if (!core_display_ok(display)) return 0;
  const Config* c = config_of(config);
  if (!c) return refused(kEglBadConfig);
  int32_t v = attribute_of(*c, attribute);
  if (v == -1) return refused(kEglBadAttribute);
  if (!value) return refused(kEglBadParameter);
  *value = v;
  return 1;
}

EglHandle AA_SYSV eg_CreateWindowSurface(EglHandle display, EglHandle config, NativeWindow* window, const int32_t*) {
  if (!core_display_ok(display)) return 0;
  if (!window) return EglHandle(fail(kEglBadNativeWindow));
  return core_create_window(config, window->surface, window->geometry);
}
EglHandle AA_SYSV eg_CreatePlatformWindowSurface(EglHandle display, EglHandle config, NativeWindow* window,
                                                 const intptr_t*) {
  return eg_CreateWindowSurface(display, config, window, nullptr);
}
EglHandle AA_SYSV eg_CreatePbufferSurface(EglHandle display, EglHandle config, const int32_t* attribs) {
  return core_display_ok(display) ? core_create_pbuffer(config, attributes(attribs)) : 0;
}
// No native pixmap on Android.
EglHandle AA_SYSV eg_CreatePixmapSurface(EglHandle display, EglHandle, void*, const int32_t*) {
  return core_display_ok(display) ? EglHandle(fail(kEglBadMatch)) : 0;
}
EglHandle AA_SYSV eg_CreatePlatformPixmapSurface(EglHandle display, EglHandle, void*, const intptr_t*) {
  return core_display_ok(display) ? EglHandle(fail(kEglBadParameter)) : 0;
}
EglHandle AA_SYSV eg_CreatePbufferFromClientBuffer(EglHandle display, uint32_t, void*, EglHandle, const int32_t*) {
  return core_display_ok(display) ? EglHandle(fail(kEglBadParameter)) : 0;  // OpenVG images only
}
EglBool AA_SYSV eg_DestroySurface(EglHandle display, EglHandle surface) {
  return as_bool(core_display_ok(display) && core_destroy_surface(surface));
}
EglBool AA_SYSV eg_QuerySurface(EglHandle display, EglHandle surface, int32_t attribute, int32_t* value) {
  int32_t v = 0;
  if (!core_display_ok(display) || !core_query_surface(surface, attribute, v)) return 0;
  if (!value) return refused(kEglBadParameter);
  *value = v;
  return 1;
}
EglBool AA_SYSV eg_SurfaceAttrib(EglHandle display, EglHandle, int32_t, int32_t) {
  return as_bool(core_display_ok(display));
}
// The configurations bind to no texture (EGL_BIND_TO_TEXTURE_*).
EglBool AA_SYSV eg_BindTexImage(EglHandle display, EglHandle, int32_t) {
  return core_display_ok(display) ? refused(kEglBadSurface) : 0;
}

EglHandle AA_SYSV eg_CreateContext(EglHandle display, EglHandle config, EglHandle share, const int32_t* attribs) {
  return core_display_ok(display) ? core_create_context(config, share, attributes(attribs)) : 0;
}
EglBool AA_SYSV eg_DestroyContext(EglHandle display, EglHandle context) {
  return as_bool(core_display_ok(display) && core_destroy_context(context));
}
EglBool AA_SYSV eg_QueryContext(EglHandle display, EglHandle context, int32_t attribute, int32_t* value) {
  int32_t v = 0;
  if (!core_display_ok(display) || !core_query_context(context, attribute, v)) return 0;
  if (!value) return refused(kEglBadParameter);
  *value = v;
  return 1;
}
EglBool AA_SYSV eg_MakeCurrent(EglHandle display, EglHandle draw, EglHandle read, EglHandle context) {
  // Releasing the context needs no initialized display.
  if (context == 0 && draw == 0 && read == 0 && display == kDisplay) return as_bool(core_make_current(0, 0, 0));
  return as_bool(core_display_ok(display) && core_make_current(draw, read, context));
}
EglHandle AA_SYSV eg_GetCurrentContext() { return core_current_context(); }
EglHandle AA_SYSV eg_GetCurrentDisplay() { return core_current_context() ? kDisplay : 0; }
EglHandle AA_SYSV eg_GetCurrentSurface(int32_t which) { return core_current_surface(which); }
EglBool AA_SYSV eg_ReleaseThread() {
  core_release_thread();
  return 1;
}
EglBool AA_SYSV eg_BindAPI(uint32_t api) { return api == uint32_t(kOpenGlEsApi) ? 1 : refused(kEglBadParameter); }
uint32_t AA_SYSV eg_QueryAPI() { return uint32_t(kOpenGlEsApi); }

EglBool AA_SYSV eg_WaitClient() {
  if (!core_current_context()) return 1;
  static constinit gl::GlProc<void (*)()> finish("glFinish");
  if (finish) finish();
  return 1;
}
EglBool AA_SYSV eg_WaitNative(int32_t) { return 1; }
EglBool AA_SYSV eg_CopyBuffers(EglHandle display, EglHandle, void*) {
  return core_display_ok(display) ? refused(0x300A) : 0;  // EGL_BAD_NATIVE_PIXMAP
}

EglBool AA_SYSV eg_SwapInterval(EglHandle display, int32_t interval) {
  return as_bool(core_display_ok(display) && core_swap_interval(interval));
}
EglBool AA_SYSV eg_SwapBuffers(EglHandle display, EglHandle surface) {
  return as_bool(core_display_ok(display) && core_swap(*g_runtime, surface));
}
EglBool AA_SYSV eg_SwapBuffersWithDamage(EglHandle display, EglHandle surface, const int32_t*, int32_t) {
  return eg_SwapBuffers(display, surface);  // the damage is a hint
}
EglBool AA_SYSV eg_PresentationTime(EglHandle display, EglHandle surface, int64_t nanos) {
  return as_bool(core_display_ok(display) && core_presentation_time(surface, nanos));
}

EglHandle AA_SYSV eg_CreateSync(EglHandle display, uint32_t type, const intptr_t* attribs) {
  return core_display_ok(display) ? core_create_sync(int32_t(type), attribs && attribs[0] != kNone) : 0;
}
EglHandle AA_SYSV eg_CreateSyncKHR(EglHandle display, uint32_t type, const int32_t* attribs) {
  return core_display_ok(display) ? core_create_sync(int32_t(type), attribs && attribs[0] != kNone) : 0;
}
EglBool AA_SYSV eg_DestroySync(EglHandle display, EglHandle sync) {
  return as_bool(core_display_ok(display) && core_destroy_sync(sync));
}
int32_t AA_SYSV eg_ClientWaitSync(EglHandle display, EglHandle sync, int32_t, uint64_t) {
  return core_display_ok(display) && core_sync_ok(sync) ? kConditionSatisfied : 0;
}
int32_t AA_SYSV eg_WaitSync(EglHandle display, EglHandle sync, int32_t flags) {
  return core_display_ok(display) && core_wait_sync(sync, flags) ? 1 : 0;
}
template <typename Int>
EglBool AA_SYSV eg_GetSyncAttrib(EglHandle display, EglHandle sync, int32_t attribute, Int* value) {
  int64_t v = 0;
  if (!core_display_ok(display)) return 0;
  if (!value) return refused(kEglBadParameter);
  if (!core_sync_attribute(sync, attribute, v)) return 0;
  *value = Int(v);
  return 1;
}

// The attributes are EGLAttrib in EGL 1.5, EGLint in the extension.
template <typename Int>
EglHandle AA_SYSV eg_CreateImage(EglHandle display, EglHandle context, uint32_t target, void* buffer, const Int* attribs) {
  return core_display_ok(display) ? core_create_image(context, int32_t(target), buffer, attributes(attribs)) : 0;
}
EglBool AA_SYSV eg_DestroyImage(EglHandle display, EglHandle image) {
  return as_bool(core_display_ok(display) && core_destroy_image(image));
}
void* AA_SYSV eg_GetNativeClientBuffer(const void* buffer) {
  if (!known_buffer(buffer)) return fail(kEglBadParameter), nullptr;
  return const_cast<void*>(buffer);
}

void* AA_SYSV eg_GetProcAddress(const char* name);

using Symbols = std::unordered_map<std::string_view, void*>;

const Symbols& symbols() {
  static const auto* all = [] {
    auto* t = new Symbols;
#define AA_GL(R, name, params, args) (*t)[#name] = addr(&es_##name);
#include "framework-bridge/gles_native_generated.inc"
#undef AA_GL
    (*t)["glEGLImageTargetTexture2DOES"] = addr(&es_glEGLImageTargetTexture2DOES);
    (*t)["glEGLImageTargetRenderbufferStorageOES"] = addr(&es_glEGLImageTargetRenderbufferStorageOES);
    (*t)["glGetVertexAttribPointerv"] = addr(&es_glGetVertexAttribPointerv);
    (*t)["glDebugMessageCallback"] = (*t)["glDebugMessageCallbackKHR"] = addr(&es_glDebugMessageCallback);
#define AA_EGL(name) (*t)["egl" #name] = addr(&eg_##name);
    AA_EGL(GetDisplay) AA_EGL(GetPlatformDisplay) AA_EGL(Initialize) AA_EGL(Terminate) AA_EGL(QueryString)
    AA_EGL(GetError) AA_EGL(GetConfigs) AA_EGL(ChooseConfig) AA_EGL(GetConfigAttrib) AA_EGL(CreateWindowSurface)
    AA_EGL(CreatePlatformWindowSurface) AA_EGL(CreatePbufferSurface) AA_EGL(CreatePixmapSurface)
    AA_EGL(CreatePlatformPixmapSurface) AA_EGL(CreatePbufferFromClientBuffer) AA_EGL(DestroySurface)
    AA_EGL(QuerySurface) AA_EGL(SurfaceAttrib) AA_EGL(BindTexImage) AA_EGL(CreateContext) AA_EGL(DestroyContext)
    AA_EGL(QueryContext) AA_EGL(MakeCurrent) AA_EGL(GetCurrentContext) AA_EGL(GetCurrentDisplay)
    AA_EGL(GetCurrentSurface) AA_EGL(ReleaseThread) AA_EGL(BindAPI) AA_EGL(QueryAPI) AA_EGL(WaitClient)
    AA_EGL(WaitNative) AA_EGL(CopyBuffers) AA_EGL(SwapInterval) AA_EGL(SwapBuffers) AA_EGL(CreateSync)
    AA_EGL(CreateSyncKHR) AA_EGL(DestroySync) AA_EGL(ClientWaitSync) AA_EGL(WaitSync)
    AA_EGL(DestroyImage) AA_EGL(GetProcAddress)
#undef AA_EGL
    (*t)["eglWaitGL"] = addr(&eg_WaitClient);
    (*t)["eglReleaseTexImage"] = addr(&eg_BindTexImage);
    (*t)["eglGetPlatformDisplayEXT"] = addr(&eg_GetPlatformDisplay);
    (*t)["eglDestroySyncKHR"] = addr(&eg_DestroySync);
    (*t)["eglClientWaitSyncKHR"] = addr(&eg_ClientWaitSync);
    (*t)["eglWaitSyncKHR"] = addr(&eg_WaitSync);
    (*t)["eglGetSyncAttrib"] = addr(&eg_GetSyncAttrib<intptr_t>);
    (*t)["eglGetSyncAttribKHR"] = addr(&eg_GetSyncAttrib<int32_t>);
    (*t)["eglCreateImage"] = addr(&eg_CreateImage<intptr_t>);
    (*t)["eglCreateImageKHR"] = addr(&eg_CreateImage<int32_t>);
    (*t)["eglGetNativeClientBufferANDROID"] = addr(&eg_GetNativeClientBuffer);
    (*t)["eglDestroyImageKHR"] = addr(&eg_DestroyImage);
    (*t)["eglPresentationTimeANDROID"] = addr(&eg_PresentationTime);
    (*t)["eglSwapBuffersWithDamageKHR"] = addr(&eg_SwapBuffersWithDamage);
    const std::pair<const char*, void*> window[] = {
        {"fromSurface", addr(&aw_from_surface)},
        {"toSurface", addr(&aw_to_surface)},
        {"acquire", addr(&aw_acquire)},
        {"release", addr(&aw_release)},
        {"getWidth", addr(&aw_width)},
        {"getHeight", addr(&aw_height)},
        {"getFormat", addr(&aw_format)},
        {"setBuffersGeometry", addr(&aw_set_geometry)},
        {"setBuffersTransform", addr(&aw_set_transform)},
        {"setBuffersDataSpace", addr(&aw_set_data_space)},
        {"getBuffersDataSpace", addr(&aw_data_space)},
        {"getBuffersDefaultDataSpace", addr(&aw_data_space)},
        {"setFrameRate", addr(&aw_set_frame_rate)},
        {"setFrameRateWithChangeStrategy", addr(&aw_set_frame_rate_strategy)},
        {"tryAllocateBuffers", addr(&aw_allocate)},
        {"lock", addr(&aw_lock)},
        {"unlockAndPost", addr(&aw_post)},
    };
    static auto* names = new std::vector<std::string>;
    names->reserve(std::size(window));
    for (const auto& [name, fn] : window) (*t)[names->emplace_back(std::string("ANativeWindow_") + name)] = fn;
    return t;
  }();
  return *all;
}

// Only OpenGL ES and EGL functions; any other name is null, as on Android for an unknown one.
void* AA_SYSV eg_GetProcAddress(const char* name) {
  if (!name) return nullptr;
  std::string_view n = name;
  if (!n.starts_with("gl") && !n.starts_with("egl")) return nullptr;
  auto it = symbols().find(n);
  return it == symbols().end() ? nullptr : it->second;
}

}  // namespace

void* graphics_symbol(std::string_view name) {
  auto it = symbols().find(name);
  return it == symbols().end() ? nullptr : it->second;
}

void attach_native_graphics(rt::Runtime& rt) { g_runtime = &rt; }

rt::Runtime& native_graphics_runtime() { return *g_runtime; }

void* native_window_of(int64_t surface) { return window_of(surface); }
void release_native_window(void* window) { aw_release(static_cast<NativeWindow*>(window)); }
int64_t native_window_surface(void* window) { return window ? static_cast<NativeWindow*>(window)->surface : 0; }

}  // namespace aa::bridge
