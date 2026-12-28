// OpenGL ES over desktop OpenGL (ADR-014): see gles_host.h. After the OpenGL ES 1.1, 2.0 and 3.0
// specifications; the numbers are those of gl.h, gl2.h, gl3.h and gl2ext.h.

#include "framework-bridge/gles_host.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "framework-bridge/egl_image.h"
#include "framework-bridge/gl_host.h"

namespace aa::bridge::gl {

namespace {

using GetIntegerv = void (*)(uint32_t, int32_t*);
using BindFramebuffer = void (*)(uint32_t, uint32_t);

constexpr uint32_t kFramebuffer = 0x8D40, kReadFramebuffer = 0x8CA8, kDrawFramebuffer = 0x8CA9,
                   kDrawFramebufferBinding = 0x8CA6, kReadFramebufferBinding = 0x8CAA, kBack = 0x0405,
                   kColorAttachment0 = 0x8CE0, kDepthAttachment = 0x8D00, kStencilAttachment = 0x8D20,
                   kColor = 0x1800, kDepth = 0x1801, kStencil = 0x1802, kDrawBuffer0 = 0x8825, kReadBuffer = 0x0C02;

int32_t get_integer(uint32_t name) {
  static Driver<GetIntegerv> get("glGetIntegerv");
  int32_t v = 0;
  get(name, &v);
  return v;
}

// --- Framebuffer 0 --------------------------------------------------------------------------------
// The application's framebuffer 0 is the current surface's framebuffer object: its buffers are
// attachments for the driver, GL_BACK, GL_COLOR, GL_DEPTH and GL_STENCIL for the application.

bool window_bound(uint32_t target) {
  uint32_t window = default_framebuffer();
  return window != 0 &&
         uint32_t(get_integer(target == kReadFramebuffer ? kReadFramebufferBinding : kDrawFramebufferBinding)) == window;
}

uint32_t window_attachment(uint32_t buffer) {
  switch (buffer) {
    case kBack: case kColor: return kColorAttachment0;
    case kDepth: return kDepthAttachment;
    case kStencil: return kStencilAttachment;
    default: return buffer;
  }
}

void es_BindFramebuffer(uint32_t target, uint32_t framebuffer) {
  static Driver<BindFramebuffer> bind("glBindFramebuffer");
  bind(target, framebuffer == 0 ? default_framebuffer() : framebuffer);
  images_target_changed();
}

// A deleted framebuffer that was bound leaves framebuffer 0 bound.
void es_DeleteFramebuffers(int32_t n, const uint32_t* names) {
  static Driver<void (*)(int32_t, const uint32_t*)> remove("glDeleteFramebuffers");
  static Driver<BindFramebuffer> bind("glBindFramebuffer");
  remove(n, names);
  images_target_changed();
  uint32_t window = default_framebuffer();
  if (window == 0) return;
  if (get_integer(kDrawFramebufferBinding) == 0) bind(kDrawFramebuffer, window);
  if (get_integer(kReadFramebufferBinding) == 0) bind(kReadFramebuffer, window);
}

void es_DrawBuffers(int32_t n, const uint32_t* buffers) {
  static Driver<void (*)(int32_t, const uint32_t*)> draw("glDrawBuffers");
  if (n == 1 && buffers && buffers[0] == kBack && window_bound(kDrawFramebuffer)) {
    const uint32_t color = kColorAttachment0;
    draw(1, &color);
    return;
  }
  draw(n, buffers);
}

void es_ReadBuffer(uint32_t buffer) {
  static Driver<void (*)(uint32_t)> read("glReadBuffer");
  read(buffer == kBack && window_bound(kReadFramebuffer) ? kColorAttachment0 : buffer);
}

std::vector<uint32_t> attachments_of(uint32_t target, int32_t n, const uint32_t* attachments) {
  std::vector<uint32_t> out;
  if (attachments && n > 0) out.assign(attachments, attachments + n);
  if (window_bound(target)) std::transform(out.begin(), out.end(), out.begin(), window_attachment);
  return out;
}

void es_InvalidateFramebuffer(uint32_t target, int32_t n, const uint32_t* attachments) {
  static Driver<void (*)(uint32_t, int32_t, const uint32_t*)> invalidate("glInvalidateFramebuffer");
  invalidate(target, n, attachments_of(target, n, attachments).data());
}

void es_InvalidateSubFramebuffer(uint32_t target, int32_t n, const uint32_t* attachments, int32_t x, int32_t y,
                                 int32_t width, int32_t height) {
  static Driver<void (*)(uint32_t, int32_t, const uint32_t*, int32_t, int32_t, int32_t, int32_t)> invalidate(
      "glInvalidateSubFramebuffer");
  invalidate(target, n, attachments_of(target, n, attachments).data(), x, y, width, height);
}

void es_GetFramebufferAttachmentParameteriv(uint32_t target, uint32_t attachment, uint32_t name, int32_t* params) {
  static Driver<void (*)(uint32_t, uint32_t, uint32_t, int32_t*)> get("glGetFramebufferAttachmentParameteriv");
  constexpr uint32_t kObjectType = 0x8CD0;
  constexpr int32_t kDefault = 0x8218, kNone = 0;
  if (!window_bound(target)) return get(target, attachment, name, params);
  get(target, window_attachment(attachment), name, params);
  if (name == kObjectType && params && *params != kNone) *params = kDefault;
}

// --- External textures (GL_OES_EGL_image_external) ---------------------------------------------------
// The images of a SurfaceTexture (framework_surface_texture.cpp) are ordinary two-dimensional textures
// here: GL_TEXTURE_EXTERNAL_OES is GL_TEXTURE_2D for the driver, samplerExternalOES a sampler2D. The
// two targets of a texture unit are thus one: binding either replaces the other.

constexpr uint32_t kExternal = 0x8D65, kExternalBinding = 0x8D67, kTexture2d = 0x0DE1, kTexture2dBinding = 0x8069,
                   kMinFilter = 0x2801, kWrapS = 0x2802, kWrapT = 0x2803;

uint32_t texture_target(uint32_t target) { return target == kExternal ? kTexture2d : target; }

void es_BindTexture(uint32_t target, uint32_t texture) {
  static Driver<void (*)(uint32_t, uint32_t)> bind("glBindTexture");
  images_bound(texture);
  bind(texture_target(target), texture);
  if (target != kExternal || texture == 0) return;
  // An external texture starts with GL_LINEAR and GL_CLAMP_TO_EDGE, and has no mipmap to filter.
  static Driver<void (*)(uint32_t, uint32_t, int32_t*)> get("glGetTexParameteriv");
  static Driver<void (*)(uint32_t, uint32_t, int32_t)> set("glTexParameteri");
  constexpr int32_t kNearestMipmapLinear = 0x2702, kLinear = 0x2601, kRepeat = 0x2901, kClampToEdge = 0x812F;
  int32_t v = 0;
  get(kTexture2d, kMinFilter, &v);
  if (v != kNearestMipmapLinear) return;  // the application's own, or already set here
  set(kTexture2d, kMinFilter, kLinear);
  for (uint32_t wrap : {kWrapS, kWrapT}) {
    get(kTexture2d, wrap, &v);
    if (v == kRepeat) set(kTexture2d, wrap, kClampToEdge);
  }
}

void es_TexParameteri(uint32_t target, uint32_t name, int32_t value) {
  static Driver<void (*)(uint32_t, uint32_t, int32_t)> set("glTexParameteri");
  set(texture_target(target), name, value);
}
void es_TexParameterf(uint32_t target, uint32_t name, float value) {
  static Driver<void (*)(uint32_t, uint32_t, float)> set("glTexParameterf");
  set(texture_target(target), name, value);
}
void es_TexParameteriv(uint32_t target, uint32_t name, const int32_t* values) {
  static Driver<void (*)(uint32_t, uint32_t, const int32_t*)> set("glTexParameteriv");
  set(texture_target(target), name, values);
}
void es_TexParameterfv(uint32_t target, uint32_t name, const float* values) {
  static Driver<void (*)(uint32_t, uint32_t, const float*)> set("glTexParameterfv");
  set(texture_target(target), name, values);
}
void es_GetTexParameteriv(uint32_t target, uint32_t name, int32_t* values) {
  static Driver<void (*)(uint32_t, uint32_t, int32_t*)> get("glGetTexParameteriv");
  get(texture_target(target), name, values);
}
void es_GetTexParameterfv(uint32_t target, uint32_t name, float* values) {
  static Driver<void (*)(uint32_t, uint32_t, float*)> get("glGetTexParameterfv");
  get(texture_target(target), name, values);
}

// OpenGL ES 1.x enables the target to texture with.
void es_Enable(uint32_t capability) {
  static Driver<void (*)(uint32_t)> enable("glEnable");
  enable(texture_target(capability));
}
void es_Disable(uint32_t capability) {
  static Driver<void (*)(uint32_t)> disable("glDisable");
  disable(texture_target(capability));
}
uint8_t es_IsEnabled(uint32_t capability) {
  static Driver<uint8_t (*)(uint32_t)> is("glIsEnabled");
  return is(texture_target(capability));
}

// --- State -----------------------------------------------------------------------------------------

uint32_t state_name(uint32_t name) { return name == kExternalBinding ? kTexture2dBinding : name; }

// ES 3.0's answers where the driver gives its own.
template <typename T>
void fix_state(uint32_t name, T* values) {
  if (!values) return;
  switch (name) {
    case kDrawFramebufferBinding: case kReadFramebufferBinding:
      if (uint32_t(values[0]) != 0 && uint32_t(values[0]) == default_framebuffer()) values[0] = T(0);
      return;
    case 0x821B: values[0] = T(3); return;  // GL_MAJOR_VERSION
    case 0x821C: values[0] = T(0); return;  // GL_MINOR_VERSION
    case 0x821D: {                          // GL_NUM_EXTENSIONS
      std::string_view all = es_extensions();
      values[0] = T(1 + std::count(all.begin(), all.end(), ' '));
      return;
    }
    case kDrawBuffer0:
      if (uint32_t(values[0]) == kColorAttachment0 && window_bound(kDrawFramebuffer)) values[0] = T(kBack);
      return;
    case kReadBuffer:
      if (uint32_t(values[0]) == kColorAttachment0 && window_bound(kReadFramebuffer)) values[0] = T(kBack);
      return;
    default: return;
  }
}

void es_GetIntegerv(uint32_t name, int32_t* values) {
  static Driver<GetIntegerv> get("glGetIntegerv");
  get(state_name(name), values);
  fix_state(name, values);
}

void es_GetInteger64v(uint32_t name, int64_t* values) {
  static Driver<void (*)(uint32_t, int64_t*)> get("glGetInteger64v");
  get(state_name(name), values);
  fix_state(name, values);
}

void es_GetFloatv(uint32_t name, float* values) {
  static Driver<void (*)(uint32_t, float*)> get("glGetFloatv");
  get(state_name(name), values);
  fix_state(name, values);
}

const uint8_t* bytes(const char* s) { return reinterpret_cast<const uint8_t*>(s); }

const uint8_t* es_GetString(uint32_t name) {
  static Driver<const uint8_t* (*)(uint32_t)> get("glGetString");
  const bool es1 = context_version() == 1;
  switch (name) {
    case 0x1F02: return bytes(es1 ? "OpenGL ES-CM 1.1 AnyAndroid" : "OpenGL ES 3.0 AnyAndroid");
    case 0x8B8C: return es1 ? get(name | 0x80000000u) : bytes("OpenGL ES GLSL ES 3.00");  // ES 1.1 has no such name
    case 0x1F03: return bytes(es_extensions());
    default: return get(name);  // vendor, renderer; GL_INVALID_ENUM for the rest
  }
}

const uint8_t* es_GetStringi(uint32_t name, uint32_t index) {
  static Driver<const uint8_t* (*)(uint32_t, uint32_t)> get("glGetStringi");
  // ES 3.0 only: one list for the process, never destroyed.
  static const auto* all = [] {
    auto* list = new std::vector<std::string>;
    std::string_view rest = es_extensions();
    while (!rest.empty()) {
      size_t space = std::min(rest.find(' '), rest.size());
      list->emplace_back(rest.substr(0, space));
      rest.remove_prefix(std::min(space + 1, rest.size()));
    }
    return list;
  }();
  if (name == 0x1F03 && index < all->size()) return bytes((*all)[index].c_str());
  return get(name, 0xFFFFFFFFu);  // GL_INVALID_ENUM or GL_INVALID_VALUE
}

// --- Shaders ---------------------------------------------------------------------------------------

bool name_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// External textures in a shader: samplerExternalOES is a sampler2D, and the directives that ask for
// it, which the driver would refuse, become blank lines (the line numbers of its log stay right).
void plain_samplers(std::string& source) {
  constexpr std::string_view kSampler = "samplerExternalOES", kExtension = "GL_OES_EGL_image_external";
  if (source.find(kSampler) == std::string::npos && source.find(kExtension) == std::string::npos) return;
  for (size_t line = 0; line < source.size();) {
    const size_t end = std::min(source.find('\n', line), source.size());
    std::string_view text(source.data() + line, end - line);
    const size_t hash = text.find_first_not_of(" \t\r");
    if (hash != std::string_view::npos && text[hash] == '#' && text.find(kExtension) != std::string_view::npos) {
      const size_t word = text.find_first_not_of(" \t", hash + 1);
      if (word != std::string_view::npos && text.compare(word, 9, "extension") == 0) source.replace(line, end - line, end - line, ' ');
    }
    line = end + 1;
  }
  for (size_t at = 0; (at = source.find(kSampler, at)) != std::string::npos;) {
    const size_t end = at + kSampler.size();
    if ((at > 0 && name_char(source[at - 1])) || (end < source.size() && name_char(source[end]))) {
      at = end;
      continue;
    }
    source.replace(at, kSampler.size(), "sampler2D");
  }
}

// The strings joined; without #version, a shader is GLSL ES 1.00, which a desktop driver would
// read as GLSL 1.10 (ARB_ES2_compatibility reads "#version 100").
void es_ShaderSource(uint32_t shader, int32_t count, const char* const* strings, const int32_t* lengths) {
  static Driver<void (*)(uint32_t, int32_t, const char* const*, const int32_t*)> source("glShaderSource");
  if (count <= 0 || !strings) return source(shader, count, strings, lengths);
  std::string all;
  for (int32_t i = 0; i < count; ++i) {
    if (!strings[i]) continue;
    if (lengths && lengths[i] >= 0) {
      all.append(strings[i], size_t(lengths[i]));
    } else {
      all.append(strings[i]);
    }
  }
  // #version may follow spaces and comments.
  size_t i = 0;
  for (;;) {
    i = std::min(all.find_first_not_of(" \t\r\n\f\v", i), all.size());
    if (all.compare(i, 2, "//") == 0) {
      i = std::min(all.find('\n', i), all.size());
    } else if (all.compare(i, 2, "/*") == 0) {
      size_t end = all.find("*/", i + 2);
      i = end == std::string::npos ? all.size() : end + 2;
    } else {
      break;
    }
  }
  if (all.compare(i, 8, "#version") != 0) all.insert(0, "#version 100\n#line 1\n");
  plain_samplers(all);
  const char* text = all.c_str();
  source(shader, 1, &text, nullptr);
}

// --- Textures and vertices: formats of ES extensions --------------------------------------------

constexpr uint32_t kHalfFloatOes = 0x8D61, kHalfFloat = 0x140B, kFloat = 0x1406, kBgra = 0x80E1, kRgba8 = 0x8058,
                   kEtc1 = 0x8D64, kEtc2Rgb8 = 0x9274;

uint32_t component_type(uint32_t type) { return type == kHalfFloatOes ? kHalfFloat : type; }

// The internal format of an unsized one: GL_BGRA_EXT is no internal format of desktop OpenGL, and
// an unsized format with float components (OES_texture_float) would keep eight bits of them.
int32_t internal_format(int32_t format, uint32_t type) {
  if (uint32_t(format) == kBgra) return kRgba8;
  const uint32_t t = component_type(type);
  if (t != kFloat && t != kHalfFloat) return format;
  const bool half = t == kHalfFloat;
  switch (format) {
    case 0x1908: return half ? 0x881A : 0x8814;  // GL_RGBA
    case 0x1907: return half ? 0x881B : 0x8815;  // GL_RGB
    case 0x1906: return half ? 0x881C : 0x8816;  // GL_ALPHA
    case 0x1909: return half ? 0x881E : 0x8818;  // GL_LUMINANCE
    case 0x190A: return half ? 0x881F : 0x8819;  // GL_LUMINANCE_ALPHA
    default: return format;
  }
}

void es_TexImage2D(uint32_t target, int32_t level, int32_t internal, int32_t width, int32_t height, int32_t border,
                   uint32_t format, uint32_t type, const void* pixels) {
  if (target == kTexture2d && level == 0) images_replaced();
  static Driver<void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*)> image(
      "glTexImage2D");
  image(target, level, internal_format(internal, type), width, height, border, format, component_type(type), pixels);
}

void es_TexSubImage2D(uint32_t target, int32_t level, int32_t x, int32_t y, int32_t width, int32_t height,
                      uint32_t format, uint32_t type, const void* pixels) {
  static Driver<void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*)> image(
      "glTexSubImage2D");
  if (target == kTexture2d) images_before_read();  // the rest of the image stays
  image(target, level, x, y, width, height, format, component_type(type), pixels);
  if (target == kTexture2d) images_written();
}

