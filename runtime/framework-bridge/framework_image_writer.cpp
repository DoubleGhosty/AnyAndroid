// android.media.ImageWriter natives, and SurfaceUtils of android.hardware.camera2 (android_media_ImageWriter.cpp and
// android_hardware_camera2_utils_SurfaceUtils.cpp of android-17.0.0_r1): images the application fills, for any Surface.
//
// - The writer has its buffers, as many as BufferQueue gives it (its images and those the consumer may hold): each goes to
//   the consumer with its image, and comes back when the consumer lets it go; postEventFromNative tells of it. Taking an
//   image waits for a free place.
// - An ImageReader of the same format gets the buffer itself: not one byte is copied. A SurfaceTexture and a window get
//   RGBA pixels made from it, the crop cut out.
// - An image of an ImageReader is queued without a copy too (attachBuffer), and leaves the writer once it was used.
//
// Not done: fences (a buffer is finished when it is queued), a window that waits for the image's timestamp, a mirrored
// image told as such to a SurfaceTexture's matrix (its transform is), nativeAttachAndQueueGraphicBuffer (images that come
// neither from a reader nor from here), Android's refusal of a second producer on the Surface.
//
// Handle tables: 0x1152 (one entry per writer, in ImageWriter.mNativeContext), 0x1153 (one per image taken, in
// ImageWriter.WriterSurfaceImage.mNativeBuffer).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "common/log.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/image_planes.h"
#include "framework-bridge/image_queue.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/video_output.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kWriter = "Landroid/media/ImageWriter;";
constexpr const char* kImage = "Landroid/media/ImageWriter$WriterSurfaceImage;";
constexpr const char* kIllegalState = "Ljava/lang/IllegalStateException;";
constexpr const char* kIllegalArgument = "Ljava/lang/IllegalArgumentException;";
constexpr const char* kRuntimeException = "Ljava/lang/RuntimeException;";
constexpr const char* kNoContext = "ImageWriterContext is not initialized";
constexpr const char* kAbandoned = "Surface has been abandoned";
constexpr const char* kNoImage = "Image is not initialized";
constexpr int64_t kTimestampAuto = std::numeric_limits<int64_t>::min();  // NATIVE_WINDOW_TIMESTAMP_AUTO
constexpr int32_t kFreeze = 0, kScaleCrop = 2;                           // NATIVE_WINDOW_SCALING_MODE_*
constexpr uint32_t kFlipH = 1, kFlipV = 2, kRotate90 = 4;                // NATIVE_WINDOW_TRANSFORM_*

// JNIImageWriterContext, and the producer's side of its BufferQueue.
struct Writer {
  ~Writer() { disconnect(); }

  // Its images still queued keep a writer: once closed, it no longer keeps the queue.
  void disconnect() {
    if (const int64_t s = surface.exchange(0)) release_native_surface(s);
    consumer = nullptr;
  }
  bool abandoned() const {
    int32_t w = 0, h = 0;
    return !native_surface_size(surface, w, h);
  }

  std::atomic<int64_t> surface{0};          // a reference
  std::shared_ptr<ImageConsumer> consumer;  // null: a window
  int32_t width = 0, height = 0;            // the application's, 0: the Surface's own
  uint32_t format = 0;
  int32_t data_space = 0;
  uint64_t usage = 0;
  int32_t places = 0;                       // setBufferCount
  std::shared_ptr<rt::GlobalRef> java;      // with the runtime's lock: the WeakReference of the writer, null once closed

  // Taken last: a buffer comes back with the consumer's lock held.
  std::mutex lock;
  std::condition_variable changed;
  std::deque<std::shared_ptr<HardwareBuffer>> free;  // the first given back first
  int32_t busy = 0;                                  // places whose buffer is with the application or the consumer
  int32_t released = 0;                              // onBufferReleased, not told yet
  bool closed = false;
  std::shared_ptr<LentBuffer> shown;                 // a window's current image
};

