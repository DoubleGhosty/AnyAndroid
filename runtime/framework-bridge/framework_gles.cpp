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
#include <map>
#include <mutex>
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

// glGetString (GLES10 and GLES20): what a GLES 3.0 driver answers (apps read the version), the
// driver's vendor and renderer.
uint64_t get_string(Runtime& rt, NativeArgs& a) {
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
}

}  // namespace

void register_framework_gles(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* k = "Landroid/opengl/GLES20;";
  r.bind(k, "_nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(k, "glGetString", "(I)Ljava/lang/String;", get_string, S::kPartial, "version et extensions d'un pilote GLES 3.0");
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

namespace {

// glMapBufferRange: the driver's mapping as an emulated native region (a direct ByteBuffer can
// only name one), per bound target; glUnmapBuffer frees the region with the mapping.
std::mutex g_maps_lock;
std::map<uint32_t, std::pair<int64_t, int64_t>> g_maps;  // target -> (region address, length)

// A direct ByteBuffer over a region, in native order (JNI NewDirectByteBuffer).
Handle direct_buffer(Runtime& rt, int64_t address, int64_t length) {
  Handle b = construct(rt, "Ljava/nio/DirectByteBuffer;", "(JI)V",
                       {uint32_t(uint64_t(address)), uint32_t(uint64_t(address) >> 32), uint32_t(length)});
  rt::GlobalRef keep(rt, b);
  Handle order = Handle(rt.call_static("Ljava/nio/ByteOrder;", "nativeOrder", "()Ljava/nio/ByteOrder;"));
  rt.call_virtual(b, "order", "(Ljava/nio/ByteOrder;)Ljava/nio/ByteBuffer;", {order});
  return b;
}

// String[] for glTransformFeedbackVaryings and glGetUniformIndices: their UTF-8 bytes, kept alive.
std::vector<std::string> strings_of(Runtime& rt, Handle array) {
  std::vector<std::string> out;
  if (array == kNull) throw_iae(rt, "varyings == null");
  rt::ArrayObject& a = rt.array(array, "String[]");
  for (uint32_t i = 0; i < a.length; ++i) {
    Handle h;
    std::memcpy(&h, rt.array(array, "String[]").data.data() + size_t(i) * 4, 4);
    if (h == kNull) throw_iae(rt, "null string");
    out.push_back(rt.string_utf8(h));
  }
  return out;
}

std::string named_string(uint32_t program, uint32_t index, uint32_t length_pname, const char* name_fn) {
  using GetIv = void (*)(uint32_t, uint32_t, int32_t*);
  static GlProc<GetIv> program_iv("glGetProgramiv");
  int32_t max = 0;
  program_iv(program, length_pname, &max);
  std::string name(size_t(std::max(1, max)), '\0');
  int32_t written = 0;
  using GetName = void (*)(uint32_t, uint32_t, int32_t, int32_t*, char*);
  auto f = reinterpret_cast<GetName>(gl::proc(name_fn));
  if (f) f(program, index, int32_t(name.size()), &written, name.data());
  name.resize(size_t(std::max(0, written)));
  return name;
}

}  // namespace

// android.opengl.GLES30: the generated bindings (gles30_generated.inc) and these by hand.
void register_framework_gles30(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* k = "Landroid/opengl/GLES30;";
  r.bind(k, "_nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(k, "glMapBufferRange", "(IIII)Ljava/nio/Buffer;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glMapBufferRange"), rt::ret_obj(kNull);
    using Fn = void* (*)(uint32_t, intptr_t, intptr_t, uint32_t);
    static GlProc<Fn> f("glMapBufferRange");
    void* p = f(uint32_t(a.i32(0)), intptr_t(a.i32(1)), intptr_t(a.i32(2)), uint32_t(a.i32(3)));
    if (!p) return rt::ret_obj(kNull);
    int64_t address = native_wrap_external(rt, static_cast<uint8_t*>(p), uint64_t(a.i32(2)));
    {
      std::lock_guard<std::mutex> guard(g_maps_lock);
      g_maps[uint32_t(a.i32(0))] = {address, a.i32(2)};
    }
    return rt::ret_obj(direct_buffer(rt, address, a.i32(2)));
  }, S::kPartial, "projection du pilote en région native émulée");
  r.bind(k, "glGetBufferPointerv", "(II)Ljava/nio/Buffer;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(g_maps_lock);
    auto it = g_maps.find(uint32_t(a.i32(0)));
    if (it == g_maps.end()) return rt::ret_obj(kNull);
    return rt::ret_obj(direct_buffer(rt, it->second.first, it->second.second));
  });
  r.bind(k, "glUnmapBuffer", "(I)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glUnmapBuffer");
    using Fn = uint8_t (*)(uint32_t);
    static GlProc<Fn> f("glUnmapBuffer");
    {
      std::lock_guard<std::mutex> guard(g_maps_lock);
      auto it = g_maps.find(uint32_t(a.i32(0)));
      if (it != g_maps.end()) {
        native_try_free(it->second.first);
        g_maps.erase(it);
      }
    }
    return rt::ret_bool(f(uint32_t(a.i32(0))) != 0);
  });
  r.bind(k, "glTransformFeedbackVaryings", "(I[Ljava/lang/String;I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glTransformFeedbackVaryings");
    using Fn = void (*)(uint32_t, int32_t, const char* const*, uint32_t);
    static GlProc<Fn> f("glTransformFeedbackVaryings");
    std::vector<std::string> names = strings_of(rt, a.h(1));
    std::vector<const char*> ptrs;
    for (const auto& n : names) ptrs.push_back(n.c_str());
    f(uint32_t(a.i32(0)), int32_t(ptrs.size()), ptrs.data(), uint32_t(a.i32(2)));
    return 0;
  });
  auto uniform_indices = [](Runtime& rt, uint32_t program, Handle names_array, uint32_t* out) {
    using Fn = void (*)(uint32_t, int32_t, const char* const*, uint32_t*);
    static GlProc<Fn> f("glGetUniformIndices");
    std::vector<std::string> names = strings_of(rt, names_array);
    std::vector<const char*> ptrs;
    for (const auto& n : names) ptrs.push_back(n.c_str());
    f(program, int32_t(ptrs.size()), ptrs.data(), out);
    return names.size();
  };
  r.bind(k, "glGetUniformIndices", "(I[Ljava/lang/String;[II)V", [uniform_indices](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetUniformIndices");
    ArrayArg out(rt, a.h(2), a.i32(3), 4);
    uniform_indices(rt, uint32_t(a.i32(0)), a.h(1), static_cast<uint32_t*>(out.ptr()));
    out.write_back();
    return 0;
  });
  r.bind(k, "glGetUniformIndices", "(I[Ljava/lang/String;Ljava/nio/IntBuffer;)V",
         [uniform_indices](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (!gl::current_context()) return no_context("glGetUniformIndices");
           BufferArg out(rt, a.h(2));
           if (!out.ptr()) throw_iae(rt, "uniformIndices == null");
           std::vector<uint32_t> values(1024, 0);
           size_t n = uniform_indices(rt, uint32_t(a.i32(0)), a.h(1), values.data());
           std::memcpy(out.ptr(), values.data(), std::min<size_t>(n, 1024) * 4);
           return 0;
         });
  r.bind(k, "glVertexAttribIPointerBounds", "(IIIILjava/nio/Buffer;I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glVertexAttribIPointer");
    using Fn = void (*)(uint32_t, int32_t, uint32_t, int32_t, const void*);
    static GlProc<Fn> f("glVertexAttribIPointer");
    BufferArg p(rt, a.h(4));
    f(uint32_t(a.i32(0)), a.i32(1), uint32_t(a.i32(2)), a.i32(3), p.ptr());
    return 0;
  });
  r.bind(k, "glFenceSync", "(II)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glFenceSync");
    using Fn = void* (*)(uint32_t, uint32_t);
    static GlProc<Fn> f("glFenceSync");
    return rt::ret_long(int64_t(reinterpret_cast<intptr_t>(f(uint32_t(a.i32(0)), uint32_t(a.i32(1))))));
  });
  // glGetStringi(GL_EXTENSIONS, i): the GLES extensions of glGetString, one by one.
  r.bind(k, "glGetStringi", "(II)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetStringi"), rt::ret_obj(kNull);
    if (uint32_t(a.i32(0)) != kGlExtensions) return rt::ret_obj(kNull);
    std::vector<std::string> names;
    std::string all = kExtensions;
    for (size_t at = 0; at < all.size();) {
      size_t end = all.find(' ', at);
      if (end == std::string::npos) end = all.size();
      names.push_back(all.substr(at, end - at));
      at = end + 1;
    }
    int32_t i = a.i32(1);
    if (i < 0 || size_t(i) >= names.size()) return rt::ret_obj(kNull);  // GL_INVALID_VALUE
    return rt::ret_obj(rt.new_string_utf8(names[size_t(i)]));
  });
  r.bind(k, "glGetActiveUniformBlockName", "(II)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetActiveUniformBlockName"), rt::ret_obj(kNull);
    constexpr uint32_t kMaxNameLength = 0x8A35;  // GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH
    return rt::ret_obj(rt.new_string_utf8(
        named_string(uint32_t(a.i32(0)), uint32_t(a.i32(1)), kMaxNameLength, "glGetActiveUniformBlockName")));
  });
  auto varying = [](uint32_t program, uint32_t index, int32_t* size, uint32_t* type) {
    constexpr uint32_t kMaxLength = 0x8C76;  // GL_TRANSFORM_FEEDBACK_VARYING_MAX_LENGTH
    using GetIv = void (*)(uint32_t, uint32_t, int32_t*);
    using Fn = void (*)(uint32_t, uint32_t, int32_t, int32_t*, int32_t*, uint32_t*, char*);
    static GlProc<GetIv> program_iv("glGetProgramiv");
    static GlProc<Fn> f("glGetTransformFeedbackVarying");
    int32_t max = 0;
    program_iv(program, kMaxLength, &max);
    std::string name(size_t(std::max(1, max)), '\0');
    int32_t written = 0;
    f(program, index, int32_t(name.size()), &written, size, type, name.data());
    name.resize(size_t(std::max(0, written)));
    return name;
  };
  r.bind(k, "glGetTransformFeedbackVarying", "(II[II[II)Ljava/lang/String;", [varying](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("glGetTransformFeedbackVarying"), rt::ret_obj(kNull);
    ArrayArg size(rt, a.h(2), a.i32(3), 4), type(rt, a.h(4), a.i32(5), 4);
    std::string n = varying(uint32_t(a.i32(0)), uint32_t(a.i32(1)), static_cast<int32_t*>(size.ptr()),
                            static_cast<uint32_t*>(type.ptr()));
    size.write_back();
    type.write_back();
    return rt::ret_obj(rt.new_string_utf8(n));
  });
  r.bind(k, "glGetTransformFeedbackVarying", "(IILjava/nio/IntBuffer;Ljava/nio/IntBuffer;)Ljava/lang/String;",
         [varying](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (!gl::current_context()) return no_context("glGetTransformFeedbackVarying"), rt::ret_obj(kNull);
           BufferArg size(rt, a.h(2)), type(rt, a.h(3));
           int32_t s = 0;
           uint32_t t = 0;
           std::string n = varying(uint32_t(a.i32(0)), uint32_t(a.i32(1)), &s, &t);
           if (size.ptr()) std::memcpy(size.ptr(), &s, 4);
           if (type.ptr()) std::memcpy(type.ptr(), &t, 4);
           return rt::ret_obj(rt.new_string_utf8(n));
         });
  r.bind(k, "glGetTransformFeedbackVarying", "(IIILjava/nio/IntBuffer;Ljava/nio/IntBuffer;Ljava/nio/IntBuffer;B)V",
         [](Runtime& rt, NativeArgs&) -> uint64_t {
           rt.throw_new("Ljava/lang/UnsupportedOperationException;", "");
         }, S::kUnsupported, "forme d'AOSP inutilisable (nom en octet)");
