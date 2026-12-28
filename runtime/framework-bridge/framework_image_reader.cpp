// android.media.ImageReader natives, and PublicFormatUtils (android_media_ImageReader.cpp, android_media_Utils.cpp and
// android_media_PublicFormatUtils.cpp of android-17.0.0_r1) over the queue of image_queue.h.
//
// - The Surface of the reader takes the images of a Canvas, OpenGL ES or a decoder; postEventFromNative tells of each.
// - An image taken is a HardwareBuffer of the reader's format; its planes are direct ByteBuffers over it, which keep it
//   alive: on Android, reading one after Image.close() may end the process.
// - An image detached (for an ImageWriter) counts among the reader's until it is closed, as its BufferItem does.
//
// Not done: what only a camera or an encoder gives (JPEG, HEIC, RAW, depth: the producers here give RGBA images), crops,
// fences (images are finished when they are queued: -1), createImagePlanes of a GraphicBuffer.
//
// Handle tables: 0x1150 (one entry per reader, in ImageReader.mNativeContext), 0x1151 (one per image taken, in
// ImageReader.SurfaceImage.mNativeBuffer).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "common/log.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/image_queue.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/native_memory.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kReader = "Landroid/media/ImageReader;";
constexpr const char* kImage = "Landroid/media/ImageReader$SurfaceImage;";
constexpr const char* kPlane = "Landroid/media/ImageReader$SurfaceImage$SurfacePlane;";
constexpr const char* kIllegalState = "Ljava/lang/IllegalStateException;";
constexpr const char* kRuntimeException = "Ljava/lang/RuntimeException;";
constexpr int32_t kAcquired = 0, kNoBuffers = 1, kMaxImages = 2;  // ImageReader.ACQUIRE_*

void log_line(const char* level, const std::string& line) {
  aa::log::write_standard(2, std::string(level) + "/ImageReader_JNI: " + line + "\n");
}

// JNIImageReaderContext.
struct Reader final : ImageQueue, std::enable_shared_from_this<Reader> {
  using ImageQueue::ImageQueue;

  std::function<void(Runtime&)> available() override {
    return [self = shared_from_this()](Runtime& rt) {
      const std::shared_ptr<rt::GlobalRef> weak = self->java;
      if (weak) rt.call_static(kReader, "postEventFromNative", "(Ljava/lang/Object;)V", {weak->get()});
    };
  }

  // With the runtime's lock:
  std::shared_ptr<rt::GlobalRef> java;  // the WeakReference of the reader, null once closed
  int64_t surface = 0;                  // one reference of the producers' Surface
  int32_t items = 0;                    // images not closed yet, detached ones too
};

struct Item {
  std::shared_ptr<Reader> reader;
  TakenImage image;                        // its buffer goes back to the reader
  std::shared_ptr<HardwareBuffer> buffer;  // the same, still there once detached
  bool locked = false, written = false;    // for the processor
};

HandleTable<Reader>& readers() {
  static auto* t = new HandleTable<Reader>(0x1150);  // never destroyed
  return *t;
}
HandleTable<Item>& items() {
  static auto* t = new HandleTable<Item>(0x1151);
  return *t;
}

// A field of `o`, or NoSuchFieldError.
uint32_t& slot_of(Runtime& rt, rt::Object& o, const char* name, const char* type) {
  rt::Field* f = find_field(o.klass, name, type);
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return o.fields.at(f->slot);
}
int64_t get_long(Runtime& rt, Handle object, const char* name) {
  const uint32_t* v = &slot_of(rt, rt.nonnull(object, "ImageReader"), name, "J");
  return int64_t(uint64_t(v[0]) | uint64_t(v[1]) << 32);
}
void set_long(Runtime& rt, Handle object, const char* name, int64_t value) {
  uint32_t* v = &slot_of(rt, rt.nonnull(object, "ImageReader"), name, "J");
  v[0] = uint32_t(uint64_t(value)), v[1] = uint32_t(uint64_t(value) >> 32);
}
void set_int(Runtime& rt, Handle object, const char* name, int32_t value) {
  slot_of(rt, rt.nonnull(object, "ImageReader"), name, "I") = uint32_t(value);
}

std::shared_ptr<Reader> reader_of(Runtime& rt, Handle thiz) { return readers().get(get_long(rt, thiz, "mNativeContext")); }
std::shared_ptr<Item> item_of(Runtime& rt, Handle image) { return items().get(get_long(rt, image, "mNativeBuffer")); }
std::shared_ptr<Item> initialized(Runtime& rt, Handle image) {
  auto item = item_of(rt, image);
  if (!item) rt.throw_new(kIllegalState, "Image is not initialized");
  return item;
}

// Image_unlockIfLocked.
void unlock(Item& item) {
  if (item.written) {
    item.buffer->writers.fetch_sub(1);
    item.buffer->version.fetch_add(1);
  }
  item.locked = item.written = false;
}

