// AHardwareBuffer (libnativewindow, libandroid) and android.hardware.HardwareBuffer. After
// frameworks/native/libs/nativewindow/AHardwareBuffer.cpp, libs/ui/{GraphicBuffer,Gralloc4}.cpp and
// frameworks/base/core/jni/android_hardware_HardwareBuffer.cpp at android-17.0.0_r1.
//
// The allocator is ours, as each phone has its own: rows have no padding, except where Android wants strides of 16
// pixels (android.graphics.ImageFormat: YV12, Y8, DEPTH16, RAW_SENSOR). A format it does not have is refused with the allocator's UNSUPPORTED.
//
// Not done: buffers sent to another process (sockets, parcels), protected memory (allocated as ordinary memory that
// nobody may lock), HDR metadata.
//
// Handle table: 0x114C (one entry per HardwareBuffer object, in mNativeObject).
#include "framework-bridge/hardware_buffer.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "common/log.h"
#include "dex-engine/jni.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/video_output.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kTag = "AHardwareBuffer";
constexpr const char* kClass = "Landroid/hardware/HardwareBuffer;";
// status_t (utils/Errors.h) and AllocationError (android.hardware.graphics.allocator).
constexpr int32_t kOk = 0, kNoMemory = -12, kBadValue = -22, kInvalidOperation = -38, kNoResources = 1, kUnsupportedFormat = 2;

// Bytes of a pixel of the formats of one plane, 0 for the others.
uint32_t pixel_bytes(uint32_t format) {
  switch (format) {
    case kBufferBlob: case kBufferS8: case kBufferR8: return 1;
    case kBufferRgb565: case kBufferD16: case kBufferR16: case kBufferRaw16: return 2;
    case kBufferRgb888: return 3;
    case kBufferRgba8888: case kBufferRgbx8888: case kBufferBgra8888: case kBufferRgba1010102: case kBufferD24:
    case kBufferD24S8: case kBufferD32F: case kBufferRg16: case kBufferImplementationDefined: return 4;
    case kBufferRgbaF16: case kBufferRgba10101010: case kBufferD32FS8: return 8;
    default: return 0;
  }
}

// AHardwareBuffer_formatIsYuv, among the formats above.
bool is_yuv(uint32_t format) {
  switch (format) {
    case kBufferYuv420: case kBufferYv12: case kBufferY8: case kBufferY16: case kBufferNv21: case kBufferP010: case kBufferP210:
    case 0x10: case 0x14:  // YCbCr_422_SP, YCbCr_422_I: refused by the allocator
      return true;
    default: return false;
  }
}

bool refused(bool log, const char* why) {
  if (log) log::error(kTag, why);
  return false;
}

// AHardwareBuffer_isValidDescription.
bool valid(const BufferDescription& d, bool log) {
  if (d.width == 0 || d.height == 0 || d.layers == 0) return refused(log, "Width, height and layers must all be nonzero");
  if (d.reserved0 != 0 || d.reserved1 != 0) return refused(log, "AHardwareBuffer_Desc::rfu fields must be 0");
  if (d.format == kBufferBlob) {
    if (d.height != 1 || d.layers != 1) return refused(log, "Height and layers must be 1 for AHARDWAREBUFFER_FORMAT_BLOB");
    if (d.usage & (kUsageSampled | kUsageFramebuffer | kUsageMipmap | kUsageCubeMap)) {
      return refused(log, "Invalid GPU usage flag for AHARDWAREBUFFER_FORMAT_BLOB; only AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER is allowed");
    }
    if (d.usage & kUsageVideoEncode) return refused(log, "AHARDWAREBUFFER_FORMAT_BLOB cannot be encoded as video");
  } else if (is_yuv(d.format)) {
    if (d.layers != 1) return refused(log, "Layers must be 1 for YUV formats.");
    if (d.usage & (kUsageMipmap | kUsageCubeMap)) {
      return refused(log, "Invalid usage flags specified for YUV format; mip-mapping and cube-mapping are not allowed.");
    }
  } else if (d.usage & kUsageSensorData) {
    return refused(log, "AHARDWAREBUFFER_USAGE_SENSOR_DIRECT_DATA requires AHARDWAREBUFFER_FORMAT_BLOB");
  }
  if ((d.usage & (kUsageCpuRead | kUsageCpuWrite)) && (d.usage & kUsageProtected)) {
    return refused(log, "AHARDWAREBUFFER_USAGE_PROTECTED_CONTENT requires AHARDWAREBUFFER_USAGE_CPU_READ_NEVER and "
                        "AHARDWAREBUFFER_USAGE_CPU_WRITE_NEVER");
  }
  if (d.usage & kUsageCubeMap) {
    if (d.width != d.height) return refused(log, "Cube maps must be square");
    if (d.layers % 6 != 0) return refused(log, "Cube map layers must be a multiple of 6");
  }
  return true;
}