void es_CompressedTexImage2D(uint32_t target, int32_t level, uint32_t internal, int32_t width, int32_t height,
                             int32_t border, int32_t size, const void* data) {
  static Driver<void (*)(uint32_t, int32_t, uint32_t, int32_t, int32_t, int32_t, int32_t, const void*)> image(
      "glCompressedTexImage2D");
  if (target == kTexture2d && level == 0) images_replaced();
  // Every ETC1 block is an ETC2 RGB8 block with the same meaning.
  image(target, level, internal == kEtc1 ? kEtc2Rgb8 : internal, width, height, border, size, data);
}

void es_ReadPixels(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t format, uint32_t type, void* pixels) {
  static Driver<void (*)(int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, void*)> read("glReadPixels");
  images_before_read();
  read(x, y, width, height, format, component_type(type), pixels);
}

void es_VertexAttribPointer(uint32_t index, int32_t size, uint32_t type, uint8_t normalized, int32_t stride,
                            const void* pointer) {
  static Driver<void (*)(uint32_t, int32_t, uint32_t, uint8_t, int32_t, const void*)> set("glVertexAttribPointer");
  set(index, size, component_type(type), normalized, stride, pointer);
}

// --- Textures made from images (egl_image.h) ---------------------------------------------------------
// The commands that use them, write to them, end them, or let others see what was written.