[[noreturn]] void failed(Runtime& rt, const char* cls, const char* format, uint32_t value) {
  char text[120];
  std::snprintf(text, sizeof text, format, value);
  rt.throw_new(cls, text);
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
        log_line("E", "YUV: width and height (" + std::to_string(w) + "x" + std::to_string(h) + ") should be a multiple of 2");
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

// Image_createSurfacePlanes.
Handle create_planes(Runtime& rt, Handle thiz, int32_t count, uint32_t format, uint64_t usage) {
  if (format == kBufferImplementationDefined) {
    if (count > 0) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;",
                   "Format 0x22 is opaque, thus not writable, the number of planes (" + std::to_string(count) + ") must be 0");
    }
    return rt.new_array("[" + std::string(kPlane), 0);
  }
  const Handle planes = rt.new_array("[" + std::string(kPlane), count);
  rt::GlobalRef keep(rt, planes);
  auto item = initialized(rt, thiz);
  if (item->buffer->description.usage & kUsageProtected) {
    failed(rt, kRuntimeException, "lock buffer failed for format 0x%x", item->buffer->description.format);
  }
  if (!item->locked) {
    item->locked = true;
    item->written = (usage & kUsageCpuWrite) != 0;
    if (item->written) item->buffer->writers.fetch_add(1);
  }
  for (int32_t i = 0; i < count; ++i) {
    const auto plane = i < 3 ? plane_of(*item->buffer, i, format) : std::nullopt;
    if (!plane) {
      unlock(*item);
      failed(rt, "Ljava/lang/UnsupportedOperationException;", "Pixel format: 0x%x is unsupported", item->buffer->description.format);
    }
    const Handle bytes = byte_buffer(rt, item->buffer, *plane);
    rt::GlobalRef keep_bytes(rt, bytes);
    const Handle object = construct(rt, kPlane, "(Landroid/media/ImageReader$SurfaceImage;IILjava/nio/ByteBuffer;)V",
                                    {thiz, plane->row_stride, plane->pixel_stride, bytes});
    std::memcpy(&rt.array(planes, "SurfacePlane[]").data[size_t(i) * 4], &object, 4);
  }
  return planes;
}

// ImageReader_imageSetup.
int32_t set_up(Runtime& rt, Handle thiz, Handle image) {
  auto reader = reader_of(rt, thiz);
  if (!reader) rt.throw_new(kIllegalState, "ImageReader is not initialized or was already closed");
  if (reader->items >= reader->max_images) {
    log_line("W", "Unable to acquire a buffer item, very likely client tried to acquire more than maxImages buffers");
    return kMaxImages;
  }
  auto item = std::make_shared<Item>();
  Taken result = Taken::kNothing;
  rt.run_blocking([&] {  // the pixels are converted here
    std::lock_guard<std::mutex> guard(reader->lock);
    result = reader->take(item->image);
  });
  switch (result) {
    case Taken::kNothing: return kNoBuffers;
    case Taken::kTooMany: return kMaxImages;
    case Taken::kFailed: rt.throw_new(kIllegalState, "Unknown error (-22) when we tried to acquire an image.");
    case Taken::kImage: break;
  }
  item->reader = reader;
  item->buffer = item->image.buffer;
  ++reader->items;
  set_long(rt, image, "mTimestamp", item->image.timestamp);
  set_int(rt, image, "mDataSpace", item->image.data_space);
  set_int(rt, image, "mTransform", item->image.transform);
  set_int(rt, image, "mScalingMode", 0);  // NATIVE_WINDOW_SCALING_MODE_FREEZE
  set_long(rt, image, "mNativeBuffer", items().add(std::move(item)));
  return kAcquired;
}

// ImageReader_imageRelease.
void release_image(Runtime& rt, Handle image) {
  const int64_t handle = get_long(rt, image, "mNativeBuffer");
  auto item = items().get(handle);
  if (!item) return;  // releasing a closed image is harmless
  unlock(*item);
  items().remove(handle);
  set_long(rt, image, "mNativeBuffer", 0);
  --item->reader->items;
  std::lock_guard<std::mutex> guard(item->reader->lock);
  item->reader->release(item->image);
}

int32_t detach_image(Runtime& rt, Handle thiz, Handle image, bool illegal_state) {
  auto reader = reader_of(rt, thiz);
  if (!reader) rt.throw_new(kIllegalState, "ImageReader was already closed");
  auto item = item_of(rt, image);
  if (!item) rt.throw_new(kIllegalState, "Image detach from ImageReader failed: buffer was already released");
  unlock(*item);
  if (!item->image.buffer || item->reader != reader) {
    rt.throw_new(illegal_state ? kIllegalState : kRuntimeException, "nativeDetachImage failed for image!!!");
  }
  std::lock_guard<std::mutex> guard(reader->lock);
  reader->detach(item->image);
  return 0;
}

void close_reader(Runtime& rt, Handle thiz) {
  const int64_t handle = get_long(rt, thiz, "mNativeContext");
  auto reader = readers().get(handle);
  if (!reader) return;
  set_long(rt, thiz, "mNativeContext", 0);
  readers().remove(handle);
  reader->java = nullptr;
  reader->abandon();
  release_native_surface(std::exchange(reader->surface, 0));
}

}  // namespace

