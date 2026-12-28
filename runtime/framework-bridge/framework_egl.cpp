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
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/egl_core.h"
#include "framework-bridge/egl_image.h"
#include "framework-bridge/gl_host.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

using namespace egl;  // egl_core.h

namespace {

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
// as android_view_Surface_getNativeWindow, or the producer of a SurfaceTexture.
int64_t native_surface_of(Runtime& rt, Handle window) {
  if (window == kNull) return 0;
  rt::Object& o = rt.nonnull(window, "window");
  const std::string& cls = o.klass->descriptor;
  if (cls == "Landroid/view/Surface;") return long_field_of(rt, window, "mNativeObject");
  if (rt.instance_of(window, rt.find_class("Landroid/graphics/SurfaceTexture;"))) return surface_texture_producer(rt, window);
  Handle surface = Handle(rt.call_virtual(window, "getSurface", "()Landroid/view/Surface;", {}));
  return surface != kNull ? long_field_of(rt, surface, "mNativeObject") : 0;
}

// Without the runtime's lock: the calls that wait for the images on their way, whose delivery may
// take it.
bool unlocked(Runtime& rt, const std::function<bool()>& call) {
  bool ok = false;
  rt.run_blocking([&] { ok = call(); });
  return ok;
}
bool swap(Runtime& rt, int64_t surface) {
  return unlocked(rt, [&] { return core_swap(rt, surface); });
}
bool make_current(Runtime& rt, int64_t draw, int64_t read, int64_t context) {
  return unlocked(rt, [&] { return core_make_current(draw, read, context); });
}
bool destroy_surface(Runtime& rt, int64_t surface) {
  return unlocked(rt, [&] { return core_destroy_surface(surface); });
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
    return rt::ret_int(core_take_error());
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
    if (!display14_ok(rt, a.h(0))) return rt::ret_obj(to_handle(rt, kSurfaceCls, 0));
    return rt::ret_obj(to_handle(rt, kSurfaceCls, core_create_window(handle_of(rt, a.h(1)), native_surface_of(rt, a.h(2)))));
  });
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
    return rt::ret_bool(make_current(rt, handle_of(rt, a.h(1)), handle_of(rt, a.h(2)), handle_of(rt, a.h(3))));
  });
  r.bind(k, "eglGetCurrentContext", sig({"()", X}), [](Runtime& rt, NativeArgs&) -> uint64_t {
    return rt::ret_obj(to_handle(rt, kContextCls, core_current_context()));
  });
  r.bind(k, "eglGetCurrentDisplay", sig({"()", D}), [](Runtime& rt, NativeArgs&) -> uint64_t {
    return rt::ret_obj(to_handle(rt, kDisplayCls, core_current_context() ? kDisplay : 0));
  });
  r.bind(k, "eglGetCurrentSurface", sig({"(I)", F}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(to_handle(rt, kSurfaceCls, core_current_surface(a.i32(0))));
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
    return rt::ret_bool(swap(rt, handle_of(rt, a.h(1))));
  });
  r.bind(k, "eglDestroyContext", sig({"(", D, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    return rt::ret_bool(core_destroy_context(handle_of(rt, a.h(1))));
  });
  r.bind(k, "eglDestroySurface", sig({"(", D, F, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display14_ok(rt, a.h(0))) return rt::ret_bool(false);
    return rt::ret_bool(destroy_surface(rt, handle_of(rt, a.h(1))));
  });
  r.bind(k, "eglCopyBuffers", sig({"(", D, F, "I)Z"}), [](Runtime&, NativeArgs&) -> uint64_t { return fail(kEglBadMatch); });
  r.bind(k, "eglBindTexImage", sig({"(", D, F, "I)Z"}), [](Runtime&, NativeArgs&) -> uint64_t { return fail(kEglBadMatch); });
  r.bind(k, "eglReleaseTexImage", sig({"(", D, F, "I)Z"}), [](Runtime&, NativeArgs&) -> uint64_t { return fail(kEglBadMatch); });
  r.bind(k, "eglSurfaceAttrib", sig({"(", D, F, "II)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(display14_ok(rt, a.h(0)));
  });
  r.bind(k, "eglSwapInterval", sig({"(", D, "I)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(display14_ok(rt, a.h(0)) && core_swap_interval(a.i32(1)));
  });
  r.bind(k, "eglBindAPI", "(I)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (a.i32(0) == kOpenGlEsApi) return rt::ret_bool(true);
    return fail(kEglBadParameter);  // only OpenGL ES, as Android
  });
  r.bind(k, "eglQueryAPI", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(kOpenGlEsApi); });
  r.bind(k, "eglReleaseThread", "()Z", [](Runtime& rt, NativeArgs&) -> uint64_t {
    rt.run_blocking(core_release_thread);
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
    int64_t sync = 0;
    if (core_display_ok(display)) rt.run_blocking([&] { sync = core_create_sync(a.i32(1), some); });
    return rt::ret_obj(new_impl(rt, "Landroid/opengl/EGLSync;", sync));
  }, S::kPartial, "la création attend le pilote (glFinish) : la barrière est signalée aussitôt");
  r.bind(k, "eglDestroySync", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLSync;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t display = required_handle(rt, a.h(0)), sync = required_handle(rt, a.h(1));
    return rt::ret_bool(core_display_ok(display) && core_destroy_sync(sync));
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
  // Of a HardwareBuffer only (EGLExt.eglGetNativeClientBufferANDROID gives its value).
  r.bind(k, "eglCreateImage", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLContext;IJ[JI)Landroid/opengl/EGLImage;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const int64_t display = required_handle(rt, a.h(0)), context = required_handle(rt, a.h(1));
           const auto values = long_elements(rt, a.h(5), a.i32(6), "attrib_list == null");
           Attributes attributes;
           for (size_t i = 0; i + 1 < values.size() && values[i] != kNone; i += 2) {
             attributes.emplace_back(int32_t(values[i]), int32_t(values[i + 1]));
           }
           if (core_display_ok(display)) {
             const void* buffer = reinterpret_cast<const void*>(intptr_t(a.i64(3)));
             if (const int64_t image = core_create_image(context, a.i32(2), buffer, attributes)) {
               return rt::ret_obj(new_impl(rt, "Landroid/opengl/EGLImage;", image));
             }
           }
           rt::Class* c = rt.find_class("Landroid/opengl/EGL15;");
           rt::Field* f = c->declared_field("EGL_NO_IMAGE", "Landroid/opengl/EGLImage;");
           return rt::ret_obj(f ? Handle(c->statics.at(f->slot)) : kNull);
         });
  r.bind(k, "eglDestroyImage", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLImage;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int64_t display = required_handle(rt, a.h(0)), image = required_handle(rt, a.h(1));
    return rt::ret_bool(core_display_ok(display) && core_destroy_image(image));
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
           return rt::ret_bool(core_presentation_time(surface, a.i64(2)));
         }, S::kPartial, "horodatage donné à une SurfaceTexture ; une fenêtre montre l'image dès eglSwapBuffers");
  // EGL_ANDROID_native_fence_sync is not announced and no fence here has a descriptor:
  // EGL_NO_NATIVE_FENCE_FD_ANDROID, of which EGLExt makes an empty SyncFence.
  r.bind(k, "eglDupNativeFenceFDANDROIDImpl", "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLSync;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int64_t display = required_handle(rt, a.h(0)), sync = required_handle(rt, a.h(1));
           if (core_display_ok(display) && core_sync_ok(sync)) fail(kEglBadParameter);
           return rt::ret_int(-1);
         });
  r.bind(k, "eglGetNativeClientBufferANDROID", "(Landroid/hardware/HardwareBuffer;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto buffer = buffer_of(rt, a.h(0));  // kept by the object, as on Android
    return buffer ? rt::ret_long(int64_t(reinterpret_cast<intptr_t>(buffer.get()))) : fail_long(kEglBadParameter);
  });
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
    return rt::ret_int(core_init_count());
  });
  r.bind(egl, "eglGetError", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_int(core_take_error());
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
           return rt::ret_long(core_create_window(long_field_of(rt, a.h(2), "mEGLConfig"), native_surface_of(rt, a.h(3))));
         });
  r.bind(egl, "_eglCreatePbufferSurface", sig({"(", D, C, "[I)J"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_long(0);
    std::vector<std::pair<int32_t, int32_t>> attribs;
    require_attributes(rt, a.h(3), attribs);
    return rt::ret_long(core_create_pbuffer(long_field_of(rt, a.h(2), "mEGLConfig"), attribs));
  });
  r.bind(egl, "_eglCreatePixmapSurface", sig({"(", F, D, C, "Ljava/lang/Object;[I)V"}),
         [](Runtime&, NativeArgs&) -> uint64_t {
           fail(kEglBadMatch);  // no native pixmap on Android either
           return 0;
         });
  r.bind(egl, "eglMakeCurrent", sig({"(", D, F, F, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return rt::ret_bool(make_current(rt, long_field_of(rt, a.h(2), "mEGLSurface"), long_field_of(rt, a.h(3), "mEGLSurface"),
                                     long_field_of(rt, a.h(4), "mEGLContext")));
  });
  r.bind(egl, "_eglGetCurrentContext", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(core_current_context()); });
  r.bind(egl, "_eglGetCurrentDisplay", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(core_current_context() ? kDisplay : 0);
  });
  r.bind(egl, "_eglGetCurrentSurface", "(I)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_long(core_current_surface(a.i32(1)));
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
    return rt::ret_bool(swap(rt, long_field_of(rt, a.h(2), "mEGLSurface")));
  }, S::kPartial, "image relue (glReadPixels) sur un fil à part et postée dans la file de la Surface");
  r.bind(egl, "eglDestroyContext", sig({"(", D, X, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return rt::ret_bool(core_destroy_context(long_field_of(rt, a.h(2), "mEGLContext")));
  });
  r.bind(egl, "eglDestroySurface", sig({"(", D, F, ")Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return rt::ret_bool(destroy_surface(rt, long_field_of(rt, a.h(2), "mEGLSurface")));
  });
  r.bind(egl, "eglCopyBuffers", sig({"(", D, F, "Ljava/lang/Object;)Z"}), [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!display_ok(rt, a.h(1))) return rt::ret_bool(false);
    return fail(kEglBadMatch);  // no native pixmap
  });
  r.bind(egl, "eglReleaseThread", "()Z", [](Runtime& rt, NativeArgs&) -> uint64_t {
    rt.run_blocking(core_release_thread);
    return rt::ret_bool(true);
  });
  r.bind(egl, "eglWaitGL", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(egl, "eglWaitNative", "(ILjava/lang/Object;)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  register_egl14(r);
  register_egl15(r);
  register_egl_ext(r);
}

}  // namespace aa::bridge