void es_EGLImageTargetTexture2DOES(uint32_t target, void* image) {
  image_target_texture(target, int64_t(reinterpret_cast<intptr_t>(image)));
}
// No renderbuffer has a buffer's memory: "unable to specify a renderbuffer using the supplied image".
void es_EGLImageTargetRenderbufferStorageOES(uint32_t, void*) {
  static Driver<void (*)()> end("glEnd");
  end();  // GL_INVALID_OPERATION outside glBegin
}

#define AA_THROUGH(R, name, params, args)       \
  R es_##name params {                          \
    static Driver<R(*) params> f("gl" #name);   \
    AA_BEFORE;                                  \
    return f args;                              \
  }
#define AA_BEFORE images_before_draw()
AA_THROUGH(void, DrawArrays, (uint32_t mode, int32_t first, int32_t count), (mode, first, count))
AA_THROUGH(void, DrawArraysIndirect, (uint32_t mode, const void* at), (mode, at))
AA_THROUGH(void, DrawArraysInstanced, (uint32_t mode, int32_t first, int32_t count, int32_t n), (mode, first, count, n))
AA_THROUGH(void, DrawElements, (uint32_t mode, int32_t count, uint32_t type, const void* at), (mode, count, type, at))
AA_THROUGH(void, DrawElementsBaseVertex, (uint32_t mode, int32_t count, uint32_t type, const void* at, int32_t base),
           (mode, count, type, at, base))
