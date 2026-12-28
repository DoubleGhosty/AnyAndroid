// android.media.ImageReader natives, and PublicFormatUtils (android_media_ImageReader.cpp, android_media_Utils.cpp and
// android_media_PublicFormatUtils.cpp of android-17.0.0_r1) over the queue of image_queue.h.
//
// - The Surface of the reader takes the images of a Canvas, OpenGL ES or a decoder; postEventFromNative tells of each.
// - An image taken is a HardwareBuffer of the reader's format; its planes are direct ByteBuffers over it, which keep it
//   alive: on Android, reading one after Image.close() may end the process.
// - An image detached (for an ImageWriter) counts among the reader's until it is closed, as its BufferItem does.
//
// Not done: what only a camera or an encoder gives (JPEG, HEIC, RAW, depth: the producers here give RGBA images,
// ImageWriter those of a reader), fences (images are finished when they are queued: -1), createImagePlanes of a
// GraphicBuffer.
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
#include "framework-bridge/image_planes.h"
#include "framework-bridge/image_queue.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kReader = "Landroid/media/ImageReader;";
constexpr const char* kImage = "Landroid/media/ImageReader$SurfaceImage;";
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
  ImageLock lock;
};

HandleTable<Reader>& readers() {
  static auto* t = new HandleTable<Reader>(0x1150);  // never destroyed
  return *t;
}
HandleTable<Item>& items() {
  static auto* t = new HandleTable<Item>(0x1151);
  return *t;
}

std::shared_ptr<Reader> reader_of(Runtime& rt, Handle thiz) { return readers().get(image_long(rt, thiz, "mNativeContext")); }
std::shared_ptr<Item> item_of(Runtime& rt, Handle image) { return items().get(image_long(rt, image, "mNativeBuffer")); }
std::shared_ptr<Item> initialized(Runtime& rt, Handle image) {
  auto item = item_of(rt, image);
  if (!item) rt.throw_new(kIllegalState, "Image is not initialized");
  return item;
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
  set_image_long(rt, image, "mTimestamp", item->image.timestamp);
  set_image_int(rt, image, "mDataSpace", item->image.data_space);
  set_image_int(rt, image, "mTransform", item->image.transform);
  set_image_int(rt, image, "mScalingMode", item->image.scaling_mode);
  if (const CropRect& c = item->image.crop; !c.empty()) {
    const Handle rect = construct(rt, "Landroid/graphics/Rect;", "(IIII)V",
                                  {uint32_t(c.left), uint32_t(c.top), uint32_t(c.right), uint32_t(c.bottom)});
    set_image_object(rt, image, "mCropRect", "Landroid/graphics/Rect;", rect);
  }
  set_image_long(rt, image, "mNativeBuffer", items().add(std::move(item)));
  return kAcquired;
}

// ImageReader_imageRelease.
void release_image(Runtime& rt, Handle image) {
  const int64_t handle = image_long(rt, image, "mNativeBuffer");
  auto item = items().get(handle);
  if (!item) return;  // releasing a closed image is harmless
  item->lock.unlock(*item->buffer);
  items().remove(handle);
  set_image_long(rt, image, "mNativeBuffer", 0);
  --item->reader->items;
  std::lock_guard<std::mutex> guard(item->reader->lock);
  item->reader->release(item->image);
}

int32_t detach_image(Runtime& rt, Handle thiz, Handle image, bool illegal_state) {
  auto reader = reader_of(rt, thiz);
  if (!reader) rt.throw_new(kIllegalState, "ImageReader was already closed");
  auto item = item_of(rt, image);
  if (!item) rt.throw_new(kIllegalState, "Image detach from ImageReader failed: buffer was already released");
  item->lock.unlock(*item->buffer);
  if (!item->image.buffer || item->reader != reader) {
    rt.throw_new(illegal_state ? kIllegalState : kRuntimeException, "nativeDetachImage failed for image!!!");
  }
  std::lock_guard<std::mutex> guard(reader->lock);
  reader->detach(item->image);
  return 0;
}

void close_reader(Runtime& rt, Handle thiz) {
  const int64_t handle = image_long(rt, thiz, "mNativeContext");
  auto reader = readers().get(handle);
  if (!reader) return;
  set_image_long(rt, thiz, "mNativeContext", 0);
  readers().remove(handle);
  reader->java = nullptr;
  reader->abandon();
  release_native_surface(std::exchange(reader->surface, 0));
}

}  // namespace

std::shared_ptr<HardwareBuffer> reader_image_buffer(int64_t image) {
  auto item = items().get(image);
  return item ? item->buffer : nullptr;
}

void register_framework_image_reader(rt::NativeRegistry& r) {
  // --- ImageReader ----------------------------------------------------------------------------
  r.bind(kReader, "nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(kReader, "nativeInit", "(Ljava/lang/Object;IIIJII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t width = a.i32(2), height = a.i32(3), max_images = a.i32(4), format = a.i32(7), space = a.i32(8);
    const uint64_t usage = uint64_t(a.i64(5));
    // Android ends the process here (setMaxAcquiredBufferCount).
    if (max_images < 1 || max_images > kBufferSlots - 2) {
      image_error(rt, kRuntimeException, "Failed to allocate native buffer consumer for hal format 0x%x", uint32_t(format));
    }
    auto reader = std::make_shared<Reader>(width, height, uint32_t(format), usage, max_images, space);
    reader->java = std::make_shared<rt::GlobalRef>(rt, a.h(1));
    reader->surface = consumer_surface(reader);
    set_image_long(rt, a.h(0), "mNativeContext", readers().add(std::move(reader)));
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
    auto item = item_of(rt, a.h(0));
    ImageLock none;
    return rt::ret_obj(create_image_planes(rt, a.h(0), kImage, a.i32(1), hal_format(uint32_t(a.i32(2))),
                                           item ? item->buffer : nullptr, item ? item->lock : none,
                                           (uint64_t(a.i64(3)) & kUsageCpuWrite) != 0));
  });
  r.bind(kImage, "nativeGetWidth", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto item = item_of(rt, a.h(0));
    return rt::ret_int(item ? item->image.width : -1);
  });
  r.bind(kImage, "nativeGetHeight", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto item = item_of(rt, a.h(0));
    return rt::ret_int(item ? item->image.height : -1);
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
