// AImageReader and AImage (libmediandk): a window whose images native code takes one by one, as shared buffers or planes
// of bytes. After frameworks/av/media/ndk/{NdkImageReader,NdkImage}.cpp and libs/ui/PublicFormat.cpp at
// android-17.0.0_r1.
//
// Its queue is image_queue.h's, as android.media.ImageReader's.
//
// Not done: what only a camera or an encoder gives (JPEG, HEIC, RAW, depth), P010; the usage bits of the producer; a
// window sent to another process (AImageReader_getWindowNativeHandle, which new devices refuse too).
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "common/log.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/image_queue.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

constexpr const char* kTag = "NdkImageReader";
// media_status_t (NdkMediaError.h).
constexpr int32_t kOk = 0, kErrorUnknown = -10000, kErrorUnsupported = -10002, kErrorInvalidObject = -10003, kErrorInvalidParameter = -10004,
                  kNoBufferAvailable = -30001, kMaxImagesAcquired = -30002, kCannotLockImage = -30003;
constexpr uint64_t kCpuRead = 3;       // AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN

int32_t planes_of(uint32_t format) {  // AImageReader::getNumPlanesForFormat
  switch (format) {
    case kBufferYuv420: case kBufferP010: return 3;
    case kBufferRgba8888: case kBufferRgbx8888: case kBufferRgb888: case kBufferRgb565: case kBufferRgbaF16: case kPublicJpeg: case kBufferRaw16:
    case kPublicRawDepth: case kPublicRawPrivate: case kPublicRaw10: case kPublicRaw12: case kPublicRaw14: case kPublicDepth16: case kPublicDepthPointCloud: case kBufferY8:
    case kPublicHeic: case kPublicDepthJpeg: case kPublicRawDepth10: return 1;
    case kBufferImplementationDefined: return 0;  // AIMAGE_FORMAT_PRIVATE
    default: return -1;
  }
}

template <typename Fn>
Fn* shim(const char* name) {
  return reinterpret_cast<Fn*>(bionic::lookup(name));
}

// The reader's ALooper: calls the application back, in order, on a thread of its own, which is one of the shims' since
// what it runs is native code.
class CallbackThread : public std::enable_shared_from_this<CallbackThread> {
 public:
  void post(std::function<void()> event) {
    std::lock_guard<std::mutex> guard(lock_);
    if (quit_) return;
    events_.push_back(std::move(event));
    if (!started_) {
      using Start = void* AA_SYSV(void*);
      auto* self = new std::shared_ptr<CallbackThread>(shared_from_this());
      auto* create = shim<int AA_SYSV(int64_t*, const void*, Start*, void*)>("pthread_create");
      started_ = create && create(&thread_, nullptr, &run, self) == 0;
      if (!started_) {
        delete self;
        events_.clear();
        log::error(kTag, "Failed to start the looper");
        return;
      }
    }
    changed_.notify_all();
  }

  // No callback once it returns, other than the one it is called from.
  void stop() {
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (quit_) return;
      quit_ = true;
      events_.clear();
      if (!started_) return;
    }
    changed_.notify_all();
    if (id_ == std::this_thread::get_id()) {
      if (auto* detach = shim<int AA_SYSV(int64_t)>("pthread_detach")) detach(thread_);
    } else if (auto* join = shim<int AA_SYSV(int64_t, void**)>("pthread_join")) {
      join(thread_, nullptr);
    }
  }

 private:
  static void* AA_SYSV run(void* data) {
    std::unique_ptr<std::shared_ptr<CallbackThread>> given(static_cast<std::shared_ptr<CallbackThread>*>(data));
    const std::shared_ptr<CallbackThread> self = *given;
    given.reset();
    std::unique_lock<std::mutex> guard(self->lock_);
    self->id_ = std::this_thread::get_id();
    for (;;) {
      self->changed_.wait(guard, [&] { return self->quit_ || !self->events_.empty(); });
      if (self->quit_) return nullptr;
      auto event = std::move(self->events_.front());
      self->events_.pop_front();
      guard.unlock();
      event();
      event = nullptr;
      guard.lock();
    }
  }

  std::mutex lock_;
  std::condition_variable changed_;
  std::deque<std::function<void()>> events_;
  bool started_ = false, quit_ = false;
  int64_t thread_ = 0;  // its pthread_t
  std::thread::id id_;
};

struct Reader;
struct Image;