AA_THROUGH(void, DrawElementsIndirect, (uint32_t mode, uint32_t type, const void* at), (mode, type, at))
AA_THROUGH(void, DrawElementsInstanced, (uint32_t mode, int32_t count, uint32_t type, const void* at, int32_t n), (mode, count, type, at, n))
AA_THROUGH(void, DrawElementsInstancedBaseVertex, (uint32_t mode, int32_t count, uint32_t type, const void* at, int32_t n, int32_t base),
           (mode, count, type, at, n, base))
AA_THROUGH(void, DrawRangeElements, (uint32_t mode, uint32_t start, uint32_t end, int32_t count, uint32_t type, const void* at),
           (mode, start, end, count, type, at))
AA_THROUGH(void, DrawRangeElementsBaseVertex,
           (uint32_t mode, uint32_t start, uint32_t end, int32_t count, uint32_t type, const void* at, int32_t base),
           (mode, start, end, count, type, at, base))
AA_THROUGH(void, Clear, (uint32_t buffers), (buffers))
AA_THROUGH(void, ClearBufferfi, (uint32_t buffer, int32_t which, float depth, int32_t stencil), (buffer, which, depth, stencil))
AA_THROUGH(void, ClearBufferfv, (uint32_t buffer, int32_t which, const float* v), (buffer, which, v))
AA_THROUGH(void, ClearBufferiv, (uint32_t buffer, int32_t which, const int32_t* v), (buffer, which, v))
AA_THROUGH(void, ClearBufferuiv, (uint32_t buffer, int32_t which, const uint32_t* v), (buffer, which, v))
AA_THROUGH(void, BlitFramebuffer,
           (int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, int32_t f0, int32_t g, int32_t h, uint32_t buffers, uint32_t filter),
           (a, b, c, d, e, f0, g, h, buffers, filter))
