// android.opengl.GLES20 over the host's OpenGL (ADR-014): the bindings generated from the real
// framework.jar (gles20_generated.inc, tools/dev/gen_gles.py) and the ones written here by hand, as
// android_opengl_GLES20.cpp over libGLESv2. The context is the current EGL context of the thread
// (framework_egl.cpp); without one a call does nothing, as on Android ("call to OpenGL ES API with
// no current context", logged once). Framebuffer 0 is the current EGL surface's framebuffer.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "framework-bridge/gl_host.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/native_memory.h"

namespace aa::bridge {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

namespace {

// A driver entry point, found once (wglGetProcAddress answers the same for every context of a
// driver).
template <typename Fn>
class GlProc {
 public:
  explicit GlProc(const char* name) : name_(name) {}
  Fn get() {
    void* p = p_.load(std::memory_order_acquire);
    if (!p) {
      p = gl::proc(name_);
      p_.store(p, std::memory_order_release);
    }
    return reinterpret_cast<Fn>(p);
  }
  explicit operator bool() { return get() != nullptr; }
  template <typename... A>
  auto operator()(A... args) {
    return get()(args...);
  }

 private:
  const char* name_;
  std::atomic<void*> p_{nullptr};
};

uint64_t no_context(const char* name) {
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) {
    std::fprintf(stderr, "E/libEGL: call to OpenGL ES API with no current context (logged once) (%s)\n", name);
  }
  return 0;
}

uint64_t no_function(Runtime& rt, const char* name) {
  rt.throw_new("Ljava/lang/UnsupportedOperationException;",
               std::string("[AnyAndroid] fonction OpenGL absente du pilote : ") + name);
}

void throw_iae(Runtime& rt, const char* message) {
  rt.throw_new("Ljava/lang/IllegalArgumentException;", message);
}

// An array and its offset (android_opengl_GLES20.cpp's getarray): null and a negative offset
// refused; the driver gets a copy at least 1024 elements long, the array the elements back.
class ArrayArg {
 public:
  ArrayArg(Runtime& rt, Handle array, int32_t offset, size_t element) : rt_(rt), array_(array), offset_(offset) {
    if (array == kNull) throw_iae(rt, "array == null");
    if (offset < 0) throw_iae(rt, "offset < 0");
    rt::ArrayObject& a = rt.array(array, "array");
    if (uint32_t(offset) > a.length) throw_iae(rt, "length - offset < needed");
    remaining_ = (size_t(a.length) - size_t(offset)) * element;
    begin_ = size_t(offset) * element;
    copy_.assign(std::max(remaining_, 1024 * element), 0);
    if (remaining_) std::memcpy(copy_.data(), a.data.data() + begin_, remaining_);
  }
  void* ptr() { return copy_.data(); }
  void write_back() {
    if (remaining_) std::memcpy(rt_.array(array_, "array").data.data() + begin_, copy_.data(), remaining_);
  }

 private:
  Runtime& rt_;
  Handle array_;
  int32_t offset_;
  size_t remaining_ = 0, begin_ = 0;
  std::vector<uint8_t> copy_;
};

// A java.nio buffer (getPointer): its direct address, or its backing array, at its position, as
// NIOAccess gives them; null for a null buffer.
class BufferArg {
 public:
  BufferArg(Runtime& rt, Handle buffer) {
    if (buffer == kNull) return;
    int64_t address = int64_t(rt.call_static("Ljava/nio/NIOAccess;", "getBasePointer", "(Ljava/nio/Buffer;)J", {buffer}));
    if (address != 0) {
      // A direct buffer's address names an emulated native region (native_memory.h): its bytes
      // from the position to the limit.
      int32_t remaining = int32_t(rt.call_virtual(buffer, "remaining", "()I", {}));
      rt::Object& o = rt.nonnull(buffer, "buffer");
      rt::Field* shift = find_field(o.klass, "_elementSizeShift", "I");
      uint64_t bytes = uint64_t(std::max(0, remaining)) << (shift ? o.fields.at(shift->slot) : 0);
      ptr_ = bytes ? native_span(rt, address, bytes, true).data() : nullptr;
      return;
    }
    Handle array = Handle(rt.call_static("Ljava/nio/NIOAccess;", "getBaseArray", "(Ljava/nio/Buffer;)Ljava/lang/Object;", {buffer}));
    int32_t offset = int32_t(rt.call_static("Ljava/nio/NIOAccess;", "getBaseArrayOffset", "(Ljava/nio/Buffer;)I", {buffer}));
    if (array == kNull) return;
    ptr_ = rt.array(array, "array").data.data() + offset;
  }
  void* ptr() const { return ptr_; }