// The formats Skia reads, for buffer_rgba and set_buffer_rgba.
SkColorType color_type(uint32_t format) {
  switch (format) {
    case kBufferRgba8888: case kBufferImplementationDefined: return kRGBA_8888_SkColorType;
    case kBufferRgbx8888: return kRGB_888x_SkColorType;
    case kBufferBgra8888: return kBGRA_8888_SkColorType;
    case kBufferRgb565: return kRGB_565_SkColorType;
    case kBufferRgbaF16: return kRGBA_F16_SkColorType;
    case kBufferRgba1010102: return kRGBA_1010102_SkColorType;
    case kBufferR8: return kR8_unorm_SkColorType;
    default: return kUnknown_SkColorType;
  }
}

SkPixmap picture(HardwareBuffer& b) {
  const BufferDescription& d = b.description;
  const SkColorType type = color_type(d.format);
  if (type == kUnknown_SkColorType || d.width > INT32_MAX || d.height > INT32_MAX) return {};
  const SkImageInfo info = SkImageInfo::Make(int(d.width), int(d.height), type,
                                             SkColorTypeIsAlwaysOpaque(type) ? kOpaque_SkAlphaType : kPremul_SkAlphaType);
  return SkPixmap(info, b.pixels(), b.layout.planes[0].row_stride);
}

// --- libnativewindow ------------------------------------------------------------------------------------

struct Rect {  // ARect
  int32_t left, top, right, bottom;
};
struct PlaneView {  // AHardwareBuffer_Plane
  void* data;
  uint32_t pixel_stride, row_stride;
};
struct PlaneViews {  // AHardwareBuffer_Planes
  uint32_t count;
  PlaneView planes[4];
};
static_assert(sizeof(PlaneViews) == 72);

void close_fence(int32_t fence) {
  // No fence here waits for the card: what it drew is in memory once the producer has flushed (egl_image.cpp).
  if (fence < 0) return;
  if (auto* close = reinterpret_cast<int(AA_SYSV*)(int)>(bionic::lookup("close"))) close(fence);
}

// What the three locks have in common; 0 when the processor may use the pixels.
int32_t lock_pixels(HardwareBuffer& b, uint64_t usage, int32_t fence, const Rect* rect, bool layered) {
  if ((usage & ~(kUsageCpuRead | kUsageCpuWrite)) != 0 || usage == 0) {
    log::error(kTag, "Invalid usage flags passed to AHardwareBuffer_lock; only AHARDWAREBUFFER_USAGE_CPU_* flags are allowed");
    return kBadValue;
  }
  const BufferDescription& d = b.description;
  if (!layered && d.layers > 1) {
    log::error(kTag, "Buffer with multiple layers passed to AHardwareBuffer_lock; only buffers with one layer are allowed");
    return kInvalidOperation;
  }
  if (rect && (rect->left < 0 || int64_t(rect->right) > int64_t(d.width) || rect->top < 0 || int64_t(rect->bottom) > int64_t(d.height))) {
    log::error("GraphicBuffer", "locking pixels outside of buffer");
    return kBadValue;
  }
  close_fence(fence);
  if (d.usage & kUsageProtected) return kBadValue;  // the mapper gives nobody protected pixels
  if (usage & kUsageCpuWrite) b.writers.fetch_add(1);
  return kOk;
}

int32_t AA_SYSV hb_allocate(const BufferDescription* d, HardwareBuffer** out) {
  if (!d || !out) return kBadValue;
  return allocate_buffer(*d, out);
}
void AA_SYSV hb_acquire(HardwareBuffer* b) {
  if (b) acquire_buffer(b);
}
void AA_SYSV hb_release(HardwareBuffer* b) {
  if (b) release_buffer(b);
}
void AA_SYSV hb_describe(const HardwareBuffer* b, BufferDescription* out) {
  if (b && out) *out = b->description;
}