#undef AA_BEFORE
#define AA_BEFORE images_before_read()
AA_THROUGH(void, DispatchCompute, (uint32_t x, uint32_t y, uint32_t z), (x, y, z))
AA_THROUGH(void, DispatchComputeIndirect, (intptr_t at), (at))
AA_THROUGH(void, GenerateMipmap, (uint32_t target), (target))
#undef AA_BEFORE
#define AA_BEFORE images_flush()
AA_THROUGH(void, Flush, (), ())
AA_THROUGH(void, Finish, (), ())
AA_THROUGH(void*, FenceSync, (uint32_t condition, uint32_t flags), (condition, flags))
AA_THROUGH(uint32_t, ClientWaitSync, (void* sync, uint32_t flags, uint64_t nanos), (sync, flags, nanos))
#undef AA_BEFORE
#define AA_BEFORE images_target_changed()
AA_THROUGH(void, FramebufferTexture, (uint32_t target, uint32_t attachment, uint32_t texture, int32_t level),
           (target, attachment, texture, level))
AA_THROUGH(void, FramebufferTexture2D, (uint32_t target, uint32_t attachment, uint32_t kind, uint32_t texture, int32_t level),
           (target, attachment, texture_target(kind), texture, level))
AA_THROUGH(void, FramebufferTextureLayer, (uint32_t target, uint32_t attachment, uint32_t texture, int32_t level, int32_t layer),
           (target, attachment, texture, level, layer))
AA_THROUGH(void, FramebufferRenderbuffer, (uint32_t target, uint32_t attachment, uint32_t kind, uint32_t renderbuffer),
           (target, attachment, kind, renderbuffer))
#undef AA_BEFORE
#define AA_BEFORE images_deleted(n, textures)
AA_THROUGH(void, DeleteTextures, (int32_t n, const uint32_t* textures), (n, textures))
#undef AA_BEFORE
#define AA_BEFORE \
  if (target == kTexture2d) images_replaced()
AA_THROUGH(void, TexStorage2D, (uint32_t target, int32_t levels, uint32_t internal, int32_t width, int32_t height),
           (target, levels, internal, width, height))
#undef AA_BEFORE
#undef AA_THROUGH

void es_CopyTexImage2D(uint32_t target, int32_t level, uint32_t internal, int32_t x, int32_t y, int32_t width, int32_t height,
                       int32_t border) {
  static Driver<void (*)(uint32_t, int32_t, uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t)> copy("glCopyTexImage2D");
  images_before_read();
  if (target == kTexture2d && level == 0) images_replaced();
  copy(target, level, internal, x, y, width, height, border);
}

void es_CopyTexSubImage2D(uint32_t target, int32_t level, int32_t to_x, int32_t to_y, int32_t x, int32_t y, int32_t width,
                          int32_t height) {
  static Driver<void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t)> copy("glCopyTexSubImage2D");
  images_before_read();
  copy(target, level, to_x, to_y, x, y, width, height);
  if (target == kTexture2d) images_written();
}

// --- OpenGL ES 1.x: what desktop OpenGL only has with doubles, and the fixed-point functions ----------

constexpr float kOne = 65536.0f;
float real(int32_t x) { return float(x) / kOne; }
int32_t fixed(float f) {
  return int32_t(std::clamp(double(f) * 65536.0, -2147483648.0, 2147483647.0));
}

// Whether the values of a parameter are names or booleans, which the fixed-point functions take as
// they are, not in 16.16.
bool plain_value(uint32_t name) {
  switch (name) {
    case 0x0B65:                                                                 // GL_FOG_MODE
    case 0x0B52:                                                                 // GL_LIGHT_MODEL_TWO_SIDE
    case 0x2200: case 0x8571: case 0x8572:                                       // GL_TEXTURE_ENV_MODE, GL_COMBINE_*
    case 0x8580: case 0x8581: case 0x8582: case 0x8588: case 0x8589: case 0x858A:  // GL_SRC*
    case 0x8590: case 0x8591: case 0x8592: case 0x8598: case 0x8599: case 0x859A:  // GL_OPERAND*
    case 0x8862:                                                                 // GL_COORD_REPLACE_OES
    case 0x2800: case 0x2801: case 0x2802: case 0x2803: case 0x8191:             // filters, wraps, GL_GENERATE_MIPMAP
      return true;
    default: return false;
  }
}

// How many values a vector parameter has.
int value_count(uint32_t name) {
  switch (name) {
    case 0x0B53: case 0x0B66: case 0x2201:                          // ambient light model, fog colour, GL_TEXTURE_ENV_COLOR
    case 0x1200: case 0x1201: case 0x1202: case 0x1203: case 0x1600:  // light and material colours, GL_POSITION
    case 0x1602: case 0x8B9D: return 4;                              // GL_AMBIENT_AND_DIFFUSE, GL_TEXTURE_CROP_RECT_OES
    case 0x1204: case 0x8129: return 3;                              // GL_SPOT_DIRECTION, GL_POINT_DISTANCE_ATTENUATION
    default: return 1;
  }
}

struct Reals {
  float v[4] = {};
  Reals(uint32_t name, const int32_t* x) {
    for (int i = 0; x && i < value_count(name); ++i) v[i] = plain_value(name) ? float(x[i]) : real(x[i]);
  }
};
void to_fixed(uint32_t name, const float* f, int32_t* x) {
  for (int i = 0; x && i < value_count(name); ++i) x[i] = plain_value(name) ? int32_t(f[i]) : fixed(f[i]);
}