struct ImageListener {  // AImageReader_ImageListener
  void* context;
  void(AA_SYSV* available)(void* context, Reader* reader);
};
struct RemovedListener {  // AImageReader_BufferRemovedListener
  void* context;
  void(AA_SYSV* removed)(void* context, Reader* reader, HardwareBuffer* buffer);
};
struct CropRect {  // AImageCropRect
  int32_t left, top, right, bottom;
};

// AImage. The reader's lock guards it.
struct Image : TakenImage {
  std::shared_ptr<Reader> reader;
  int32_t format = 0, planes = 0;
};

// AImageReader.
struct Reader final : ImageQueue, std::enable_shared_from_this<Reader> {
  Reader(int32_t w, int32_t h, uint32_t f, uint64_t u, int32_t max)
      : ImageQueue(w, h, hal_format(f), u, max, default_data_space(f)), format(f), planes(planes_of(f)) {}

  std::function<void(rt::Runtime&)> available() override {
    if (listener.available) callbacks->post([call = listener, this] { call.available(call.context, this); });
    return nullptr;
  }
  void removed(std::shared_ptr<HardwareBuffer> buffer) override {
    if (!removed_listener.removed) return;
    callbacks->post([call = removed_listener, this, buffer = std::move(buffer)] { call.removed(call.context, this, buffer.get()); });
  }

  // --- The application's side, with the lock ---

  int32_t acquire(Image** out) {
    *out = nullptr;
    auto image = std::make_unique<Image>();
    switch (take(*image)) {
      case Taken::kTooMany:
        log::warn(kTag, "Unable to acquire a lockedBuffer, very likely client tries to lock more than maxImages buffers");
        return kMaxImagesAcquired;
      case Taken::kNothing: return kNoBufferAvailable;
      case Taken::kFailed: return kErrorUnknown;
      case Taken::kImage: break;
    }
    image->reader = shared_from_this();
    image->format = int32_t(image->buffer->description.format), image->planes = planes;
    images.push_back(image.get());
    *out = image.release();
    return kOk;
  }

  // AImage::close.
  void release_image(Image& image) {
    release(image);
    images.erase(std::remove(images.begin(), images.end(), &image), images.end());
  }

  void close() {
    void* its_window = nullptr;
    {
      std::lock_guard<std::mutex> guard(lock);
      if (!open) return;
      listener = {};
      removed_listener = {};
      its_window = std::exchange(window, nullptr);
    }
    abandon();
    callbacks->stop();
    {
      std::lock_guard<std::mutex> guard(lock);
      while (!images.empty()) release_image(*images.back());  // the application still deletes the AImage
    }
    release_native_window(its_window);
  }

  uint32_t format;
  int32_t planes;
  void* window = nullptr;      // one reference
  std::vector<Image*> images;  // acquired
  ImageListener listener{};
  RemovedListener removed_listener{};
  std::shared_ptr<CallbackThread> callbacks = std::make_shared<CallbackThread>();
  std::shared_ptr<Reader> self;  // the application's reference, until AImageReader_delete
};

int32_t invalid(const char* function) {
  log::error(kTag, std::string(function) + ": invalid argument");
  return kErrorInvalidParameter;
}

// --- AImageReader ------------------------------------------------------------------------------------------

int32_t AA_SYSV ir_new_with_usage(int32_t width, int32_t height, int32_t format, uint64_t usage, int32_t max_images, Reader** out) {
  if (!out) return invalid("AImageReader_newWithUsage");
  // Android checks the parameters, logs, and goes on: only what its queue refuses fails.
  if (planes_of(uint32_t(format)) < 0 || (format == int32_t(kBufferImplementationDefined) && (usage & kCpuRead))) {
    log::error(kTag, "validateParameters: format " + std::to_string(format) + " is not supported by AImageReader");
  }
  if (width < 1 || height < 1 || max_images < 1 || max_images > kBufferSlots) {
    log::error(kTag, "validateParameters: " + std::to_string(width) + "x" + std::to_string(height) + ", " + std::to_string(max_images) + " images");
    return kErrorUnknown;
  }
  auto reader = std::make_shared<Reader>(width, height, uint32_t(format), usage, max_images);
  const int64_t surface = consumer_surface(reader);
  reader->window = native_window_of(surface);
  release_native_surface(surface);  // the window has its own
  if (!reader->window) return kErrorUnknown;
  reader->self = reader;
  *out = reader.get();
  return kOk;
}
int32_t AA_SYSV ir_new(int32_t width, int32_t height, int32_t format, int32_t max_images, Reader** out) {
  return ir_new_with_usage(width, height, format, kCpuRead, max_images, out);
}
int32_t AA_SYSV ir_new_with_data_space(int32_t width, int32_t height, uint64_t usage, int32_t max_images, uint32_t hal, int32_t space,
                                       Reader** out) {
  return ir_new_with_usage(width, height, int32_t(public_format(hal, space)), usage, max_images, out);
}
void AA_SYSV ir_delete(Reader* r) {
  if (!r) return;
  r->close();
  const std::shared_ptr<Reader> last = std::move(r->self);  // its images may hold it still
}

