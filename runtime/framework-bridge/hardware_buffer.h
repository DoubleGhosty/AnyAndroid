#pragma once
// AHardwareBuffer and android.hardware.HardwareBuffer (hardware_buffer.cpp): an image that native code, Java and OpenGL ES
// share. Its pixels are ordinary memory, which an EGLImage of it copies to and from the graphics card (egl_image.h):
// Windows has no memory that a processor and any OpenGL driver both map.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

#include "dex-engine/runtime.h"

namespace aa::bridge {

// AHARDWAREBUFFER_FORMAT_* (android/hardware_buffer.h, and vndk/hardware_buffer.h for those of cameras and decoders).
enum BufferFormat : uint32_t {
  kBufferRgba8888 = 1, kBufferRgbx8888 = 2, kBufferRgb888 = 3, kBufferRgb565 = 4, kBufferBgra8888 = 5, kBufferNv21 = 0x11,
  kBufferRgbaF16 = 0x16, kBufferRaw16 = 0x20, kBufferBlob = 0x21, kBufferImplementationDefined = 0x22, kBufferYuv420 = 0x23,
  kBufferRgba1010102 = 0x2B, kBufferD16 = 0x30, kBufferD24 = 0x31, kBufferD24S8 = 0x32, kBufferD32F = 0x33, kBufferD32FS8 = 0x34,
  kBufferS8 = 0x35, kBufferP010 = 0x36, kBufferR8 = 0x38, kBufferR16 = 0x39, kBufferRg16 = 0x3A, kBufferRgba10101010 = 0x3B,
  kBufferP210 = 0x3C, kBufferY8 = 0x20203859, kBufferY16 = 0x20363159, kBufferYv12 = 0x32315659,
};

// AHARDWAREBUFFER_USAGE_*.
constexpr uint64_t kUsageCpuRead = 0xF, kUsageCpuWrite = 0xF0, kUsageSampled = 1 << 8, kUsageFramebuffer = 1 << 9,
                   kUsageProtected = 1 << 14, kUsageVideoEncode = 1 << 16, kUsageSensorData = 1 << 23, kUsageDataBuffer = 1 << 24,
                   kUsageCubeMap = 1 << 25, kUsageMipmap = 1 << 26;

struct BufferDescription {  // AHardwareBuffer_Desc
  uint32_t width, height, layers, format;
  uint64_t usage;
  uint32_t stride;  // of a row, in pixels
  uint32_t reserved0;
  uint64_t reserved1;
};
static_assert(sizeof(BufferDescription) == 40);

// Where the samples of a buffer lie: one plane, or Y, Cb and Cr.
struct BufferLayout {
  struct Plane {
    size_t offset = 0;
    uint32_t pixel_stride = 0, row_stride = 0;  // bytes; 0: no such plane (the chroma of Y8)
  };
  bool yuv = false;
  uint32_t stride = 0;  // pixels
  size_t size = 0;      // of one layer
  // lockAndGetInfo's, -1 where the planes differ.
  int32_t bytes_per_pixel = -1, bytes_per_stride = -1;
  Plane planes[3];
};
// Nothing for a format no buffer has here, or a size beyond the address space.
std::optional<BufferLayout> buffer_layout(uint32_t format, uint32_t width, uint32_t height);

// AHardwareBuffer*: opaque to native code, which holds references of it.
struct HardwareBuffer {
  BufferDescription description{};
  BufferLayout layout;
  uint64_t id = 0;
  std::atomic<int32_t> references{1};
  std::atomic<int32_t> data_space{0};

  uint8_t* pixels() { return pixels_; }
  // Counts what changed the pixels, for the textures that copied them.
  std::atomic<uint64_t> version{1};
  std::atomic<int32_t> writers{0};  // locks for writing not yet given back
  std::mutex copying;               // held while the pixels go to a texture or come back from one

  HardwareBuffer() = default;
  HardwareBuffer(const HardwareBuffer&) = delete;
  HardwareBuffer& operator=(const HardwareBuffer&) = delete;
  ~HardwareBuffer();
  bool allocate(size_t bytes);  // zeroed

 private:
  void* memory_ = nullptr;
  uint8_t* pixels_ = nullptr;
};

// AHardwareBuffer_allocate: 0 and one reference in `out`, or a status_t.
int32_t allocate_buffer(const BufferDescription& d, HardwareBuffer** out);
void acquire_buffer(HardwareBuffer* b);
void release_buffer(HardwareBuffer* b);
std::shared_ptr<HardwareBuffer> hold_buffer(HardwareBuffer* b);  // one more reference, as long as the pointer lives
// The same for a pointer that may be no buffer, or one released since: null then.
std::shared_ptr<HardwareBuffer> known_buffer(const void* b);

// The buffer of a HardwareBuffer object, null for a closed one or another object; a new HardwareBuffer object of a buffer.
std::shared_ptr<HardwareBuffer> buffer_of(rt::Runtime& rt, rt::Handle hardware_buffer);
rt::Handle hardware_buffer_object(rt::Runtime& rt, HardwareBuffer* b);

// The pixels of its first layer as RGBA bytes, rows without padding; nothing for a format that is not a picture.
std::optional<std::vector<uint32_t>> buffer_rgba(HardwareBuffer& b);
bool buffer_rgba(HardwareBuffer& b, uint32_t* out);  // into `out`, which has room for them
// The reverse, for the producers of RGBA images. To YUV as BT.601 video, or full range for `full_range`.
bool set_buffer_rgba(HardwareBuffer& b, const uint32_t* rgba, bool full_range = false);

void register_framework_hardware_buffer(rt::NativeRegistry& r);
// The AHardwareBuffer_* functions of libnativewindow and libandroid, by name; null for any other.
void* hardware_buffer_symbol(std::string_view name);

}  // namespace aa::bridge