// A place of the queue, with its buffer.
struct Place final : LentBuffer {
  explicit Place(std::shared_ptr<Writer> w) : writer(std::move(w)) {}
  ~Place() override {
    {
      std::lock_guard<std::mutex> guard(writer->lock);
      --writer->busy;
      // A consumer that kept the buffer (detachBuffer) tells nobody, an image given back unused neither. What the
      // application attached leaves with each release.
      if (buffer && queued) ++writer->released;
      if (buffer && !attached && !writer->closed) writer->free.push_back(std::move(buffer));
    }
    writer->changed.notify_all();
  }
  std::shared_ptr<Writer> writer;
  bool queued = false, attached = false;
};

struct Input {
  std::shared_ptr<Place> place;
  ImageLock lock;
};

HandleTable<Writer>& writers() {
  static auto* t = new HandleTable<Writer>(0x1152);  // never destroyed
  return *t;
}
HandleTable<Input>& inputs() {
  static auto* t = new HandleTable<Input>(0x1153);
  return *t;
}

std::shared_ptr<Writer> writer_of(Runtime& rt, int64_t context) {
  auto writer = writers().get(context);
  if (!writer) rt.throw_new(kIllegalState, kNoContext);
  return writer;
}
std::shared_ptr<Input> input_of(Runtime& rt, Handle image) {
  auto input = inputs().get(image_long(rt, image, "mNativeBuffer"));
  if (!input) rt.throw_new(kIllegalState, kNoImage);
  return input;
}
// Image_setNativeContext with no buffer.
void clear_image(Runtime& rt, Handle image) {
  inputs().remove(image_long(rt, image, "mNativeBuffer"));
  set_image_long(rt, image, "mNativeBuffer", 0);
  set_image_int(rt, image, "mNativeFenceFd", -1);
  set_image_int(rt, image, "mDataSpace", 0);
}

// The thread that tells the application of its buffers: they come back on any thread, and under locks.
void tell(Runtime& rt, const std::shared_ptr<Writer>& writer) {
  for (;;) {
    {
      std::unique_lock<std::mutex> guard(writer->lock);
      writer->changed.wait(guard, [&] { return writer->closed || writer->released > 0; });
      if (writer->closed) return;
      --writer->released;
    }
    if (writer->abandoned()) continue;  // a consumer that goes away releases nothing
    rt::Runtime::Scope scope(rt, "ImageWriter");
    const std::shared_ptr<rt::GlobalRef> weak = writer->java;
    if (weak) rt.call_static(kWriter, "postEventFromNative", "(Ljava/lang/Object;)V", {weak->get()});
  }
}

int64_t init(Runtime& rt, Handle thiz, Handle weak, Handle surface, int32_t max_images, int32_t width, int32_t height,
             bool as_surface, int32_t format, int32_t data_space, int64_t usage) {
  auto writer = std::make_shared<Writer>();
  const int64_t native = surface != kNull ? image_long(rt, surface, "mNativeObject") : 0;
  if (!native || !retain_native_surface(native)) rt.throw_new(kIllegalArgument, "The surface has been released");
  writer->surface = native;
  QueueDefaults defaults;
  if (!native_surface_defaults(native, defaults)) rt.throw_new(kRuntimeException, "Failed to connect to native window");
  writer->consumer = native_surface_consumer(native);
  if (width > 0 && height > 0) writer->width = width, writer->height = height;
  writer->format = as_surface ? defaults.format : uint32_t(format);
  writer->data_space = as_surface ? defaults.data_space : data_space;
  set_image_int(rt, thiz, "mWriterFormat", int32_t(public_format(writer->format, writer->data_space)));
  writer->usage = usage != -1 ? uint64_t(usage) : writer->format == kBufferImplementationDefined ? 0 : 0x30;  // SW_WRITE_OFTEN
  writer->places = max_images + defaults.undequeued;
  if (max_images < 1 || writer->places > kBufferSlots) rt.throw_new(kRuntimeException, "Set buffer count failed");
  writer->java = std::make_shared<rt::GlobalRef>(rt, weak);
  std::thread([&rt, writer] { tell(rt, writer); }).detach();
  return writers().add(std::move(writer));
}

