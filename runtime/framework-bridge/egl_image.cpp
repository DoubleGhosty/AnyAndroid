// EGLImage of an AHardwareBuffer and its textures: see egl_image.h. After EGL_KHR_image_base,
// EGL_ANDROID_image_native_buffer, GL_OES_EGL_image and GL_OES_EGL_image_external.
//
// Not done: buffers of several layers or with mipmaps, depth and stencil formats, renderbuffers (GL_INVALID_OPERATION, as
// the extension allows for an image the implementation cannot use), what a compute shader writes.
//
// Handle table: 0x114D (images).
#include "framework-bridge/egl_image.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/log.h"
#include "framework-bridge/gl_host.h"
#include "framework-bridge/gles_host.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/hardware_buffer.h"

namespace aa::bridge {

using namespace egl;

namespace {

constexpr int32_t kNativeBufferAndroid = 0x3140, kImagePreserved = 0x30D2;

struct EglImage {
  std::shared_ptr<HardwareBuffer> buffer;
};
HandleTable<EglImage>& images() {
  static auto* t = new HandleTable<EglImage>(0x114D);  // never destroyed
  return *t;
}

}  // namespace

int64_t core_create_image(int64_t context, int32_t target, const void* client, const Attributes& attribs) {
  if (target != kNativeBufferAndroid) return fail_long(kEglBadParameter), 0;
  if (context != 0) return fail_long(kEglBadContext), 0;  // the buffer belongs to none
  for (auto [name, value] : attribs) {
    if (name != kImagePreserved || value < 0 || value > 1) return fail_long(kEglBadParameter), 0;
  }
  auto buffer = known_buffer(client);
  if (!buffer) return fail_long(kEglBadParameter), 0;
  if (buffer->description.format == kBufferBlob) return fail_long(kEglBadParameter), 0;
  auto image = std::make_shared<EglImage>();
  image->buffer = std::move(buffer);
  return images().add(std::move(image));
}

// The textures made from the image keep its buffer.
bool core_destroy_image(int64_t image) {
  if (!images().get(image)) return fail(kEglBadParameter), false;
  images().remove(image);
  return true;
}

namespace gl {

namespace {

constexpr uint32_t kTexture2d = 0x0DE1, kTextureExternal = 0x8D65, kTexture2dBinding = 0x8069, kDrawFramebuffer = 0x8CA9,
                   kDrawFramebufferBinding = 0x8CA6, kColorAttachment0 = 0x8CE0, kAttachmentType = 0x8CD0, kAttachmentName = 0x8CD1,
                   kTexture = 0x1702;
constexpr uint32_t kInvalidEnum = 0x0500, kInvalidValue = 0x0501, kInvalidOperation = 0x0502;

// How the pixels of a buffer go to OpenGL and come back.
struct Transfer {
  int32_t internal = 0;
  uint32_t format = 0, type = 0;
  bool converted = false;  // a YUV picture, shown as RGB: goes, and never comes back
};
std::optional<Transfer> transfer_of(uint32_t format) {
  constexpr uint32_t kRgb = 0x1907, kRgba = 0x1908, kBgra = 0x80E1, kRed = 0x1903, kRedInteger = 0x8D94, kRgInteger = 0x8228,
                     kByte = 0x1401, kShort = 0x1403, kHalf = 0x140B;
  switch (format) {
    case kBufferRgba8888: case kBufferImplementationDefined: return Transfer{0x8058, kRgba, kByte};  // GL_RGBA8
    case kBufferRgbx8888: return Transfer{0x8051, kRgba, kByte};                                     // GL_RGB8
    case kBufferRgb888: return Transfer{0x8051, kRgb, kByte};
    case kBufferRgb565: return Transfer{0x8D62, kRgb, 0x8363};         // GL_RGB565, GL_UNSIGNED_SHORT_5_6_5
    case kBufferBgra8888: return Transfer{0x8058, kBgra, kByte};
    case kBufferRgbaF16: return Transfer{0x881A, kRgba, kHalf};        // GL_RGBA16F
    case kBufferRgba1010102: return Transfer{0x8059, kRgba, 0x8368};   // GL_RGB10_A2, GL_UNSIGNED_INT_2_10_10_10_REV
    case kBufferR8: return Transfer{0x8229, kRed, kByte};              // GL_R8
    case kBufferR16: return Transfer{0x8234, kRedInteger, kShort};     // GL_R16UI
    case kBufferRg16: return Transfer{0x823A, kRgInteger, kShort};     // GL_RG16UI
    case kBufferYuv420: case kBufferYv12: case kBufferNv21: case kBufferP010: case kBufferP210: case kBufferY8: case kBufferY16:
      return Transfer{0x8051, kRgba, kByte, true};
    default: return std::nullopt;
  }
}

int32_t get_integer(uint32_t name) {
  static Driver<void (*)(uint32_t, int32_t*)> get("glGetIntegerv");
  int32_t v = 0;
  get(name, &v);
  return v;
}

// The driver sets its error itself: a call it must refuse with that one.
void refuse(uint32_t error) {
  static Driver<void (*)(uint32_t)> enable("glEnable");
  static Driver<void (*)(float)> line_width("glLineWidth");
  static Driver<void (*)()> end("glEnd");
  switch (error) {
    case kInvalidEnum: return enable(0u);
    case kInvalidValue: return line_width(-1.0f);
    default: return end();  // GL_INVALID_OPERATION outside glBegin
  }
}

struct ImageTexture {
  uint32_t name = 0;
  std::shared_ptr<HardwareBuffer> buffer;
  Transfer transfer;
  std::atomic<uint64_t> seen{0};  // the version of the pixels it has
  std::atomic<bool> gone{false};  // deleted, or given another image
};
using ImageTexturePtr = std::shared_ptr<ImageTexture>;

}  // namespace

struct ImageTextures {
  std::mutex lock;
  std::map<uint32_t, ImageTexturePtr> by_name;
  std::atomic<size_t> count{0};