#include "framework-bridge/gles30_generated.inc"
}

// android.opengl.GLUtils over a Bitmap's pixels (RGBA bytes, premultiplied, as Android uploads
// them): its internal format GL_RGBA and type GL_UNSIGNED_BYTE (ARGB_8888 is the only format here).
void register_framework_glutils(rt::NativeRegistry& r) {
  const char* k = "Landroid/opengl/GLUtils;";
  constexpr uint32_t kRgba = 0x1908, kUnsignedByte = 0x1401;
  auto bitmap_of = [](Runtime& rt, Handle bitmap) {
    if (bitmap == kNull) throw_iae(rt, "bitmap == null");
    rt::Object& o = rt.nonnull(bitmap, "Bitmap");
    rt::Field* f = find_field(o.klass, "mNativePtr", "J");
    int64_t h = f ? int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32)) : 0;
    return bitmap_pixels(rt, h);
  };
  r.bind(k, "native_getInternalFormat", "(Landroid/graphics/Bitmap;)I", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_int(int32_t(kRgba));
  });
  r.bind(k, "native_getType", "(Landroid/graphics/Bitmap;)I", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_int(int32_t(kUnsignedByte));
  });
  r.bind(k, "native_texImage2D", "(IIILandroid/graphics/Bitmap;II)I", [bitmap_of](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("texImage2D"), rt::ret_int(-1);
    PixelTarget p = bitmap_of(rt, a.h(3));
    int32_t internal = a.i32(2) < 0 ? int32_t(kRgba) : a.i32(2);
    int32_t type = a.i32(4) < 0 ? int32_t(kUnsignedByte) : a.i32(4);
    if (type != int32_t(kUnsignedByte)) return rt::ret_int(-1);  // only 8-bit RGBA pixels here
    using Fn = void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*);
    static GlProc<Fn> f("glTexImage2D");
    f(uint32_t(a.i32(0)), a.i32(1), internal, p.width, p.height, a.i32(5), kRgba, kUnsignedByte,
      p.pixels ? p.pixels->data.data() : nullptr);
    return rt::ret_int(0);
  });
  r.bind(k, "native_texSubImage2D", "(IIIILandroid/graphics/Bitmap;II)I", [bitmap_of](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!gl::current_context()) return no_context("texSubImage2D"), rt::ret_int(-1);
    PixelTarget p = bitmap_of(rt, a.h(4));
    int32_t type = a.i32(6) < 0 ? int32_t(kUnsignedByte) : a.i32(6);
    if (type != int32_t(kUnsignedByte)) return rt::ret_int(-1);
    using Fn = void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*);
    static GlProc<Fn> f("glTexSubImage2D");
    f(uint32_t(a.i32(0)), a.i32(1), a.i32(2), a.i32(3), p.width, p.height, kRgba, kUnsignedByte,
      p.pixels ? p.pixels->data.data() : nullptr);
    return rt::ret_int(0);
  });
}

}  // namespace aa::bridge