 private:
  void* ptr_ = nullptr;
};

constexpr uint32_t kGlVendor = 0x1F00, kGlRenderer = 0x1F01, kGlVersion = 0x1F02, kGlExtensions = 0x1F03,
                   kGlShadingLanguageVersion = 0x8B8C, kGlFramebufferBinding = 0x8CA6, kGlReadFramebufferBinding = 0x8CAA, kGlInfoLogLength = 0x8B84,
                   kGlShaderSourceLength = 0x8B88, kGlActiveAttributeMaxLength = 0x8B8A,
                   kGlActiveUniformMaxLength = 0x8B87;

// The extensions a GLES 3.0 driver of a desktop GPU offers that this layer passes through.
const char* const kExtensions =
    "GL_OES_element_index_uint GL_OES_texture_npot GL_OES_rgb8_rgba8 GL_OES_depth24 GL_OES_depth_texture "
    "GL_OES_packed_depth_stencil GL_OES_standard_derivatives GL_OES_vertex_array_object GL_OES_vertex_half_float "
    "GL_OES_texture_float GL_OES_texture_half_float GL_OES_mapbuffer GL_EXT_texture_format_BGRA8888 "
    "GL_EXT_read_format_bgra GL_EXT_color_buffer_float GL_EXT_texture_filter_anisotropic GL_EXT_blend_minmax";

// A shader without #version is ES 1.00 on Android; a desktop driver would read it as GLSL 1.10.
std::string es_source(std::string source) {
  size_t i = 0;
  while (i < source.size() && (source[i] == ' ' || source[i] == '\t' || source[i] == '\r' || source[i] == '\n')) ++i;
  if (source.compare(i, 8, "#version") == 0) return source;
  return "#version 100\n#line 1\n" + source;  // ARB_ES2_compatibility reads ES 1.00 shaders
}

// Framebuffer 0 of the application is the current surface's; the driver's name back as 0.
uint32_t to_driver_framebuffer(uint32_t fb) { return fb == 0 ? gl::default_framebuffer() : fb; }
int32_t from_driver_framebuffer(int32_t fb) {
  return fb != 0 && uint32_t(fb) == gl::default_framebuffer() ? 0 : fb;
}

using GetIntegerv = void (*)(uint32_t, int32_t*);

void fix_integers(uint32_t pname, int32_t* values) {
  if (pname == kGlFramebufferBinding || pname == kGlReadFramebufferBinding) values[0] = from_driver_framebuffer(values[0]);
}

std::string info_log(uint32_t object, bool program) {
  using GetIv = void (*)(uint32_t, uint32_t, int32_t*);
  using GetLog = void (*)(uint32_t, int32_t, int32_t*, char*);
  static GlProc<GetIv> shader_iv("glGetShaderiv"), program_iv("glGetProgramiv");
  static GlProc<GetLog> shader_log("glGetShaderInfoLog"), program_log("glGetProgramInfoLog");
  int32_t length = 0;
  (program ? program_iv : shader_iv)(object, kGlInfoLogLength, &length);
  if (length <= 0) return {};
  std::string log(size_t(length), '\0');
  int32_t written = 0;
  (program ? program_log : shader_log)(object, length, &written, log.data());
  log.resize(size_t(std::max(0, written)));
  return log;
}

// glGetActiveAttrib/glGetActiveUniform's (II…)String forms: the name, with size and type written.
std::string active(uint32_t program, uint32_t index, bool uniform, int32_t* size, int32_t* type) {
  using GetIv = void (*)(uint32_t, uint32_t, int32_t*);
  using GetActive = void (*)(uint32_t, uint32_t, int32_t, int32_t*, int32_t*, uint32_t*, char*);
  static GlProc<GetIv> program_iv("glGetProgramiv");
  static GlProc<GetActive> attrib("glGetActiveAttrib"), uniform_fn("glGetActiveUniform");
  int32_t max = 0;
  program_iv(program, uniform ? kGlActiveUniformMaxLength : kGlActiveAttributeMaxLength, &max);
  std::string name(size_t(std::max(1, max)), '\0');
  int32_t written = 0;
  uint32_t t = 0;
  (uniform ? uniform_fn : attrib)(program, index, int32_t(name.size()), &written, size, &t, name.data());
  *type = int32_t(t);
  name.resize(size_t(std::max(0, written)));
  return name;
}

}  // namespace