using Doubles6 = void (*)(double, double, double, double, double, double);
void es_Frustumf(float l, float r, float b, float t, float n, float f) {
  static Driver<Doubles6> frustum("glFrustum");
  frustum(l, r, b, t, n, f);
}
void es_Orthof(float l, float r, float b, float t, float n, float f) {
  static Driver<Doubles6> ortho("glOrtho");
  ortho(l, r, b, t, n, f);
}
void es_Frustumx(int32_t l, int32_t r, int32_t b, int32_t t, int32_t n, int32_t f) {
  es_Frustumf(real(l), real(r), real(b), real(t), real(n), real(f));
}
void es_Orthox(int32_t l, int32_t r, int32_t b, int32_t t, int32_t n, int32_t f) {
  es_Orthof(real(l), real(r), real(b), real(t), real(n), real(f));
}
void es_ClipPlanef(uint32_t plane, const float* equation) {
  static Driver<void (*)(uint32_t, const double*)> clip("glClipPlane");
  const double e[4] = {equation[0], equation[1], equation[2], equation[3]};
  clip(plane, e);
}
void es_ClipPlanex(uint32_t plane, const int32_t* equation) {
  const float e[4] = {real(equation[0]), real(equation[1]), real(equation[2]), real(equation[3])};
  es_ClipPlanef(plane, e);
}
void es_GetClipPlanef(uint32_t plane, float* equation) {
  static Driver<void (*)(uint32_t, double*)> get("glGetClipPlane");
  double e[4] = {};
  get(plane, e);
  for (int i = 0; i < 4; ++i) equation[i] = float(e[i]);
}
void es_GetClipPlanex(uint32_t plane, int32_t* equation) {
  float e[4] = {};
  es_GetClipPlanef(plane, e);
  for (int i = 0; i < 4; ++i) equation[i] = fixed(e[i]);
}

void es_AlphaFuncx(uint32_t func, int32_t ref) {
  static Driver<void (*)(uint32_t, float)> f("glAlphaFunc");
  f(func, real(ref));
}
void es_ClearColorx(int32_t r, int32_t g, int32_t b, int32_t a) {
  static Driver<void (*)(float, float, float, float)> f("glClearColor");
  f(real(r), real(g), real(b), real(a));
}
void es_ClearDepthx(int32_t depth) {
  static Driver<void (*)(float)> f("glClearDepthf");
  f(real(depth));
}
void es_Color4x(int32_t r, int32_t g, int32_t b, int32_t a) {
  static Driver<void (*)(float, float, float, float)> f("glColor4f");
  f(real(r), real(g), real(b), real(a));
}
void es_DepthRangex(int32_t n, int32_t f_) {
  static Driver<void (*)(float, float)> f("glDepthRangef");
  f(real(n), real(f_));
}
void es_LineWidthx(int32_t width) {
  static Driver<void (*)(float)> f("glLineWidth");
  f(real(width));
}
void es_PointSizex(int32_t size) {
  static Driver<void (*)(float)> f("glPointSize");
  f(real(size));
}
void es_PolygonOffsetx(int32_t factor, int32_t units) {
  static Driver<void (*)(float, float)> f("glPolygonOffset");
  f(real(factor), real(units));
}
void es_SampleCoveragex(int32_t value, uint8_t invert) {
  static Driver<void (*)(float, uint8_t)> f("glSampleCoverage");
  f(real(value), invert);
}
void es_Normal3x(int32_t x, int32_t y, int32_t z) {
  static Driver<void (*)(float, float, float)> f("glNormal3f");
  f(real(x), real(y), real(z));
}
void es_MultiTexCoord4x(uint32_t unit, int32_t s, int32_t t, int32_t r, int32_t q) {
  static Driver<void (*)(uint32_t, float, float, float, float)> f("glMultiTexCoord4f");
  f(unit, real(s), real(t), real(r), real(q));
}
void es_Rotatex(int32_t angle, int32_t x, int32_t y, int32_t z) {
  static Driver<void (*)(float, float, float, float)> f("glRotatef");
  f(real(angle), real(x), real(y), real(z));
}
void es_Scalex(int32_t x, int32_t y, int32_t z) {
  static Driver<void (*)(float, float, float)> f("glScalef");
  f(real(x), real(y), real(z));
}
void es_Translatex(int32_t x, int32_t y, int32_t z) {
  static Driver<void (*)(float, float, float)> f("glTranslatef");
  f(real(x), real(y), real(z));
}
void matrix(Driver<void (*)(const float*)>& f, const int32_t* m) {
  float v[16];
  for (int i = 0; i < 16; ++i) v[i] = real(m[i]);
  f(static_cast<const float*>(v));
}
void es_LoadMatrixx(const int32_t* m) {
  static Driver<void (*)(const float*)> f("glLoadMatrixf");
  matrix(f, m);
}
void es_MultMatrixx(const int32_t* m) {
  static Driver<void (*)(const float*)> f("glMultMatrixf");
  matrix(f, m);
}