  ImageTexturePtr find(uint32_t name) {
    std::lock_guard<std::mutex> guard(lock);
    auto it = by_name.find(name);
    return it == by_name.end() ? nullptr : it->second;
  }
};
std::shared_ptr<ImageTextures> make_image_textures() { return std::make_shared<ImageTextures>(); }

namespace {

// What the thread's current context drew into since it last flushed, and whether its draw framebuffer has been looked at.
thread_local std::vector<ImageTexturePtr> t_drawn;
thread_local bool t_target_known = false;

ImageTextures* textures_here() {
  ImageTextures* all = image_textures();
  return all && all->count.load(std::memory_order_acquire) > 0 ? all : nullptr;
}

// A texture bound for a moment.
class Bound {
 public:
  explicit Bound(uint32_t name) : before_(uint32_t(get_integer(kTexture2dBinding))), name_(name) {
    if (before_ != name_) bind(name_);
  }
  ~Bound() {
    if (before_ != name_) bind(before_);
  }
  Bound(const Bound&) = delete;
  Bound& operator=(const Bound&) = delete;

 private:
  static void bind(uint32_t name) {
    static Driver<void (*)(uint32_t, uint32_t)> f("glBindTexture");
    f(kTexture2d, name);
  }
  uint32_t before_, name_;
};

void to_card(ImageTexture& t, bool whole) {
  static Driver<void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*)> image("glTexImage2D");
  static Driver<void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*)> part("glTexSubImage2D");
  HardwareBuffer& b = *t.buffer;
  const int32_t width = int32_t(b.description.width), height = int32_t(b.description.height);
  std::lock_guard<std::mutex> guard(b.copying);
  const uint64_t version = b.version.load();
  const void* pixels = b.pixels();
  std::optional<std::vector<uint32_t>> converted;
  if (t.transfer.converted) {
    converted = buffer_rgba(b);
    pixels = converted ? converted->data() : nullptr;
  }
  Bound bound(t.name);
  PlainRows rows(PlainRows::Way::kUnpack);
  if (whole) {
    image(kTexture2d, 0, t.transfer.internal, width, height, 0, t.transfer.format, t.transfer.type, pixels);
  } else if (pixels) {
    part(kTexture2d, 0, 0, 0, width, height, t.transfer.format, t.transfer.type, pixels);
  }
  t.seen.store(version);
}

void to_memory(ImageTexture& t) {
  static Driver<void (*)(uint32_t, int32_t, uint32_t, uint32_t, void*)> get("glGetTexImage");
  if (t.gone || t.transfer.converted) return;
  HardwareBuffer& b = *t.buffer;
  std::lock_guard<std::mutex> guard(b.copying);
  Bound bound(t.name);
  PlainRows rows(PlainRows::Way::kPack);
  get(kTexture2d, 0, t.transfer.format, t.transfer.type, b.pixels());
  t.seen.store(b.version.fetch_add(1) + 1);
}

void note_drawn(const ImageTexturePtr& t) {
  if (std::find(t_drawn.begin(), t_drawn.end(), t) == t_drawn.end()) t_drawn.push_back(t);
}

// Gives back what was drawn into the textures that `which` accepts.
template <typename Which>
void give_back(Which which) {
  for (size_t i = 0; i < t_drawn.size();) {
    if (!which(*t_drawn[i])) {
      ++i;
      continue;
    }
    const ImageTexturePtr t = std::move(t_drawn[i]);
    t_drawn.erase(t_drawn.begin() + ptrdiff_t(i));
    to_memory(*t);
    t_target_known = false;  // the next draw may go there again
  }
}

ImageTexturePtr bound_image(ImageTextures& all) { return all.find(uint32_t(get_integer(kTexture2dBinding))); }

void forget(ImageTextures& all, uint32_t name) {
  std::lock_guard<std::mutex> guard(all.lock);
  auto it = all.by_name.find(name);
  if (it == all.by_name.end()) return;
  it->second->gone = true;
  all.by_name.erase(it);
  all.count.store(all.by_name.size(), std::memory_order_release);
}

void refresh(ImageTextures& all) {
  std::vector<ImageTexturePtr> stale;
  {
    std::lock_guard<std::mutex> guard(all.lock);
    for (const auto& [name, t] : all.by_name) {
      if (t->seen.load() != t->buffer->version.load()) stale.push_back(t);
    }
  }
  for (const ImageTexturePtr& t : stale) to_card(*t, false);
}

}  // namespace