namespace aa::bridge {

// The other android.opengl classes, all generated (ES 1.x runs on the compatibility profile;
// a function the driver lacks throws UnsupportedOperationException when called): GLES10 with its
// glGetString, GLES11, GLES10Ext, GLES11Ext, GLES31, GLES31Ext, GLES32. Their few natives left
// out by the generator (debug callbacks, byte and short forms) stay unbound.
void register_framework_gles_others(rt::NativeRegistry& r) {
  const char* init_classes[] = {"Landroid/opengl/GLES10;", "Landroid/opengl/GLES11;", "Landroid/opengl/GLES10Ext;",
                                "Landroid/opengl/GLES11Ext;", "Landroid/opengl/GLES31;", "Landroid/opengl/GLES31Ext;",
                                "Landroid/opengl/GLES32;"};
  for (const char* c : init_classes) r.bind(c, "_nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind("Landroid/opengl/GLES10;", "glGetString", "(I)Ljava/lang/String;", get_string);
  {
    const char* k = "Landroid/opengl/GLES10;";
#include "framework-bridge/gles10_generated.inc"
  }
  {
    const char* k = "Landroid/opengl/GLES11;";
#include "framework-bridge/gles11_generated.inc"
  }
  {
    const char* k = "Landroid/opengl/GLES10Ext;";
#include "framework-bridge/gles10ext_generated.inc"
  }
  {
    const char* k = "Landroid/opengl/GLES11Ext;";
#include "framework-bridge/gles11ext_generated.inc"
  }
  {
    const char* k = "Landroid/opengl/GLES31;";
#include "framework-bridge/gles31_generated.inc"
  }
  {
    const char* k = "Landroid/opengl/GLES31Ext;";
#include "framework-bridge/gles31ext_generated.inc"
  }
  {
    const char* k = "Landroid/opengl/GLES32;";
#include "framework-bridge/gles32_generated.inc"
  }
}

}  // namespace aa::bridge