// BufferQueueProducer::waitForFreeSlotThenRelock: a place, without its buffer. Null once nobody consumes any more.
std::shared_ptr<Place> wait_for_place(Runtime& rt, const std::shared_ptr<Writer>& writer) {
  std::shared_ptr<Place> place;
  rt.run_blocking([&] {
    while (!writer->abandoned()) {
      std::unique_lock<std::mutex> guard(writer->lock);
      if (!writer->changed.wait_for(guard, std::chrono::milliseconds(50), [&] { return writer->busy < writer->places; })) continue;
      ++writer->busy;
      guard.unlock();
      place = std::make_shared<Place>(writer);
      return;
    }
  });
  return place;
}

void dequeue(Runtime& rt, int64_t context, Handle image) {
  auto writer = writer_of(rt, context);
  auto input = std::make_shared<Input>();
  input->place = wait_for_place(rt, writer);
  int32_t w = 0, h = 0;
  if (!input->place || !native_surface_size(writer->surface, w, h)) rt.throw_new(kIllegalState, kAbandoned);
  if (writer->width > 0) w = writer->width, h = writer->height;
  // A PRIVATE image is one of RGBA pixels here, that no plane shows.
  const uint32_t format = writer->format == kBufferImplementationDefined ? uint32_t(kBufferRgba8888) : writer->format;
  {
    std::lock_guard<std::mutex> guard(writer->lock);
    while (!writer->free.empty() && !input->place->buffer) {
      auto buffer = std::move(writer->free.front());
      writer->free.pop_front();
      if (buffer->description.width == uint32_t(w) && buffer->description.height == uint32_t(h)) input->place->buffer = std::move(buffer);
    }
  }
  if (!input->place->buffer) {
    HardwareBuffer* b = nullptr;
    if (allocate_buffer({uint32_t(w), uint32_t(h), 1, format, writer->usage, 0, 0, 0}, &b) != 0) {
      rt.throw_new(kRuntimeException, "dequeue buffer failed");
    }
    input->place->buffer = hold_buffer(b);
    release_buffer(b);
  }
  set_image_int(rt, image, "mNativeFenceFd", -1);
  set_image_int(rt, image, "mDataSpace", writer->data_space);
  set_image_long(rt, image, "mNativeBuffer", inputs().add(std::move(input)));
}

// The part of a buffer to show as RGBA pixels, turned as `transform` says when `turn`; null for a format that is no
// picture.
std::shared_ptr<PixelBuffer> picture(HardwareBuffer& b, const CropRect& crop, uint32_t transform, int32_t& width, int32_t& height) {
  std::optional<std::vector<uint32_t>> all;
  {
    std::lock_guard<std::mutex> copying(b.copying);
    all = buffer_rgba(b);
  }
  if (!all) return nullptr;
  auto out = std::make_shared<PixelBuffer>();
  const int32_t stride = int32_t(b.description.width);
  width = crop.right - crop.left, height = crop.bottom - crop.top;
  if (width == stride && height == int32_t(b.description.height) && !(transform & (kFlipH | kFlipV))) {
    out->data = std::move(*all);
  } else {
    out->data.reserve(size_t(width) * size_t(height));
    for (int32_t y = 0; y < height; ++y) {
      const uint32_t* row = all->data() + size_t(transform & kFlipV ? crop.bottom - 1 - y : crop.top + y) * size_t(stride);
      if (transform & kFlipH) {
        for (int32_t x = crop.right; x-- > crop.left;) out->data.push_back(row[x]);
      } else {
        out->data.insert(out->data.end(), row + crop.left, row + crop.right);
      }
    }
  }
  return out;
}