int32_t AA_SYSV ir_window(Reader* r, void** out) {
  if (!r || !out) return invalid("AImageReader_getWindow");
  *out = r->window;
  return kOk;
}
template <typename T, typename Field>
int32_t read_field(Reader* r, T* out, Field field, const char* function) {
  if (!r || !out) return invalid(function);
  std::lock_guard<std::mutex> guard(r->lock);
  *out = T(field(*r));
  return kOk;
}
int32_t AA_SYSV ir_width(Reader* r, int32_t* out) {
  return read_field(r, out, [](Reader& x) { return x.width; }, "AImageReader_getWidth");
}
int32_t AA_SYSV ir_height(Reader* r, int32_t* out) {
  return read_field(r, out, [](Reader& x) { return x.height; }, "AImageReader_getHeight");
}
int32_t AA_SYSV ir_format(Reader* r, int32_t* out) {
  return read_field(r, out, [](Reader& x) { return x.format; }, "AImageReader_getFormat");
}
int32_t AA_SYSV ir_max_images(Reader* r, int32_t* out) {
  return read_field(r, out, [](Reader& x) { return x.max_images; }, "AImageReader_getMaxImages");
}

// The images are finished when they are queued: no fence, -1.
int32_t AA_SYSV ir_acquire_next_async(Reader* r, Image** out, int32_t* fence) {
  if (!r || !out) return invalid("AImageReader_acquireNextImageAsync");
  std::lock_guard<std::mutex> guard(r->lock);
  const int32_t status = r->acquire(out);
  if (status == kOk && fence) *fence = -1;
  return status;
}
int32_t AA_SYSV ir_acquire_next(Reader* r, Image** out) { return ir_acquire_next_async(r, out, nullptr); }

int32_t AA_SYSV ir_acquire_latest_async(Reader* r, Image** out, int32_t* fence) {
  if (!r || !out) return invalid("AImageReader_acquireLatestImageAsync");
  std::lock_guard<std::mutex> guard(r->lock);
  *out = nullptr;
  Image* last = nullptr;
  if (const int32_t status = r->acquire(&last)) return status;
  for (Image* next = nullptr; r->acquire(&next) == kOk;) {
    r->release_image(*last);
    delete last;
    last = next;
  }
  if (fence) *fence = -1;
  *out = last;
  return kOk;
}
int32_t AA_SYSV ir_acquire_latest(Reader* r, Image** out) { return ir_acquire_latest_async(r, out, nullptr); }

int32_t AA_SYSV ir_set_listener(Reader* r, const ImageListener* listener) {
  if (!r) return invalid("AImageReader_setImageListener");
  std::lock_guard<std::mutex> guard(r->lock);
  r->listener = listener ? *listener : ImageListener{};
  return kOk;
}
int32_t AA_SYSV ir_set_removed_listener(Reader* r, const RemovedListener* listener) {
  if (!r) return invalid("AImageReader_setBufferRemovedListener");
  std::lock_guard<std::mutex> guard(r->lock);
  r->removed_listener = listener ? *listener : RemovedListener{};
  return kOk;
}

int32_t AA_SYSV ir_set_usage(Reader* r, uint64_t usage) {
  if (!r) return invalid("AImageReader_setUsage");
  std::lock_guard<std::mutex> guard(r->lock);
  r->usage = usage;
  return kOk;
}
int32_t AA_SYSV ir_set_max_images(Reader* r, int32_t max_images) {
  if (!r) return invalid("AImageReader_setMaxImages");
  std::lock_guard<std::mutex> guard(r->lock);
  if (max_images < r->taken_count) return invalid("AImageReader_setMaxImages");
  if (max_images < 1 || max_images > kBufferSlots) return kErrorUnknown;
  r->max_images = max_images;
  return kOk;
}
int32_t AA_SYSV ir_set_default_size(Reader* r, int32_t width, int32_t height) {
  if (!r) return invalid("AImageReader_setDefaultBufferSize");
  if (width < 1 || height < 1) return kErrorUnknown;
  std::lock_guard<std::mutex> guard(r->lock);
  r->width = width, r->height = height;
  return kOk;
}
int32_t AA_SYSV ir_set_default_space(Reader* r, int32_t space) {
  if (!r) return invalid("AImageReader_setDefaultBufferDataSpace");
  std::lock_guard<std::mutex> guard(r->lock);
  r->space = space;
  return kOk;
}
int32_t AA_SYSV ir_set_default_format(Reader* r, int32_t format) {
  if (!r) return invalid("AImageReader_setDefaultAHardwareBufferFormat");
  std::lock_guard<std::mutex> guard(r->lock);
  r->format = r->hal = uint32_t(format);
  return kOk;
}
int32_t AA_SYSV ir_native_handle(Reader* r, void** out) { return r && out ? kErrorUnknown : kErrorInvalidParameter; }