// The parameter functions: one value, a vector, and the queries.
using Param2 = void (*)(uint32_t, const float*);
using Param3 = void (*)(uint32_t, uint32_t, const float*);
using Query3 = void (*)(uint32_t, uint32_t, float*);
void es_Fogxv(uint32_t name, const int32_t* x) {
  static Driver<Param2> f("glFogfv");
  f(name, static_cast<const float*>(Reals(name, x).v));
}
void es_Fogx(uint32_t name, int32_t x) { es_Fogxv(name, &x); }
void es_LightModelxv(uint32_t name, const int32_t* x) {
  static Driver<Param2> f("glLightModelfv");
  f(name, static_cast<const float*>(Reals(name, x).v));
}
void es_LightModelx(uint32_t name, int32_t x) { es_LightModelxv(name, &x); }
void es_PointParameterxv(uint32_t name, const int32_t* x) {
  static Driver<Param2> f("glPointParameterfv");
  f(name, static_cast<const float*>(Reals(name, x).v));
}
void es_PointParameterx(uint32_t name, int32_t x) { es_PointParameterxv(name, &x); }
void es_Lightxv(uint32_t light, uint32_t name, const int32_t* x) {
  static Driver<Param3> f("glLightfv");
  f(light, name, static_cast<const float*>(Reals(name, x).v));
}
void es_Lightx(uint32_t light, uint32_t name, int32_t x) { es_Lightxv(light, name, &x); }
void es_Materialxv(uint32_t face, uint32_t name, const int32_t* x) {
  static Driver<Param3> f("glMaterialfv");
  f(face, name, static_cast<const float*>(Reals(name, x).v));
}
void es_Materialx(uint32_t face, uint32_t name, int32_t x) { es_Materialxv(face, name, &x); }
void es_TexEnvxv(uint32_t target, uint32_t name, const int32_t* x) {
  static Driver<Param3> f("glTexEnvfv");
  f(target, name, static_cast<const float*>(Reals(name, x).v));
}
void es_TexEnvx(uint32_t target, uint32_t name, int32_t x) { es_TexEnvxv(target, name, &x); }
void es_TexParameterxv(uint32_t target, uint32_t name, const int32_t* x) {
  static Driver<Param3> f("glTexParameterfv");
  f(texture_target(target), name, static_cast<const float*>(Reals(name, x).v));
}
void es_TexParameterx(uint32_t target, uint32_t name, int32_t x) { es_TexParameterxv(target, name, &x); }
void query(Driver<Query3>& f, uint32_t target, uint32_t name, int32_t* x) {
  float v[4] = {};
  f(target, name, static_cast<float*>(v));
  to_fixed(name, v, x);
}
void es_GetLightxv(uint32_t light, uint32_t name, int32_t* x) {
  static Driver<Query3> f("glGetLightfv");
  query(f, light, name, x);
}
void es_GetMaterialxv(uint32_t face, uint32_t name, int32_t* x) {
  static Driver<Query3> f("glGetMaterialfv");
  query(f, face, name, x);
}
void es_GetTexEnvxv(uint32_t target, uint32_t name, int32_t* x) {
  static Driver<Query3> f("glGetTexEnvfv");
  query(f, target, name, x);
}
void es_GetTexParameterxv(uint32_t target, uint32_t name, int32_t* x) {
  static Driver<Query3> f("glGetTexParameterfv");
  query(f, texture_target(target), name, x);
}

// GL_UNPACK_ALIGNMENT, _ROW_LENGTH, _SKIP_ROWS, _SKIP_PIXELS, those of GL_PACK_ sixteen further, and plain rows.
constexpr uint32_t kStores[] = {0x0CF5, 0x0CF2, 0x0CF3, 0x0CF4}, kPackStores = 0x10, kPackBuffer = 0x88EB, kUnpackBuffer = 0x88EC;
constexpr int32_t kPlain[] = {1, 0, 0, 0};

const std::unordered_map<std::string_view, void*>& wrappers() {
  static const auto* all = new std::unordered_map<std::string_view, void*>{
#define AA_ES(name) {"gl" #name, reinterpret_cast<void*>(&es_##name)}
      AA_ES(BindFramebuffer), AA_ES(DeleteFramebuffers), AA_ES(DrawBuffers), AA_ES(ReadBuffer),
      AA_ES(InvalidateFramebuffer), AA_ES(InvalidateSubFramebuffer), AA_ES(GetFramebufferAttachmentParameteriv),
      AA_ES(BindTexture), AA_ES(TexParameteri), AA_ES(TexParameterf), AA_ES(TexParameteriv), AA_ES(TexParameterfv),
      AA_ES(GetTexParameteriv), AA_ES(GetTexParameterfv), AA_ES(Enable), AA_ES(Disable), AA_ES(IsEnabled),
      AA_ES(GetIntegerv), AA_ES(GetInteger64v), AA_ES(GetFloatv), AA_ES(GetString), AA_ES(GetStringi),
      AA_ES(ShaderSource), AA_ES(TexImage2D), AA_ES(TexSubImage2D), AA_ES(CompressedTexImage2D), AA_ES(ReadPixels),
      AA_ES(VertexAttribPointer), AA_ES(EGLImageTargetTexture2DOES), AA_ES(EGLImageTargetRenderbufferStorageOES),
      AA_ES(DrawArrays), AA_ES(DrawArraysIndirect), AA_ES(DrawArraysInstanced), AA_ES(DrawElements),
      AA_ES(DrawElementsBaseVertex), AA_ES(DrawElementsIndirect), AA_ES(DrawElementsInstanced),
      AA_ES(DrawElementsInstancedBaseVertex), AA_ES(DrawRangeElements), AA_ES(DrawRangeElementsBaseVertex), AA_ES(Clear),
      AA_ES(ClearBufferfi), AA_ES(ClearBufferfv), AA_ES(ClearBufferiv), AA_ES(ClearBufferuiv), AA_ES(BlitFramebuffer),
      AA_ES(DispatchCompute), AA_ES(DispatchComputeIndirect), AA_ES(GenerateMipmap), AA_ES(Flush), AA_ES(Finish),
      AA_ES(FenceSync), AA_ES(ClientWaitSync), AA_ES(FramebufferTexture), AA_ES(FramebufferTexture2D),
      AA_ES(FramebufferTextureLayer), AA_ES(FramebufferRenderbuffer), AA_ES(DeleteTextures), AA_ES(TexStorage2D),
      AA_ES(CopyTexImage2D), AA_ES(CopyTexSubImage2D),
      AA_ES(Frustumf), AA_ES(Orthof), AA_ES(Frustumx), AA_ES(Orthox), AA_ES(ClipPlanef), AA_ES(ClipPlanex),
      AA_ES(GetClipPlanef), AA_ES(GetClipPlanex), AA_ES(AlphaFuncx), AA_ES(ClearColorx), AA_ES(ClearDepthx),
      AA_ES(Color4x), AA_ES(DepthRangex), AA_ES(LineWidthx), AA_ES(PointSizex), AA_ES(PolygonOffsetx),
      AA_ES(SampleCoveragex), AA_ES(Normal3x), AA_ES(MultiTexCoord4x), AA_ES(Rotatex), AA_ES(Scalex),
      AA_ES(Translatex), AA_ES(LoadMatrixx), AA_ES(MultMatrixx), AA_ES(Fogxv), AA_ES(Fogx), AA_ES(LightModelxv),
      AA_ES(LightModelx), AA_ES(PointParameterxv), AA_ES(PointParameterx), AA_ES(Lightxv), AA_ES(Lightx),
      AA_ES(Materialxv), AA_ES(Materialx), AA_ES(TexEnvxv), AA_ES(TexEnvx), AA_ES(TexParameterxv),
      AA_ES(TexParameterx), AA_ES(GetLightxv), AA_ES(GetMaterialxv), AA_ES(GetTexEnvxv), AA_ES(GetTexParameterxv),
#undef AA_ES
      {"glDiscardFramebufferEXT", reinterpret_cast<void*>(&es_InvalidateFramebuffer)},
  };
  return *all;
}

}  // namespace