void image_target_texture(uint32_t target, int64_t image) {
  if (target != kTexture2d && target != kTextureExternal) return refuse(kInvalidEnum);
  auto from = images().get(image);
  if (!from) return refuse(kInvalidValue);
  const BufferDescription& d = from->buffer->description;
  const auto transfer = transfer_of(d.format);
  const uint32_t name = uint32_t(get_integer(kTexture2dBinding));
  ImageTextures* all = image_textures();
  // Only an external texture shows YUV, and none shows several layers.
  if (!transfer || !all || name == 0 || d.layers != 1 || (transfer->converted && target != kTextureExternal) ||
      std::max(d.width, d.height) > uint32_t(get_integer(0x0D33))) {  // GL_MAX_TEXTURE_SIZE
    log::warn("GL", "glEGLImageTargetTexture2DOES : tampon de format " + std::to_string(d.format) + ", " + std::to_string(d.width) + "x" +
                        std::to_string(d.height) + "x" + std::to_string(d.layers) + ", refusé");
    return refuse(kInvalidOperation);
  }
  give_back([&](const ImageTexture& t) { return t.name == name || t.buffer == from->buffer; });
  auto t = std::make_shared<ImageTexture>();
  t->name = name;
  t->buffer = from->buffer;
  t->transfer = *transfer;
  forget(*all, name);
  to_card(*t, true);
  std::lock_guard<std::mutex> guard(all->lock);
  all->by_name[name] = std::move(t);
  all->count.store(all->by_name.size(), std::memory_order_release);
  t_target_known = false;
}

void images_before_read() {
  if (ImageTextures* all = textures_here()) refresh(*all);
}

void images_before_draw() {
  ImageTextures* all = textures_here();
  if (!all) return;
  refresh(*all);
  if (t_target_known) return;
  t_target_known = true;
  const uint32_t framebuffer = uint32_t(get_integer(kDrawFramebufferBinding));
  if (framebuffer == 0 || framebuffer == default_framebuffer()) return;
  static Driver<void (*)(uint32_t, uint32_t, uint32_t, int32_t*)> get("glGetFramebufferAttachmentParameteriv");
  for (uint32_t i = 0; i < 8; ++i) {
    int32_t type = 0, name = 0;
    get(kDrawFramebuffer, kColorAttachment0 + i, kAttachmentType, &type);
    if (uint32_t(type) != kTexture) continue;
    get(kDrawFramebuffer, kColorAttachment0 + i, kAttachmentName, &name);
    if (auto t = all->find(uint32_t(name))) note_drawn(t);
  }
}

void images_flush() {
  t_target_known = false;
  if (!t_drawn.empty()) give_back([](const ImageTexture&) { return true; });
}

void images_target_changed() { t_target_known = false; }

// Another texture of the same buffer: it is to see what this context drew into the first.
void images_bound(uint32_t texture) {
  if (t_drawn.empty()) return;
  ImageTextures* all = textures_here();
  const ImageTexturePtr bound = all ? all->find(texture) : nullptr;
  if (bound) give_back([&](const ImageTexture& t) { return t.buffer == bound->buffer && t.name != texture; });
}

void images_written() {
  ImageTextures* all = textures_here();
  if (!all) return;
  if (auto t = bound_image(*all)) note_drawn(t);
}

void images_replaced() {
  ImageTextures* all = textures_here();
  if (!all) return;
  const uint32_t name = uint32_t(get_integer(kTexture2dBinding));
  give_back([&](const ImageTexture& t) { return t.name == name; });
  forget(*all, name);
}

void images_deleted(int32_t n, const uint32_t* textures) {
  ImageTextures* all = textures_here();
  if (!all || !textures) return;
  for (int32_t i = 0; i < n; ++i) {
    give_back([&](const ImageTexture& t) { return t.name == textures[i]; });
    forget(*all, textures[i]);
  }
  t_target_known = false;
}

}  // namespace gl
}  // namespace aa::bridge