// --- AImage ----------------------------------------------------------------------------------------------------

void AA_SYSV im_delete_async(Image* image, int32_t fence) {
  if (!image) return;
  if (fence >= 0) {
    if (auto* close = shim<int AA_SYSV(int)>("close")) close(fence);
  }
  {
    std::lock_guard<std::mutex> guard(image->reader->lock);
    image->reader->release_image(*image);
  }
  delete image;  // may end the reader
}
void AA_SYSV im_delete(Image* image) { im_delete_async(image, -1); }

// AImage::get*: `closed` for the image of a reader deleted since.
template <typename T, typename Field>
int32_t read_image(const Image* image, T* out, T closed, Field field) {
  if (!image || !out) return invalid("AImage");
  std::lock_guard<std::mutex> guard(image->reader->lock);
  *out = image->buffer ? T(field(*image)) : closed;
  return image->buffer ? kOk : kErrorInvalidObject;
}
int32_t AA_SYSV im_width(const Image* image, int32_t* out) {
  return read_image(image, out, -1, [](const Image& i) { return i.width; });
}
int32_t AA_SYSV im_height(const Image* image, int32_t* out) {
  return read_image(image, out, -1, [](const Image& i) { return i.height; });
}
int32_t AA_SYSV im_format(const Image* image, int32_t* out) {
  return read_image(image, out, -1, [](const Image& i) { return i.format; });
}
int32_t AA_SYSV im_planes(const Image* image, int32_t* out) {
  return read_image(image, out, -1, [](const Image& i) { return i.planes; });
}
int32_t AA_SYSV im_timestamp(const Image* image, int64_t* out) {
  return read_image(image, out, int64_t(-1), [](const Image& i) { return i.timestamp; });
}
int32_t AA_SYSV im_data_space(const Image* image, int32_t* out) {
  return read_image(image, out, -1, [](const Image& i) { return i.data_space; });
}
int32_t AA_SYSV im_crop(const Image* image, CropRect* out) {
  if (!image || !out) return invalid("AImage_getCropRect");
  std::lock_guard<std::mutex> guard(image->reader->lock);
  if (!image->buffer) return kErrorInvalidObject;
  *out = {0, 0, image->width, image->height};
  return kOk;
}
int32_t AA_SYSV im_buffer(const Image* image, HardwareBuffer** out) {
  if (!image || !out) return invalid("AImage_getHardwareBuffer");
  std::lock_guard<std::mutex> guard(image->reader->lock);
  if (!image->buffer) return kErrorInvalidObject;
  *out = image->buffer.get();  // the image's reference
  return kOk;
}
int32_t AA_SYSV im_transform(const Image* image, int32_t* out) {
  if (!image || !out) return invalid("AImage_getTransform");
  std::lock_guard<std::mutex> guard(image->reader->lock);
  if (!image->buffer) return kErrorInvalidObject;
  *out = image->transform;
  return kOk;
}