// Surface::queueBuffer, for a buffer that has its place; nothing is told when the consumer is gone (false).
bool queue(Runtime& rt, const std::shared_ptr<Writer>& writer, std::shared_ptr<Place> place, int64_t timestamp, int32_t data_space,
           CropRect crop, uint32_t transform, int32_t scaling_mode) {
  if (writer->abandoned()) return false;
  const std::shared_ptr<HardwareBuffer> buffer = place->buffer;
  const int32_t w = int32_t(buffer->description.width), h = int32_t(buffer->description.height);
  crop = {std::max(crop.left, 0), std::max(crop.top, 0), std::min(crop.right, w), std::min(crop.bottom, h)};
  if (crop.empty()) crop = {0, 0, w, h};
  buffer->data_space = data_space;
  place->queued = true;
  std::function<void(Runtime&)> listeners;
  std::shared_ptr<LentBuffer> before;  // let go without a lock
  if (writer->consumer) {
    QueuedImage image;
    image.width = w, image.height = h;
    image.timestamp = timestamp == kTimestampAuto ? clock::monotonic_nanos() : timestamp;
    image.transform = transform, image.data_space = data_space, image.scaling_mode = scaling_mode;
    image.droppable = false;  // a queue in synchronous mode
    if (writer->consumer->takes_buffer(buffer->description.format)) {
      image.crop = crop;
    } else {
      rt.run_blocking([&] { image.pixels = picture(*buffer, crop, 0, image.width, image.height); });
      if (!image.pixels) return true;  // a consumer that cannot read the format shows nothing
    }
    image.lent = std::move(place);
    listeners = writer->consumer->queue_image(std::move(image));
  } else {
    int32_t to_width = 0, to_height = 0;
    if (!native_surface_size(writer->surface, to_width, to_height)) return false;
    // BLASTBufferItemConsumer rejects a buffer of another size than the window's, unless it is to be scaled.
    const bool turned = (transform & kRotate90) != 0;
    if (scaling_mode == kFreeze && ((turned ? h : w) != to_width || (turned ? w : h) != to_height)) {
      log::debug("ImageWriter", "image " + std::to_string(w) + "x" + std::to_string(h) + " refusée par une fenêtre de " +
                                    std::to_string(to_width) + "x" + std::to_string(to_height));
      return true;
    }
    rt.run_blocking([&] {
      int32_t from_width = 0, from_height = 0;
      auto pixels = picture(*buffer, crop, transform, from_width, from_height);
      if (!pixels) return;
      if (turned || from_width != to_width || from_height != to_height) {
        auto fitted = std::make_shared<PixelBuffer>();
        fitted->data.resize(size_t(to_width) * size_t(to_height));
        fit_picture(pixels->data.data(), from_width, from_height, turned ? 90 : 0, scaling_mode == kScaleCrop, fitted->data.data(),
                    to_width, to_height);
        pixels = std::move(fitted);
      }
      listeners = post_native_surface_frame(writer->surface, std::move(pixels), to_width, to_height);
      std::lock_guard<std::mutex> guard(writer->lock);
      before = std::exchange(writer->shown, std::move(place));
    });
  }
  if (listeners) listeners(rt);
  return true;
}

void queue_input(Runtime& rt, int64_t context, Handle image, int64_t timestamp, int32_t data_space, const CropRect& crop,
                 uint32_t transform, int32_t scaling_mode) {
  auto writer = writer_of(rt, context);
  auto input = input_of(rt, image);
  input->lock.unlock(*input->place->buffer);
  if (writer->abandoned()) rt.throw_new(kIllegalState, kAbandoned);
  // The end of this image, whatever the consumer makes of it.
  auto place = std::move(input->place);
  clear_image(rt, image);
  if (!queue(rt, writer, std::move(place), timestamp, data_space, crop, transform, scaling_mode)) rt.throw_new(kIllegalState, kAbandoned);
}