int32_t AA_SYSV hb_lock(HardwareBuffer* b, uint64_t usage, int32_t fence, const Rect* rect, void** address) {
  if (!b) return kBadValue;
  const int32_t status = lock_pixels(*b, usage, fence, rect, false);
  if (status == kOk && address) *address = b->pixels();
  return status;
}

int32_t AA_SYSV hb_lock_info(HardwareBuffer* b, uint64_t usage, int32_t fence, const Rect* rect, void** address, int32_t* per_pixel,
                             int32_t* per_stride) {
  if (per_pixel) *per_pixel = -1;
  if (per_stride) *per_stride = -1;
  if (!b) return kBadValue;
  if (int32_t status = lock_pixels(*b, usage, fence, rect, false)) return status;
  if (b->layout.bytes_per_pixel == -1 || b->layout.bytes_per_stride == -1) {
    if (usage & kUsageCpuWrite) b->writers.fetch_sub(1);
    return kInvalidOperation;
  }
  if (address) *address = b->pixels();
  if (per_pixel) *per_pixel = b->layout.bytes_per_pixel;
  if (per_stride) *per_stride = b->layout.bytes_per_stride;
  return kOk;
}

int32_t AA_SYSV hb_lock_planes(HardwareBuffer* b, uint64_t usage, int32_t fence, const Rect* rect, PlaneViews* out) {
  if (!b || !out) return kBadValue;
  const bool usage_ok = (usage & ~(kUsageCpuRead | kUsageCpuWrite)) == 0 && usage != 0;
  if (usage_ok) std::fill(std::begin(out->planes), std::end(out->planes), PlaneView{});
  const int32_t status = lock_pixels(*b, usage, fence, rect, true);
  if (status != kOk) {
    if (usage_ok) out->count = b->layout.yuv ? 0 : 1;
    return status;
  }
  out->count = b->layout.yuv ? 3 : 1;
  for (uint32_t i = 0; i < out->count; ++i) {
    const BufferLayout::Plane& p = b->layout.planes[i];
    out->planes[i] = {p.row_stride ? b->pixels() + p.offset : nullptr, p.pixel_stride, p.row_stride};
  }
  return kOk;
}

int32_t AA_SYSV hb_unlock(HardwareBuffer* b, int32_t* fence) {
  if (!b) return kBadValue;
  int32_t writers = b->writers.load();
  while (writers > 0 && !b->writers.compare_exchange_weak(writers, writers - 1)) {
  }
  if (writers > 0) b->version.fetch_add(1);
  if (fence) *fence = -1;
  return kOk;
}

int32_t AA_SYSV hb_is_supported(const BufferDescription* d) {
  return d && valid(*d, false) && buffer_layout(d->format, d->width, d->height) ? 1 : 0;
}
int32_t AA_SYSV hb_id(const HardwareBuffer* b, uint64_t* id) {
  if (!b || !id) return kBadValue;
  *id = b->id;
  return kOk;
}
// -EINVAL, what sendmsg and recvmsg give for a descriptor that is no socket: no memory of another process here.
int32_t AA_SYSV hb_send(const HardwareBuffer*, int32_t) { return kBadValue; }
int32_t AA_SYSV hb_receive(int32_t, HardwareBuffer**) { return kBadValue; }

// --- libandroid (native/android/hardware_buffer_jni.cpp) ----------------------------------------------------

HandleTable<HardwareBuffer>& objects() {
  static auto* t = new HandleTable<HardwareBuffer>(0x114C);  // never destroyed
  return *t;
}

HardwareBuffer* AA_SYSV hb_from_java(JNIEnv* env, jobject object) {
  if (!env || !object) return nullptr;
  const JNINativeInterface* f = env->functions;
  jclass cls = f->FindClass(env, "android/hardware/HardwareBuffer");
  if (!cls) return f->ExceptionClear(env), nullptr;
  HardwareBuffer* b = nullptr;
  if (f->IsInstanceOf(env, object, cls)) {
    if (jfieldID id = f->GetFieldID(env, cls, "mNativeObject", "J")) b = objects().get(f->GetLongField(env, object, id)).get();
  }
  f->DeleteLocalRef(env, cls);
  return b;  // the object's reference, as on Android
}