// The plane `index` for the processor (lockImage, then the bounds), or why not.
template <typename Use>
int32_t with_plane(const Image* image, int32_t index, Use use) {
  std::lock_guard<std::mutex> guard(image->reader->lock);
  if (!image->buffer) return kErrorInvalidObject;  // Android ends the process
  if (!(image->reader->usage & kCpuRead)) {
    log::error("NdkImage", "AImage does not have any software read usage bits set");
    return kCannotLockImage;
  }
  if (index < 0 || index >= image->planes) {
    log::error("NdkImage", "Error: planeIdx " + std::to_string(index) + " out of bound [0," + std::to_string(image->planes - 1) + "]");
    return kErrorInvalidParameter;
  }
  switch (image->format) {
    case kBufferYuv420: case kBufferP010: case kBufferRgba8888: case kBufferRgbx8888: case kBufferRgb888: case kBufferRgb565: case kBufferY8:
    case kBufferY16: case kBufferRaw16: return use(*image->buffer, image->buffer->layout.planes[index]);
    default: return kErrorUnsupported;  // RGBA_FP16 too
  }
}
int32_t AA_SYSV im_pixel_stride(const Image* image, int32_t plane, int32_t* out) {
  if (!image || !out) return invalid("AImage_getPlanePixelStride");
  return with_plane(image, plane, [&](HardwareBuffer& b, const BufferLayout::Plane& p) {
    *out = b.description.format == kBufferY16 ? 2 : int32_t(p.pixel_stride);
    return kOk;
  });
}
int32_t AA_SYSV im_row_stride(const Image* image, int32_t plane, int32_t* out) {
  if (!image || !out) return invalid("AImage_getPlaneRowStride");
  return with_plane(image, plane, [&](HardwareBuffer&, const BufferLayout::Plane& p) {
    *out = int32_t(p.row_stride);
    return kOk;
  });
}
int32_t AA_SYSV im_data(const Image* image, int32_t plane, uint8_t** data, int32_t* length) {
  if (!image || !data || !length) return invalid("AImage_getPlaneData");
  return with_plane(image, plane, [&](HardwareBuffer& b, const BufferLayout::Plane& p) {
    const BufferDescription& d = b.description;
    *data = b.pixels() + p.offset;
    if (d.format == kBufferYuv420) {
      // Only up to the last sample.
      *length = plane == 0 ? int32_t(p.row_stride * (d.height - 1) + d.width)
                           : int32_t(p.row_stride) * (int32_t(d.height) / 2 - 1) + int32_t(p.pixel_stride) * (int32_t(d.width) / 2 - 1) + 1;
    } else {
      *length = int32_t(p.row_stride * d.height);
    }
    return kOk;
  });
}

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

}  // namespace

void* image_reader_symbol(std::string_view name) {
  static const auto* all = new std::unordered_map<std::string_view, void*>{
      {"AImageReader_new", addr(&ir_new)},
      {"AImageReader_newWithUsage", addr(&ir_new_with_usage)},
      {"AImageReader_newWithDataSpace", addr(&ir_new_with_data_space)},
      {"AImageReader_delete", addr(&ir_delete)},
      {"AImageReader_getWindow", addr(&ir_window)},
      {"AImageReader_getWindowNativeHandle", addr(&ir_native_handle)},
      {"AImageReader_getWidth", addr(&ir_width)},
      {"AImageReader_getHeight", addr(&ir_height)},
      {"AImageReader_getFormat", addr(&ir_format)},
      {"AImageReader_getMaxImages", addr(&ir_max_images)},
      {"AImageReader_acquireNextImage", addr(&ir_acquire_next)},
      {"AImageReader_acquireNextImageAsync", addr(&ir_acquire_next_async)},
      {"AImageReader_acquireLatestImage", addr(&ir_acquire_latest)},
      {"AImageReader_acquireLatestImageAsync", addr(&ir_acquire_latest_async)},
      {"AImageReader_setImageListener", addr(&ir_set_listener)},
      {"AImageReader_setBufferRemovedListener", addr(&ir_set_removed_listener)},
      {"AImageReader_setUsage", addr(&ir_set_usage)},
      {"AImageReader_setMaxImages", addr(&ir_set_max_images)},
      {"AImageReader_setDefaultBufferSize", addr(&ir_set_default_size)},
      {"AImageReader_setDefaultBufferDataSpace", addr(&ir_set_default_space)},
      {"AImageReader_setDefaultAHardwareBufferFormat", addr(&ir_set_default_format)},
      {"AImage_delete", addr(&im_delete)},
      {"AImage_deleteAsync", addr(&im_delete_async)},
      {"AImage_getWidth", addr(&im_width)},
      {"AImage_getHeight", addr(&im_height)},
      {"AImage_getFormat", addr(&im_format)},
      {"AImage_getNumberOfPlanes", addr(&im_planes)},
      {"AImage_getTimestamp", addr(&im_timestamp)},
      {"AImage_getDataSpace", addr(&im_data_space)},
      {"AImage_getCropRect", addr(&im_crop)},
      {"AImage_getTransform", addr(&im_transform)},
      {"AImage_getHardwareBuffer", addr(&im_buffer)},
      {"AImage_getPlanePixelStride", addr(&im_pixel_stride)},
      {"AImage_getPlaneRowStride", addr(&im_row_stride)},
      {"AImage_getPlaneData", addr(&im_data)},
  };
  auto it = all->find(name);
  return it == all->end() ? nullptr : it->second;
}

}  // namespace aa::bridge