void register_framework_gles(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* k = "Landroid/opengl/GLES20;";
  r.bind(k, "_nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  // glGetString: what a GLES 3.0 driver answers (apps read the version), the driver's renderer.
  r.bind(k, "glGetString", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetString"), rt::ret_obj(kNull);
    using GetString = const char* (*)(uint32_t);
    static GlProc<GetString> f("glGetString");
    switch (uint32_t(a.i32(0))) {
      case kGlVersion: return rt::ret_obj(rt.new_string_utf8("OpenGL ES 3.0 AnyAndroid"));
      case kGlShadingLanguageVersion: return rt::ret_obj(rt.new_string_utf8("OpenGL ES GLSL ES 3.00"));
      case kGlExtensions: return rt::ret_obj(rt.new_string_utf8(kExtensions));
      case kGlVendor: case kGlRenderer: {
        const char* s = f(uint32_t(a.i32(0)));
        return rt::ret_obj(s ? rt.new_string_utf8(s) : kNull);
      }
      default: return rt::ret_obj(kNull);  // GL_INVALID_ENUM
    }
  }, S::kPartial, "version et extensions d'un pilote GLES 3.0");
  r.bind(k, "glShaderSource", "(ILjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glShaderSource");
    using ShaderSource = void (*)(uint32_t, int32_t, const char* const*, const int32_t*);
    static GlProc<ShaderSource> f("glShaderSource");
    if (a.h(1) == kNull) throw_iae(rt, "string == null");
    std::string source = es_source(rt.string_utf8(a.h(1)));
    const char* text = source.c_str();
    f(uint32_t(a.i32(0)), 1, &text, nullptr);
    return 0;
  }, S::kPartial, "shader sans #version lu en GLSL ES 1.00");
  r.bind(k, "glGetShaderInfoLog", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetShaderInfoLog"), rt::ret_obj(rt.new_string_utf8(""));
    return rt::ret_obj(rt.new_string_utf8(info_log(uint32_t(a.i32(0)), false)));
  });
  r.bind(k, "glGetProgramInfoLog", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetProgramInfoLog"), rt::ret_obj(rt.new_string_utf8(""));
    return rt::ret_obj(rt.new_string_utf8(info_log(uint32_t(a.i32(0)), true)));
  });
  r.bind(k, "glGetShaderSource", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetShaderSource"), rt::ret_obj(kNull);
    using GetIv = void (*)(uint32_t, uint32_t, int32_t*);
    using GetSource = void (*)(uint32_t, int32_t, int32_t*, char*);
    static GlProc<GetIv> iv("glGetShaderiv");
    static GlProc<GetSource> source("glGetShaderSource");
    int32_t length = 0;
    iv(uint32_t(a.i32(0)), kGlShaderSourceLength, &length);
    std::string s(size_t(std::max(1, length)), '\0');
    int32_t written = 0;
    source(uint32_t(a.i32(0)), int32_t(s.size()), &written, s.data());
    s.resize(size_t(std::max(0, written)));
    return rt::ret_obj(rt.new_string_utf8(s));
  });
  for (bool uniform : {false, true}) {
    const char* name = uniform ? "glGetActiveUniform" : "glGetActiveAttrib";
    r.bind(k, name, "(II[II[II)Ljava/lang/String;", [uniform](Runtime& rt, NativeArgs& a) -> uint64_t {
      if (!gl::current_context()) return no_context("glGetActive"), rt::ret_obj(kNull);
      ArrayArg size(rt, a.h(2), a.i32(3), 4), type(rt, a.h(4), a.i32(5), 4);
      std::string n = active(uint32_t(a.i32(0)), uint32_t(a.i32(1)), uniform, static_cast<int32_t*>(size.ptr()),
                             static_cast<int32_t*>(type.ptr()));
      size.write_back();
      type.write_back();
      return rt::ret_obj(rt.new_string_utf8(n));
    });
    r.bind(k, name, "(IILjava/nio/IntBuffer;Ljava/nio/IntBuffer;)Ljava/lang/String;",
           [uniform](Runtime& rt, NativeArgs& a) -> uint64_t {
             if (!gl::current_context()) return no_context("glGetActive"), rt::ret_obj(kNull);
             BufferArg size(rt, a.h(2)), type(rt, a.h(3));
             int32_t s = 0, t = 0;
             std::string n = active(uint32_t(a.i32(0)), uint32_t(a.i32(1)), uniform, &s, &t);
             if (size.ptr()) std::memcpy(size.ptr(), &s, 4);
             if (type.ptr()) std::memcpy(type.ptr(), &t, 4);
             return rt::ret_obj(rt.new_string_utf8(n));
           });
    // The AOSP forms with a byte for the name (a mistake kept for compatibility): unsupported.
    r.bind(k, name, "(IIILjava/nio/IntBuffer;Ljava/nio/IntBuffer;Ljava/nio/IntBuffer;B)V",
           [](Runtime& rt, NativeArgs&) -> uint64_t {
             rt.throw_new("Ljava/lang/UnsupportedOperationException;", "");
           }, S::kUnsupported, "forme d'AOSP inutilisable (nom en octet)");
  }
  r.bind(k, "glGetShaderSource", "(IILjava/nio/IntBuffer;B)V", [](Runtime& rt, NativeArgs&) -> uint64_t {
    rt.throw_new("Ljava/lang/UnsupportedOperationException;", "");
  }, S::kUnsupported, "forme d'AOSP inutilisable (source en octet)");
  // The forms whose last int is an offset into the bound buffer object.
  r.bind(k, "glVertexAttribPointer", "(IIIZII)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glVertexAttribPointer");
    using Fn = void (*)(uint32_t, int32_t, uint32_t, uint8_t, int32_t, const void*);
    static GlProc<Fn> f("glVertexAttribPointer");
    f(uint32_t(a.i32(0)), a.i32(1), uint32_t(a.i32(2)), uint8_t(a.z(3)), a.i32(4),
      reinterpret_cast<const void*>(intptr_t(a.i32(5))));
    return 0;
  });
  r.bind(k, "glVertexAttribPointerBounds", "(IIIZILjava/nio/Buffer;I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glVertexAttribPointer");
    using Fn = void (*)(uint32_t, int32_t, uint32_t, uint8_t, int32_t, const void*);
    static GlProc<Fn> f("glVertexAttribPointer");
    BufferArg p(rt, a.h(5));
    f(uint32_t(a.i32(0)), a.i32(1), uint32_t(a.i32(2)), uint8_t(a.z(3)), a.i32(4), p.ptr());
    return 0;
  });
  r.bind(k, "glDrawElements", "(IIII)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glDrawElements");
    using Fn = void (*)(uint32_t, int32_t, uint32_t, const void*);
    static GlProc<Fn> f("glDrawElements");
    f(uint32_t(a.i32(0)), a.i32(1), uint32_t(a.i32(2)), reinterpret_cast<const void*>(intptr_t(a.i32(3))));
    return 0;
  });
  r.bind(k, "glBindFramebuffer", "(II)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glBindFramebuffer");
    using Fn = void (*)(uint32_t, uint32_t);
    static GlProc<Fn> f("glBindFramebuffer");
    f(uint32_t(a.i32(0)), to_driver_framebuffer(uint32_t(a.i32(1))));
    return 0;
  });
  r.bind(k, "glGetIntegerv", "(I[II)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetIntegerv");
    static GlProc<GetIntegerv> f("glGetIntegerv");
    ArrayArg p(rt, a.h(1), a.i32(2), 4);
    f(uint32_t(a.i32(0)), static_cast<int32_t*>(p.ptr()));
    fix_integers(uint32_t(a.i32(0)), static_cast<int32_t*>(p.ptr()));
    p.write_back();
    return 0;
  });
  r.bind(k, "glGetIntegerv", "(ILjava/nio/IntBuffer;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetIntegerv");
    static GlProc<GetIntegerv> f("glGetIntegerv");
    BufferArg p(rt, a.h(1));
    if (!p.ptr()) throw_iae(rt, "params == null");
    int32_t values[64] = {};
    f(uint32_t(a.i32(0)), values);
    fix_integers(uint32_t(a.i32(0)), values);
    std::memcpy(p.ptr(), values, 4);  // one value: the multi-valued names are rare through a buffer
    return 0;
  });
#include "framework-bridge/gles20_generated.inc"
}

}  // namespace aa::bridge