jobject AA_SYSV hb_to_java(JNIEnv* env, HardwareBuffer* b) {
  if (!env || !b) return nullptr;
  const JNINativeInterface* f = env->functions;
  jclass cls = f->FindClass(env, "android/hardware/HardwareBuffer");
  jmethodID init = cls ? f->GetMethodID(env, cls, "<init>", "(J)V") : nullptr;
  if (!init) return nullptr;
  jvalue handle;
  handle.j = objects().add(hold_buffer(b));
  jobject object = f->NewObjectA(env, cls, init, &handle);
  if (!object) objects().remove(handle.j);
  f->DeleteLocalRef(env, cls);
  return object;
}

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

// Every buffer there is.
struct Live {
  std::mutex lock;
  std::unordered_set<const HardwareBuffer*> buffers;
};
Live& live() {
  static auto* l = new Live;  // never destroyed
  return *l;
}

// The picture of a YUV buffer as I420, rows packed: 8 bits of each sample.
std::vector<uint8_t> packed_yuv(HardwareBuffer& b) {
  const uint32_t w = b.description.width, h = b.description.height, half = (w + 1) / 2, half_rows = (h + 1) / 2;
  const uint32_t format = b.description.format;
  const bool wide = format == kBufferP010 || format == kBufferP210 || format == kBufferY16;  // little-endian, the high bits used
  std::vector<uint8_t> out(size_t(w) * h + size_t(half) * half_rows * 2, 0x80);  // no colour: grey
  uint8_t* to = out.data();
  for (int plane = 0; plane < 3; ++plane) {
    const BufferLayout::Plane& p = b.layout.planes[plane];
    const uint32_t columns = plane ? half : w, rows = plane ? half_rows : h, step = plane && format == kBufferP210 ? 2 : 1;
    if (p.row_stride == 0) break;
    const uint32_t pixel = format == kBufferY16 ? 2 : p.pixel_stride;
    for (uint32_t y = 0; y < rows; ++y) {
      const uint8_t* from = b.pixels() + p.offset + size_t(p.row_stride) * y * step + (wide ? 1 : 0);
      for (uint32_t x = 0; x < columns; ++x) *to++ = from[size_t(pixel) * x];
    }
  }
  return out;
}

// BT.601, of the video range (16 to 235, 16 to 240) or the whole one, as JFIF has it.
bool set_yuv(HardwareBuffer& b, const uint32_t* rgba, bool full_range) {
  const uint32_t w = b.description.width, h = b.description.height, format = b.description.format;
  if (format != kBufferYuv420 && format != kBufferYv12 && format != kBufferNv21 && format != kBufferY8) return false;
  const float luma = full_range ? 1.0f : 219.0f / 255, chroma = full_range ? 1.0f : 224.0f / 255, base = full_range ? 0.0f : 16.0f;
  auto sample = [&](int plane, uint32_t x, uint32_t y) -> uint8_t& {
    const BufferLayout::Plane& p = b.layout.planes[plane];
    return b.pixels()[p.offset + size_t(p.row_stride) * y + size_t(p.pixel_stride) * x];
  };
  auto byte = [](float v) { return uint8_t(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      const uint32_t p = rgba[size_t(w) * y + x];
      sample(0, x, y) = byte(base + luma * (0.299f * float(p & 0xFF) + 0.587f * float(p >> 8 & 0xFF) + 0.114f * float(p >> 16 & 0xFF)));
    }
  }
  if (b.layout.planes[1].row_stride == 0) return true;
  for (uint32_t y = 0; y < h; y += 2) {
    for (uint32_t x = 0; x < w; x += 2) {
      // The mean of the four pixels that share a sample.
      float red = 0, green = 0, blue = 0;
      for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t p = rgba[size_t(w) * std::min(y + i / 2, h - 1) + std::min(x + i % 2, w - 1)];
        red += float(p & 0xFF) / 4, green += float(p >> 8 & 0xFF) / 4, blue += float(p >> 16 & 0xFF) / 4;
      }
      sample(1, x / 2, y / 2) = byte(128 + chroma * (-0.168736f * red - 0.331264f * green + 0.5f * blue));
      sample(2, x / 2, y / 2) = byte(128 + chroma * (0.5f * red - 0.418688f * green - 0.081312f * blue));
    }
  }
  return true;
}

HardwareBuffer& required(int64_t handle, std::shared_ptr<HardwareBuffer>& keep, Runtime& rt) {
  keep = objects().get(handle);  // Android reads freed memory without it; an exception here
  if (!keep) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] HardwareBuffer sans objet natif");
  return *keep;
}

}  // namespace

