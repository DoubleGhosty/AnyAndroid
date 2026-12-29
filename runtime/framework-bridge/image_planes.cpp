// See image_planes.h.
#include "framework-bridge/image_planes.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

#include "common/log.h"
#include "framework-bridge/native_memory.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::Runtime;

// A field of `o`, or NoSuchFieldError.
uint32_t& slot_of(Runtime& rt, rt::Object& o, const char* name, const char* type) {
  rt::Field* f = find_field(o.klass, name, type);
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return o.fields.at(f->slot);
}
struct Plane {
  size_t offset, size;
  uint32_t pixel_stride, row_stride;
};

// getLockedImageInfo, for the formats a buffer has here; nothing where it answers BAD_VALUE.
std::optional<Plane> plane_of(const HardwareBuffer& b, int32_t index, uint32_t container) {
  const uint32_t w = b.description.width, h = b.description.height;
  const BufferLayout::Plane& p = b.layout.planes[index];
  const auto whole = [&] { return Plane{p.offset, size_t(p.row_stride) * h, p.pixel_stride, p.row_stride}; };
  switch (container) {
    case kBufferYuv420: case kBufferNv21: case kBufferYv12: case kBufferP010:
      if ((container != kBufferP010 && w % 2 != 0) || h % 2 != 0) {
        log::write_standard(2, "E/ImageReader_JNI: YUV: width and height (" + std::to_string(w) + "x" + std::to_string(h) + ") should be a multiple of 2\n");
        return std::nullopt;
      }
      if (container == kBufferYv12) return Plane{p.offset, size_t(p.row_stride) * (index == 0 ? h : h / 2), 1, p.row_stride};
      if (container == kBufferP010) {
        return Plane{p.offset, index == 0 ? size_t(p.row_stride) * (h - 1) + size_t(w) * 2
                                          : size_t(p.row_stride) * (h / 2 - 1) + size_t(p.pixel_stride) * (w / 2),
                     p.pixel_stride, p.row_stride};
      }
      // Only up to the last sample.
      return Plane{p.offset, index == 0 ? size_t(p.row_stride) * (h - 1) + w
                                        : size_t(p.row_stride) * (h / 2 - 1) + size_t(p.pixel_stride) * (w / 2 - 1) + 1,
                   p.pixel_stride, p.row_stride};
    case kBufferY8: case kBufferY16: case kBufferRaw16: case kBufferRgba8888: case kBufferRgbx8888: case kBufferRgba1010102:
    case kBufferRgb565: case kBufferRgb888: return index == 0 ? std::optional(whole()) : std::nullopt;
    // A JPEG: its bytes, one buffer long.
    case kBufferBlob: return index == 0 && h == 1 ? std::optional(Plane{p.offset, w, 0, 0}) : std::nullopt;
    default: return std::nullopt;
  }
}

// JNI's NewDirectByteBuffer, over the pixels of a buffer it keeps.
Handle byte_buffer(Runtime& rt, const std::shared_ptr<HardwareBuffer>& b, const Plane& plane) {
  const int64_t address = native_wrap_mapped(rt, b->pixels() + plane.offset, plane.size, true, b);
  Handle buffer = kNull;
  try {
    buffer = construct(rt, "Ljava/nio/DirectByteBuffer;", "(JI)V",
                       {uint32_t(uint64_t(address)), uint32_t(uint64_t(address) >> 32), uint32_t(plane.size)});
  } catch (const rt::JavaThrow&) {
    native_tie_external(rt, address, kNull);  // released at once
    throw;
  }
  native_tie_external(rt, address, buffer);
  return buffer;
}

}  // namespace

int64_t image_long(Runtime& rt, Handle object, const char* name) {
  const uint32_t* v = &slot_of(rt, rt.nonnull(object, "image"), name, "J");
  return int64_t(uint64_t(v[0]) | uint64_t(v[1]) << 32);
}
void set_image_long(Runtime& rt, Handle object, const char* name, int64_t value) {
  uint32_t* v = &slot_of(rt, rt.nonnull(object, "image"), name, "J");
  v[0] = uint32_t(uint64_t(value)), v[1] = uint32_t(uint64_t(value) >> 32);
}
void set_image_int(Runtime& rt, Handle object, const char* name, int32_t value) {
  slot_of(rt, rt.nonnull(object, "image"), name, "I") = uint32_t(value);
}

void set_image_object(Runtime& rt, Handle object, const char* name, const char* type, Handle value) {
  std::memcpy(&slot_of(rt, rt.nonnull(object, "image"), name, type), &value, sizeof value);
}

void image_error(Runtime& rt, const char* cls, const char* format, uint32_t value) {
  char text[120];
  std::snprintf(text, sizeof text, format, value);
  rt.throw_new(cls, text);
}

void ImageLock::lock(HardwareBuffer& b, bool for_writing) {
  if (locked) return;
  locked = true, written = for_writing;
  if (written) b.writers.fetch_add(1);
}

void ImageLock::unlock(HardwareBuffer& b) {
  if (written) {
    b.writers.fetch_sub(1);
    b.version.fetch_add(1);
  }
  locked = written = false;
}

Handle create_image_planes(Runtime& rt, Handle image, const char* image_class, int32_t count, uint32_t format,
                           const std::shared_ptr<HardwareBuffer>& b, ImageLock& lock, bool for_writing) {
  const std::string image_type(image_class), plane = image_type.substr(0, image_type.size() - 1) + "$SurfacePlane;";
  if (format == kBufferImplementationDefined && count > 0) {
    rt.throw_new("Ljava/lang/IllegalArgumentException;",
                 "Format 0x22 is opaque, thus not writable, the number of planes (" + std::to_string(count) + ") must be 0");
  }
  const Handle planes = rt.new_array("[" + plane, format == kBufferImplementationDefined ? 0 : count);
  if (format == kBufferImplementationDefined) return planes;
  rt::GlobalRef keep(rt, planes);
  if (!b) rt.throw_new("Ljava/lang/IllegalStateException;", "Image is not initialized");
  if (b->description.usage & kUsageProtected) {
    image_error(rt, "Ljava/lang/RuntimeException;", "lock buffer failed for format 0x%x", b->description.format);
  }
  lock.lock(*b, for_writing);
  for (int32_t i = 0; i < count; ++i) {
    const auto at = i < 3 ? plane_of(*b, i, format) : std::nullopt;
    if (!at) {
      lock.unlock(*b);
      image_error(rt, "Ljava/lang/UnsupportedOperationException;", "Pixel format: 0x%x is unsupported", b->description.format);
    }
    const Handle bytes = byte_buffer(rt, b, *at);
    rt::GlobalRef keep_bytes(rt, bytes);
    const Handle object = construct(rt, plane.c_str(), "(" + image_type + "IILjava/nio/ByteBuffer;)V",
                                    {image, at->row_stride, at->pixel_stride, bytes});
    std::memcpy(&rt.array(planes, "SurfacePlane[]").data[size_t(i) * 4], &object, 4);
  }
  return planes;
}

}  // namespace aa::bridge