int32_t attach_and_queue(Runtime& rt, int64_t context, int64_t reader_image, uint32_t format, int64_t timestamp, int32_t data_space,
                         const CropRect& crop, uint32_t transform, int32_t scaling_mode) {
  auto writer = writer_of(rt, context);
  if ((writer->format == kBufferImplementationDefined) != (format == kBufferImplementationDefined)) {
    rt.throw_new(kIllegalState, "Trying to attach an opaque image into a non-opaque ImageWriter, or vice versa");
  }
  auto buffer = reader_image_buffer(reader_image);
  if (!buffer) rt.throw_new(kIllegalState, "Image is not initialized or already closed");
  auto place = wait_for_place(rt, writer);
  if (!place) rt.throw_new(kIllegalState, kAbandoned);
  place->buffer = std::move(buffer);
  place->attached = true;
  if (!queue(rt, writer, std::move(place), timestamp, data_space, crop, transform, scaling_mode)) rt.throw_new(kIllegalState, kAbandoned);
  return 0;
}

void close_writer(int64_t context) {
  auto writer = writers().get(context);
  if (!writer) return;
  writers().remove(context);
  writer->java = nullptr;
  std::deque<std::shared_ptr<HardwareBuffer>> free;
  std::shared_ptr<LentBuffer> shown;
  {
    std::lock_guard<std::mutex> guard(writer->lock);
    writer->closed = true;
    free.swap(writer->free);
    shown = std::move(writer->shown);
  }
  writer->changed.notify_all();
  writer->disconnect();
}

CropRect crop_at(NativeArgs& a, uint32_t first) { return {a.i32(first), a.i32(first + 1), a.i32(first + 2), a.i32(first + 3)}; }

// getNativeWindow of a Surface object: 0 when it has none.
int64_t surface_of(Runtime& rt, Handle surface) { return surface != kNull ? image_long(rt, surface, "mNativeObject") : 0; }

}  // namespace

