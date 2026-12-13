// com.google.android.gles_jni.EGLImpl (javax.microedition.khronos.egl, EGL 1.0 of JSR 239):
// an EGL without an OpenGL driver, as Android's libEGL behaves when no driver loads. AnyAndroid
// draws without OpenGL (ADR-008): eglGetDisplay answers EGL_NO_DISPLAY and every call on a
// display fails with EGL_BAD_DISPLAY, which applications check (microG's DeviceConfiguration
// then lists no GL extension).
#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::NativeArgs;
using rt::Runtime;

namespace {

constexpr int32_t kEglSuccess = 0x3000, kEglBadDisplay = 0x3008;
thread_local int32_t g_egl_error = kEglSuccess;

uint64_t fail_bad_display() {
  g_egl_error = kEglBadDisplay;
  return rt::ret_bool(false);
}

}  // namespace

void register_framework_egl(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* egl = "Lcom/google/android/gles_jni/EGLImpl;";
  const char* note = "aucun pilote OpenGL : EGL_NO_DISPLAY, EGL_BAD_DISPLAY";
  r.bind(egl, "_nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // GLImpl (GL10 and its extensions): its calls need a current context, which never exists here;
  // only its class initialisation runs (EGLContext's static GL).
  r.bind("Lcom/google/android/gles_jni/GLImpl;", "_nativeClassInit", "()V",
         [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(egl, "getInitCount", "(Ljavax/microedition/khronos/egl/EGLDisplay;)I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(0); });
  r.bind(egl, "eglGetError", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    int32_t e = g_egl_error;
    g_egl_error = kEglSuccess;  // eglGetError resets the error of the thread
    return rt::ret_int(e);
  });
  r.bind(egl, "_eglGetDisplay", "(Ljava/lang/Object;)J",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(0); }, S::kPartial, note);
  for (const char* name : {"_eglGetCurrentContext", "_eglGetCurrentDisplay"}) {
    r.bind(egl, name, "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(0); });
  }
  r.bind(egl, "_eglGetCurrentSurface", "(I)J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(0); });
  // Calls on a display: none exists.
  const char* D = "Ljavax/microedition/khronos/egl/EGLDisplay;";
  const char* C = "Ljavax/microedition/khronos/egl/EGLConfig;";
  const char* X = "Ljavax/microedition/khronos/egl/EGLContext;";
  const char* F = "Ljavax/microedition/khronos/egl/EGLSurface;";
  auto sig = [](std::initializer_list<const char*> parts) {
    std::string s;
    for (const char* p : parts) s += p;
    return s;
  };
  const std::pair<const char*, std::string> failing[] = {
      {"eglInitialize", sig({"(", D, "[I)Z"})},
      {"eglTerminate", sig({"(", D, ")Z"})},
      {"eglGetConfigs", sig({"(", D, "[", C, "I[I)Z"})},
      {"eglChooseConfig", sig({"(", D, "[I[", C, "I[I)Z"})},
      {"eglGetConfigAttrib", sig({"(", D, C, "I[I)Z"})},
      {"eglMakeCurrent", sig({"(", D, F, F, X, ")Z"})},
      {"eglQueryContext", sig({"(", D, X, "I[I)Z"})},
      {"eglQuerySurface", sig({"(", D, F, "I[I)Z"})},
      {"eglSwapBuffers", sig({"(", D, F, ")Z"})},
      {"eglDestroyContext", sig({"(", D, X, ")Z"})},
      {"eglDestroySurface", sig({"(", D, F, ")Z"})},
      {"eglCopyBuffers", sig({"(", D, F, "Ljava/lang/Object;)Z"})},
  };
  for (const auto& [name, signature] : failing) {
    r.bind(egl, name, signature, [](Runtime&, NativeArgs&) -> uint64_t { return fail_bad_display(); }, S::kPartial,
           note);
  }
  const std::pair<const char*, std::string> creating[] = {
      {"_eglCreateContext", sig({"(", D, C, X, "[I)J"})},
      {"_eglCreatePbufferSurface", sig({"(", D, C, "[I)J"})},
      {"_eglCreateWindowSurface", sig({"(", D, C, "Ljava/lang/Object;[I)J"})},
      {"_eglCreateWindowSurfaceTexture", sig({"(", D, C, "Ljava/lang/Object;[I)J"})},
  };
  for (const auto& [name, signature] : creating) {
    r.bind(egl, name, signature, [](Runtime&, NativeArgs&) -> uint64_t {
      g_egl_error = kEglBadDisplay;
      return rt::ret_long(0);  // EGL_NO_CONTEXT, EGL_NO_SURFACE
    }, S::kPartial, note);
  }
  r.bind(egl, "_eglCreatePixmapSurface", sig({"(", F, D, C, "Ljava/lang/Object;[I)V"}),
         [](Runtime&, NativeArgs&) -> uint64_t {
           g_egl_error = kEglBadDisplay;
           return 0;
         }, S::kPartial, note);
  r.bind(egl, "eglQueryString", sig({"(", D, "I)Ljava/lang/String;"}), [](Runtime&, NativeArgs&) -> uint64_t {
    g_egl_error = kEglBadDisplay;
    return rt::ret_obj(rt::kNull);
  }, S::kPartial, note);
  r.bind(egl, "eglReleaseThread", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(egl, "eglWaitGL", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(egl, "eglWaitNative", "(ILjava/lang/Object;)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
}

}  // namespace aa::bridge