void register_framework_image_reader(rt::NativeRegistry& r) {
  // --- ImageReader ----------------------------------------------------------------------------
  r.bind(kReader, "nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(kReader, "nativeInit", "(Ljava/lang/Object;IIIJII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t width = a.i32(2), height = a.i32(3), max_images = a.i32(4), format = a.i32(7), space = a.i32(8);
    const uint64_t usage = uint64_t(a.i64(5));
    // Android ends the process here (setMaxAcquiredBufferCount).
    if (max_images < 1 || max_images > kBufferSlots - 2) {
      failed(rt, kRuntimeException, "Failed to allocate native buffer consumer for hal format 0x%x", uint32_t(format));
    }
    auto reader = std::make_shared<Reader>(width, height, uint32_t(format), usage, max_images, space);
    reader->java = std::make_shared<rt::GlobalRef>(rt, a.h(1));
    reader->surface = consumer_surface(reader);
    set_long(rt, a.h(0), "mNativeContext", readers().add(std::move(reader)));
    return 0;
  }, rt::ApiStatus::kPartial, "images RGBA des producteurs seulement : ni JPEG, ni RAW, ni profondeur");
  r.bind(kReader, "nativeClose", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    close_reader(rt, a.h(0));
    return 0;
  });
  r.bind(kReader, "nativeGetSurface", "()Landroid/view/Surface;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto reader = reader_of(rt, a.h(0));
    if (!reader || !retain_native_surface(reader->surface)) rt.throw_new(kRuntimeException, "Buffer consumer is uninitialized");
    const uint64_t surface = uint64_t(reader->surface);
    return rt::ret_obj(construct(rt, "Landroid/view/Surface;", "(J)V", {uint32_t(surface), uint32_t(surface >> 32)}));
  });
  r.bind(kReader, "nativeImageSetup", "(Landroid/media/Image;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(set_up(rt, a.h(0), a.h(1)));
  });
  r.bind(kReader, "nativeReleaseImage", "(Landroid/media/Image;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!reader_of(rt, a.h(0))) log_line("W", "ImageReader#close called before Image#close, consider calling Image#close first");
    release_image(rt, a.h(1));
    return 0;
  });
  r.bind(kReader, "nativeDetachImage", "(Landroid/media/Image;Z)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(detach_image(rt, a.h(0), a.h(1), a.i32(2) != 0));
  });
  r.bind(kReader, "nativeDiscardFreeBuffers", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto reader = reader_of(rt, a.h(0));
    if (!reader) rt.throw_new(kIllegalState, "ImageReader was already closed");
    std::lock_guard<std::mutex> guard(reader->lock);
    reader->discard_free();
    return 0;
  });

  // --- ImageReader.SurfaceImage -----------------------------------------------------------------
  r.bind(kImage, "nativeCreatePlanes", "(IIJ)[Landroid/media/ImageReader$SurfaceImage$SurfacePlane;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(create_planes(rt, a.h(0), a.i32(1), uint32_t(a.i32(2)), uint64_t(a.i64(3))));
  });
  r.bind(kImage, "nativeGetWidth", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto item = item_of(rt, a.h(0));
    return rt::ret_int(item ? int32_t(item->buffer->description.width) : -1);
  });
  r.bind(kImage, "nativeGetHeight", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto item = item_of(rt, a.h(0));
    return rt::ret_int(item ? int32_t(item->buffer->description.height) : -1);
  });
  r.bind(kImage, "nativeGetFormat", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const uint32_t wanted = uint32_t(a.i32(1));
    if (wanted == kBufferImplementationDefined) return rt::ret_int(int32_t(kBufferImplementationDefined));
    auto item = initialized(rt, a.h(0));
    uint32_t hal = hal_format(wanted);  // applyFormatOverrides
    if (hal == kBufferNv21 || hal == kBufferYv12) hal = kBufferYuv420;  // isPossiblyYUV
    return rt::ret_int(int32_t(public_format(hal, item->image.data_space)));
  });
  r.bind(kImage, "nativeGetFenceFd", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(-1); });
  r.bind(kImage, "nativeGetHardwareBuffer", "()Landroid/hardware/HardwareBuffer;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(hardware_buffer_object(rt, initialized(rt, a.h(0))->buffer.get()));
  });

  // --- PublicFormatUtils ------------------------------------------------------------------------
  const char* formats = "Landroid/media/PublicFormatUtils;";
  r.bind(formats, "nativeGetHalFormat", "(I)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(hal_format(uint32_t(a.i32(0)))));
  });
  r.bind(formats, "nativeGetHalDataspace", "(I)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(default_data_space(uint32_t(a.i32(0))));
  });
  r.bind(formats, "nativeGetPublicFormat", "(II)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(public_format(uint32_t(a.i32(0)), a.i32(1))));
  });
}

}  // namespace aa::bridge