std::optional<BufferLayout> buffer_layout(uint32_t format, uint32_t width, uint32_t height) {
  constexpr uint64_t kLargest = std::numeric_limits<int32_t>::max();
  BufferLayout l;
  l.stride = width;
  const uint64_t w = width, h = height;
  uint64_t size = 0;
  if (const uint64_t bytes = pixel_bytes(format)) {
    if (w > kLargest / 16) return std::nullopt;
    if (format == kBufferRaw16) l.stride = (width + 15) & ~15u;  // ImageFormat.RAW_SENSOR
    const uint64_t row = l.stride * bytes;
    l.planes[0] = {0, uint32_t(bytes), uint32_t(row)};
    l.bytes_per_pixel = int32_t(bytes), l.bytes_per_stride = int32_t(row);
    size = row * h;
  } else {
    if (w > kLargest / 4) return std::nullopt;
    l.yuv = true;
    const uint32_t half = uint32_t((w + 1) / 2);
    const uint64_t half_rows = (h + 1) / 2;
    switch (format) {
      case kBufferYuv420: {  // I420
        const uint64_t luma = w * h, chroma = half * half_rows;
        l.planes[0] = {0, 1, width};
        l.planes[1] = {size_t(luma), 1, half};
        l.planes[2] = {size_t(luma + chroma), 1, half};
        size = luma + 2 * chroma;
        break;
      }
      case kBufferYv12: {  // ImageFormat.YV12: strides of 16, Cr first
        l.stride = (width + 15) & ~15u;
        const uint32_t row = (l.stride / 2 + 15) & ~15u;
        const uint64_t luma = uint64_t(l.stride) * h, chroma = row * half_rows;
        l.planes[0] = {0, 1, l.stride};
        l.planes[1] = {size_t(luma + chroma), 1, row};
        l.planes[2] = {size_t(luma), 1, row};
        size = luma + 2 * chroma;
        break;
      }
      case kBufferNv21: {  // YCrCb_420_SP
        const uint64_t luma = w * h;
        l.planes[0] = {0, 1, width};
        l.planes[1] = {size_t(luma + 1), 2, half * 2};
        l.planes[2] = {size_t(luma), 2, half * 2};
        size = luma + half * uint64_t(2) * half_rows;
        break;
      }
      case kBufferP010: case kBufferP210: {
        const uint64_t luma = w * 2 * h, rows = format == kBufferP010 ? half_rows : h;
        l.planes[0] = {0, 2, width * 2};
        l.planes[1] = {size_t(luma), 4, half * 4};
        l.planes[2] = {size_t(luma + 2), 4, half * 4};
        size = luma + half * uint64_t(4) * rows;
        break;
      }
      case kBufferY8: case kBufferY16: {
        const uint32_t sample = format == kBufferY8 ? 1 : 2;
        l.stride = (width + 15) & ~15u;  // ImageFormat.Y8, DEPTH16
        // lockPlanes gives the luma a pixel stride of 1, Y16 included.
        l.planes[0] = {0, 1, l.stride * sample};
        l.bytes_per_pixel = int32_t(sample), l.bytes_per_stride = int32_t(l.stride * sample);
        size = uint64_t(l.stride) * sample * h;
        break;
      }
      default: return std::nullopt;
    }
  }
  if (size > uint64_t(std::numeric_limits<ptrdiff_t>::max()) / 4096) return std::nullopt;
  l.size = size_t(size);
  return l;
}

HardwareBuffer::~HardwareBuffer() { std::free(memory_); }

bool HardwareBuffer::allocate(size_t bytes) {
  constexpr size_t kAlignment = 64;
  memory_ = std::calloc(1, bytes + 2 * kAlignment);  // room after it too: readers of whole vectors
  if (!memory_) return false;
  pixels_ = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(memory_) + kAlignment - 1) & ~uintptr_t(kAlignment - 1));
  return true;
}