PlainRows::PlainRows(Way way) : pack_(way == Way::kPack) {
  static Driver<void (*)(uint32_t, uint32_t)> bind("glBindBuffer");
  static Driver<void (*)(uint32_t, int32_t)> store("glPixelStorei");
  buffer_ = get_integer(pack_ ? 0x88ED : 0x88EF);  // GL_PIXEL_PACK_BUFFER_BINDING, GL_PIXEL_UNPACK_BUFFER_BINDING
  if (buffer_) bind(pack_ ? kPackBuffer : kUnpackBuffer, 0u);
  for (int i = 0; i < 4; ++i) {
    const uint32_t name = kStores[i] + (pack_ ? kPackStores : 0);
    had_[i] = get_integer(name);
    if (had_[i] != kPlain[i]) store(name, kPlain[i]);
  }
}
PlainRows::~PlainRows() {
  static Driver<void (*)(uint32_t, uint32_t)> bind("glBindBuffer");
  static Driver<void (*)(uint32_t, int32_t)> store("glPixelStorei");
  for (int i = 0; i < 4; ++i) {
    if (had_[i] != kPlain[i]) store(kStores[i] + (pack_ ? kPackStores : 0), had_[i]);
  }
  if (buffer_) bind(pack_ ? kPackBuffer : kUnpackBuffer, uint32_t(buffer_));
}

const char* es_extensions() {
  return context_version() == 1
             ? "GL_OES_byte_coordinates GL_OES_fixed_point GL_OES_single_precision GL_OES_compressed_ETC1_RGB8_texture "
               "GL_OES_framebuffer_object GL_OES_rgb8_rgba8 GL_OES_depth24 GL_OES_packed_depth_stencil "
               "GL_OES_texture_npot GL_OES_mapbuffer GL_OES_EGL_image GL_OES_EGL_image_external "
               "GL_EXT_texture_format_BGRA8888"
             : "GL_OES_element_index_uint GL_OES_texture_npot GL_OES_rgb8_rgba8 GL_OES_depth24 GL_OES_depth_texture "
               "GL_OES_packed_depth_stencil GL_OES_standard_derivatives GL_OES_vertex_array_object "
               "GL_OES_vertex_half_float GL_OES_texture_float GL_OES_texture_half_float GL_OES_mapbuffer "
               "GL_OES_compressed_ETC1_RGB8_texture GL_OES_EGL_image GL_OES_EGL_image_external "
               "GL_OES_EGL_image_external_essl3 "
               "GL_EXT_texture_format_BGRA8888 GL_EXT_read_format_bgra "
               "GL_EXT_color_buffer_float GL_EXT_texture_filter_anisotropic GL_EXT_blend_minmax "
               "GL_EXT_discard_framebuffer";
}

void* es_proc(const char* name) {
  const auto& all = wrappers();
  if (auto it = all.find(name); it != all.end()) return it->second;
  // Without the suffix: a wrapper comes before the driver's own function of the extension.
  std::string_view base = name;
  std::string plain;
  for (std::string_view suffix : {"OES", "EXT", "KHR", "ANGLE"}) {
    if (base.size() > suffix.size() && base.ends_with(suffix)) plain = base.substr(0, base.size() - suffix.size());
  }
  if (auto it = all.find(plain); it != all.end()) return it->second;
  if (void* p = proc(name)) return p;
  if (!plain.empty()) return proc(plain.c_str());
  // ES 3.2 functions that desktop OpenGL only has as extensions.
  if (base == "glPrimitiveBoundingBox") return proc("glPrimitiveBoundingBoxARB");
  if (base == "glBlendBarrier") return proc("glBlendBarrierKHR");
  return nullptr;
}

}  // namespace aa::bridge::gl