void register_framework_image_writer(rt::NativeRegistry& r) {
  // --- ImageWriter ----------------------------------------------------------------------------
  r.bind(kWriter, "nativeClassInit", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(kWriter, "nativeInit", "(Ljava/lang/Object;Landroid/view/Surface;IIIZIIJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(init(rt, a.h(0), a.h(1), a.h(2), a.i32(3), a.i32(4), a.i32(5), a.i32(6) != 0, a.i32(7), a.i32(8), a.i64(9)));
  }, rt::ApiStatus::kPartial, "ni barrières, ni attente de l'heure d'une image pour une fenêtre");
  r.bind(kWriter, "nativeClose", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    close_writer(a.i64(1));
    return 0;
  });
  r.bind(kWriter, "nativeDequeueInputImage", "(JLandroid/media/Image;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    dequeue(rt, a.i64(1), a.h(3));
    return 0;
  });
  r.bind(kWriter, "nativeQueueInputImage", "(JLandroid/media/Image;JIIIIIII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    queue_input(rt, a.i64(1), a.h(3), a.i64(4), a.i32(6), crop_at(a, 7), uint32_t(a.i32(11)), a.i32(12));
    return 0;
  });
  r.bind(kWriter, "nativeAttachAndQueueImage", "(JJIJIIIIIII)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(attach_and_queue(rt, a.i64(1), a.i64(3), uint32_t(a.i32(5)), a.i64(6), a.i32(8), crop_at(a, 9),
                                        uint32_t(a.i32(13)), a.i32(14)));
  });
  r.bind(kWriter, "cancelImage", "(JLandroid/media/Image;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!writers().get(a.i64(1))) {
      log::write_standard(2, "W/ImageWriter_JNI: ImageWriter#close called before Image#close, consider calling Image#close first\n");
      return 0;
    }
    auto input = inputs().get(image_long(rt, a.h(3), "mNativeBuffer"));
    if (!input) return 0;  // cancelling a cancelled image is harmless
    input->lock.unlock(*input->place->buffer);
    clear_image(rt, a.h(3));
    return 0;
  });

  // --- ImageWriter.WriterSurfaceImage ---------------------------------------------------------
  r.bind(kImage, "nativeCreatePlanes", "(II)[Landroid/media/ImageWriter$WriterSurfaceImage$SurfacePlane;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto input = inputs().get(image_long(rt, a.h(0), "mNativeBuffer"));
    ImageLock none;
    return rt::ret_obj(create_image_planes(rt, a.h(0), kImage, a.i32(1), hal_format(uint32_t(a.i32(2))),
                                           input ? input->place->buffer : nullptr, input ? input->lock : none, true));
  });
  r.bind(kImage, "nativeGetWidth", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(input_of(rt, a.h(0))->place->buffer->description.width));
  });
  r.bind(kImage, "nativeGetHeight", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(input_of(rt, a.h(0))->place->buffer->description.height));
  });
  r.bind(kImage, "nativeGetFormat", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto input = input_of(rt, a.h(0));
    return rt::ret_int(int32_t(public_format(input->place->writer->format, a.i32(1))));
  });
  r.bind(kImage, "nativeSetFenceFd", "(I)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    // Image_setFenceFd owns the descriptor. Nobody waits for it: it is closed at once.
    if (const int32_t fd = a.i32(1); fd >= 0) libcore_vfs().close(fd);
    return 0;
  }, rt::ApiStatus::kPartial, "la barrière n'est pas attendue");
  r.bind(kImage, "nativeGetHardwareBuffer", "()Landroid/hardware/HardwareBuffer;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_obj(hardware_buffer_object(rt, input_of(rt, a.h(0))->place->buffer.get()));
  });

  // --- SurfaceUtils ---------------------------------------------------------------------------
  const char* utils = "Landroid/hardware/camera2/utils/SurfaceUtils;";
  constexpr int32_t kBadValue = -22;  // OVERRIDE_SURFACE_ERROR: whatever the error is
  r.bind(utils, "nativeDetectSurfaceType", "(Landroid/view/Surface;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    QueueDefaults defaults;
    return rt::ret_int(native_surface_defaults(surface_of(rt, a.h(0)), defaults) ? int32_t(defaults.format) : kBadValue);
  });
  r.bind(utils, "nativeDetectSurfaceDataspace", "(Landroid/view/Surface;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    QueueDefaults defaults;
    return rt::ret_int(native_surface_defaults(surface_of(rt, a.h(0)), defaults) ? defaults.data_space : kBadValue);
  });
  r.bind(utils, "nativeDetectSurfaceDimens", "(Landroid/view/Surface;[I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == kNull) return rt::ret_int(kBadValue);
    auto& dimens = rt.array(a.h(1), "dimens");
    int32_t size[2] = {};
    if (dimens.length < 2 || !native_surface_size(surface_of(rt, a.h(0)), size[0], size[1])) return rt::ret_int(kBadValue);
    std::memcpy(dimens.data.data(), size, sizeof size);
    return 0;
  });
  r.bind(utils, "nativeDetectSurfaceUsageFlags", "(Landroid/view/Surface;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    QueueDefaults defaults;
    if (!native_surface_defaults(surface_of(rt, a.h(0)), defaults)) {
      rt.throw_new("Ljava/lang/UnsupportedOperationException;", "Could not retrieve native window from surface.");
    }
    return rt::ret_long(int64_t(defaults.usage));
  });
  for (const char* id : {"nativeGetSurfaceId", "nativeGetSurfaceUniqueId"}) {
    r.bind(utils, id, "(Landroid/view/Surface;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
      QueueDefaults defaults;
      uint64_t queue = 0;
      native_surface_defaults(surface_of(rt, a.h(0)), defaults, &queue);
      return rt::ret_long(int64_t(queue));
    });
  }
}

}  // namespace aa::bridge