int32_t allocate_buffer(const BufferDescription& d, HardwareBuffer** out) {
  if (!out || !valid(d, true)) return kBadValue;
  const auto layout = buffer_layout(d.format, d.width, d.height);
  if (!layout) {
    log::error(kTag, "GraphicBuffer(w=" + std::to_string(d.width) + ", h=" + std::to_string(d.height) + ", lc=" +
                         std::to_string(d.layers) + ") failed: format " + std::to_string(d.format));
    return kUnsupportedFormat;
  }
  static std::atomic<uint64_t> next{1};
  auto b = std::unique_ptr<HardwareBuffer>(new (std::nothrow) HardwareBuffer);
  if (!b) return kNoMemory;
  if (d.layers > 4096 || !b->allocate(layout->size * d.layers)) return kNoResources;
  b->description = d;
  b->description.stride = layout->stride;
  b->layout = *layout;
  // GraphicBuffer::getUniqueId: the process, then a count.
  static auto* pid = reinterpret_cast<int(AA_SYSV*)()>(bionic::lookup("getpid"));
  b->id = uint64_t(pid ? uint32_t(pid()) : 0) << 32 | next.fetch_add(1);
  *out = b.release();
  std::lock_guard<std::mutex> guard(live().lock);
  live().buffers.insert(*out);
  return kOk;
}

void acquire_buffer(HardwareBuffer* b) { b->references.fetch_add(1); }
void release_buffer(HardwareBuffer* b) {
  {
    std::lock_guard<std::mutex> guard(live().lock);  // known_buffer takes no reference of a buffer that ends
    if (b->references.fetch_sub(1) != 1) return;
    live().buffers.erase(b);
  }
  delete b;
}
std::shared_ptr<HardwareBuffer> hold_buffer(HardwareBuffer* b) {
  acquire_buffer(b);
  return {b, &release_buffer};
}
std::shared_ptr<HardwareBuffer> known_buffer(const void* b) {
  std::lock_guard<std::mutex> guard(live().lock);
  auto it = live().buffers.find(static_cast<const HardwareBuffer*>(b));
  return it == live().buffers.end() ? nullptr : hold_buffer(const_cast<HardwareBuffer*>(*it));
}

std::shared_ptr<HardwareBuffer> buffer_of(Runtime& rt, Handle object) {
  rt::Object* o = object == kNull ? nullptr : rt.object(object);
  rt::Field* f = o ? find_field(o->klass, "mNativeObject", "J") : nullptr;
  if (!f || f->is_static() || o->klass->descriptor != kClass) return nullptr;
  return objects().get(int64_t(uint64_t(o->fields.at(f->slot)) | uint64_t(o->fields.at(f->slot + 1)) << 32));
}

Handle hardware_buffer_object(Runtime& rt, HardwareBuffer* b) {
  const int64_t handle = objects().add(hold_buffer(b));
  return construct(rt, kClass, "(J)V", {uint32_t(uint64_t(handle)), uint32_t(uint64_t(handle) >> 32)});
}

bool buffer_rgba(HardwareBuffer& b, uint32_t* out) {
  const BufferDescription& d = b.description;
  if (b.layout.yuv && d.width <= INT32_MAX && d.height <= INT32_MAX) {
    // android_dataspace: its standard, transfer and range, as the constants of MediaFormat for the values it can have.
    const int32_t space = b.data_space.load();
    const int32_t standard = space >> 16 & 0x3F, transfer = space >> 22 & 0x1F, range = space >> 27 & 0x7;
    yuv_to_rgba(packed_yuv(b).data(), int32_t(d.width), int32_t(d.height), false, VideoColors{standard, range, transfer}, out);
    return true;
  }
  const SkPixmap from = picture(b);
  return from.addr() && from.readPixels(SkPixmap(from.info().makeColorType(kRGBA_8888_SkColorType), out, size_t(d.width) * 4));
}

std::optional<std::vector<uint32_t>> buffer_rgba(HardwareBuffer& b) {
  std::vector<uint32_t> out(size_t(b.description.width) * b.description.height);
  if (!buffer_rgba(b, out.data())) return std::nullopt;
  return out;
}

bool set_buffer_rgba(HardwareBuffer& b, const uint32_t* rgba, bool full_range) {
  if (b.layout.yuv) {
    if (!set_yuv(b, rgba, full_range)) return false;
    b.version.fetch_add(1);
    return true;
  }
  const SkPixmap to = picture(b);
  if (!to.addr()) return false;
  const SkImageInfo info = to.info().makeColorType(kRGBA_8888_SkColorType).makeAlphaType(kPremul_SkAlphaType);
  if (!SkPixmap(info, rgba, size_t(b.description.width) * 4).readPixels(to)) return false;
  b.version.fetch_add(1);
  return true;
}

void register_framework_hardware_buffer(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  auto describe = [](NativeArgs& a) {
    return BufferDescription{uint32_t(a.i32(0)), uint32_t(a.i32(1)), uint32_t(a.i32(3)), uint32_t(a.i32(2)), uint64_t(a.i64(4)), 0, 0, 0};
  };
  static const int64_t free_function = register_free_function([](int64_t h) { objects().remove(h); });
  r.bind(kClass, "nCreateHardwareBuffer", "(IIIIJ)J", [describe](Runtime&, NativeArgs& a) -> uint64_t {
    HardwareBuffer* b = nullptr;
    if (allocate_buffer(describe(a), &b) != kOk) return rt::ret_long(0);  // HardwareBuffer.create throws
    const int64_t handle = objects().add(hold_buffer(b));
    release_buffer(b);
    return rt::ret_long(handle);
  });
  r.bind(kClass, "nIsSupported", "(IIIIJ)Z", [describe](Runtime&, NativeArgs& a) -> uint64_t {
    const BufferDescription d = describe(a);
    return rt::ret_bool(hb_is_supported(&d) != 0);
  });
  r.bind(kClass, "nGetNativeFinalizer", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(free_function); });
  static constexpr auto field = [](auto get) {
    return [get](Runtime& rt, NativeArgs& a) -> uint64_t {
      std::shared_ptr<HardwareBuffer> keep;
      return get(required(a.i64(0), keep, rt));
    };
  };
  r.bind(kClass, "nGetWidth", "(J)I", field([](HardwareBuffer& b) { return rt::ret_int(int32_t(b.description.width)); }));
  r.bind(kClass, "nGetHeight", "(J)I", field([](HardwareBuffer& b) { return rt::ret_int(int32_t(b.description.height)); }));
  r.bind(kClass, "nGetFormat", "(J)I", field([](HardwareBuffer& b) { return rt::ret_int(int32_t(b.description.format)); }));
  r.bind(kClass, "nGetLayers", "(J)I", field([](HardwareBuffer& b) { return rt::ret_int(int32_t(b.description.layers)); }));
  r.bind(kClass, "nGetUsage", "(J)J", field([](HardwareBuffer& b) { return rt::ret_long(int64_t(b.description.usage)); }));
  r.bind(kClass, "nGetId", "(J)J", field([](HardwareBuffer& b) { return rt::ret_long(int64_t(b.id)); }));
  r.bind(kClass, "nEstimateSize", "(J)J", field([](HardwareBuffer& b) {
    // PixelFormat.cpp's bytesPerPixel: 1 for what it does not know, planes included.
    const BufferDescription& d = b.description;
    const bool known = d.format <= kBufferBgra8888 || d.format == kBufferRgbaF16 || d.format == kBufferRgba1010102 || d.format == kBufferR8;
    return rt::ret_long(int64_t(uint32_t(d.height * d.stride * (known ? pixel_bytes(d.format) : 1))));
  }));
  r.bind(kClass, "nSetSmpte2094_50", "(J[BII)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; }, S::kStub,
         "métadonnées HDR ignorées");
}

void* hardware_buffer_symbol(std::string_view name) {
  static const auto* all = new std::unordered_map<std::string_view, void*>{
      {"AHardwareBuffer_allocate", addr(&hb_allocate)},
      {"AHardwareBuffer_acquire", addr(&hb_acquire)},
      {"AHardwareBuffer_release", addr(&hb_release)},
      {"AHardwareBuffer_describe", addr(&hb_describe)},
      {"AHardwareBuffer_lock", addr(&hb_lock)},
      {"AHardwareBuffer_lockAndGetInfo", addr(&hb_lock_info)},
      {"AHardwareBuffer_lockPlanes", addr(&hb_lock_planes)},
      {"AHardwareBuffer_unlock", addr(&hb_unlock)},
      {"AHardwareBuffer_isSupported", addr(&hb_is_supported)},
      {"AHardwareBuffer_getId", addr(&hb_id)},
      {"AHardwareBuffer_sendHandleToUnixSocket", addr(&hb_send)},
      {"AHardwareBuffer_recvHandleFromUnixSocket", addr(&hb_receive)},
      {"AHardwareBuffer_fromHardwareBuffer", addr(&hb_from_java)},
      {"AHardwareBuffer_toHardwareBuffer", addr(&hb_to_java)},
  };
  auto it = all->find(name);
  return it == all->end() ? nullptr : it->second;
}

}  // namespace aa::bridge
