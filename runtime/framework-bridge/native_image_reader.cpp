// AImageReader and AImage (libmediandk): a window whose images native code takes one by one, as shared buffers or planes
// of bytes. After frameworks/av/media/ndk/{NdkImageReader,NdkImage}.cpp and libs/ui/PublicFormat.cpp at
// android-17.0.0_r1.
//
// The producers here (EGL, Canvas, video) all give RGBA images (QueuedImage): one becomes a buffer of the reader's
// format when it is taken, so that those nobody takes cost nothing. As with a BufferQueue, a buffer comes back once its
// image is deleted: an application that keeps an EGLImage per buffer finds the same few again.
//
// Not done: what only a camera or an encoder gives (JPEG, HEIC, RAW, depth), P010; the usage bits of the producer; a
// window sent to another process (AImageReader_getWindowNativeHandle, which new devices refuse too).
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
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
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

constexpr const char* kTag = "NdkImageReader";
// media_status_t (NdkMediaError.h).
constexpr int32_t kOk = 0, kErrorUnknown = -10000, kErrorUnsupported = -10002, kErrorInvalidObject = -10003, kErrorInvalidParameter = -10004,
                  kNoBufferAvailable = -30001, kMaxImagesAcquired = -30002, kCannotLockImage = -30003;
// AIMAGE_FORMAT_*, PublicFormat, for those that are not an AHARDWAREBUFFER_FORMAT_* of the same value.
constexpr uint32_t kJpeg = 0x100, kDepthPointCloud = 0x101, kDepth16 = 0x44363159, kHeic = 0x48454946, kHeicUltraHdr = 0x1006,
                   kJpegR = 0x1005, kDepthJpeg = 0x69656963, kRawDepth = 0x1002, kRawDepth10 = 0x1003, kRawPrivate = 0x24, kRaw10 = 0x25,
                   kRaw12 = 0x26, kRaw14 = 0x2C;
// android_dataspace.
constexpr int32_t kSpaceArbitrary = 1, kSpaceDepth = 0x1000, kSpaceDynamicDepth = 0x1002, kSpaceHeif = 0x1004, kSpaceJpegR = 0x1005,
                  kSpaceHeifUltraHdr = 0x1006, kSpaceJfif = 0x08C20000;
constexpr uint64_t kCpuRead = 3;       // AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN
constexpr int32_t kBufferSlots = 64;  // BufferQueueDefs::NUM_BUFFER_SLOTS

uint32_t hal_format(uint32_t format) {  // mapPublicFormatToHalFormat
  switch (format) {
    case kJpeg: case kDepthPointCloud: case kDepthJpeg: case kHeic: case kHeicUltraHdr: case kJpegR: return kBufferBlob;
    case kDepth16: return kBufferY16;
    case kRawDepth: return kBufferRaw16;
    case kRawDepth10: return kRaw10;
    default: return format;
  }
}
int32_t default_space(uint32_t format) {  // mapPublicFormatToHalDataspace
  switch (format) {
    case kJpeg: case kBufferYuv420: case kBufferNv21: case kBufferYv12: return kSpaceJfif;
    case kDepthPointCloud: case kDepth16: case kRawDepth: case kRawDepth10: return kSpaceDepth;
    case kBufferRaw16: case kRawPrivate: case kRaw10: case kRaw12: return kSpaceArbitrary;
    case kDepthJpeg: return kSpaceDynamicDepth;
    case kHeic: return kSpaceHeif;
    case kHeicUltraHdr: return kSpaceHeifUltraHdr;
    case kJpegR: return kSpaceJpegR;
    default: return 0;
  }
}
uint32_t public_format(uint32_t hal, int32_t space) {  // mapHalFormatDataspaceToPublicFormat
  switch (hal) {
    case kRaw10: return space == kSpaceDepth ? kRawDepth10 : kRaw10;
    case kBufferRaw16: return space == kSpaceDepth ? kRawDepth : kBufferRaw16;
    case kBufferY16: return space == kSpaceDepth ? kDepth16 : 0;
    case kBufferBlob:
      switch (space) {
        case kSpaceDepth: return kDepthPointCloud;
        case kSpaceJfif: return kJpeg;
        case kSpaceHeif: return kHeic;
        case kSpaceHeifUltraHdr: return kHeicUltraHdr;
        case kSpaceDynamicDepth: return kDepthJpeg;
        case kSpaceJpegR: return kJpegR;
        default: return 0;
      }
    default: return hal;
  }
}

int32_t planes_of(uint32_t format) {  // AImageReader::getNumPlanesForFormat
  switch (format) {
    case kBufferYuv420: case kBufferP010: return 3;
    case kBufferRgba8888: case kBufferRgbx8888: case kBufferRgb888: case kBufferRgb565: case kBufferRgbaF16: case kJpeg: case kBufferRaw16:
    case kRawDepth: case kRawPrivate: case kRaw10: case kRaw12: case kRaw14: case kDepth16: case kDepthPointCloud: case kBufferY8:
    case kHeic: case kDepthJpeg: case kRawDepth10: return 1;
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
struct Image {
  std::shared_ptr<Reader> reader;
  std::shared_ptr<HardwareBuffer> buffer;  // null once closed
  int32_t format = 0, planes = 0, width = 0, height = 0;
  int64_t timestamp = 0;
  int32_t data_space = 0, transform = 0;
  bool locked = false;
};

// AImageReader.
struct Reader final : ImageConsumer, std::enable_shared_from_this<Reader> {
  Reader(int32_t w, int32_t h, uint32_t f, uint64_t u, int32_t max)
      : width(w), height(h), format(f), hal(hal_format(f)), usage(u), max_images(max), planes(planes_of(f)), space(default_space(f)) {}

  // --- The producers' side ---

  bool default_size(int32_t& w, int32_t& h) override {
    std::lock_guard<std::mutex> guard(lock);
    w = width, h = height;
    return open;
  }
  int32_t window_format() override {
    return hal == kBufferRgbx8888 || hal == kBufferRgb565 ? int32_t(hal) : int32_t(kBufferRgba8888);
  }

  std::function<void(rt::Runtime&)> queue_image(QueuedImage image) override {
    std::lock_guard<std::mutex> guard(lock);
    if (!open || !image.pixels || image.width <= 0 || image.height <= 0) return nullptr;
    // A producer that does not wait for room sees its last image replaced: nobody is told (onFrameReplaced).
    if (queue.size() >= room() && queue.back().droppable) {
      queue.back() = std::move(image);
      return nullptr;
    }
    queue.push_back(std::move(image));
    if (listener.available) callbacks->post([call = listener, this] { call.available(call.context, this); });
    return nullptr;
  }

  bool has_room(int64_t nanos) override {
    std::unique_lock<std::mutex> guard(lock);
    return taken.wait_for(guard, std::chrono::nanoseconds(nanos), [&] { return !open || queue.size() < room(); });
  }

  // --- The application's side, with the lock ---

  size_t room() const { return size_t(std::max(max_images, 2)); }

  int32_t acquire(Image** out) {
    *out = nullptr;
    if (int32_t(images.size()) >= max_images) {
      log::warn(kTag, "Unable to acquire a lockedBuffer, very likely client tries to lock more than maxImages buffers");
      return kMaxImagesAcquired;
    }
    if (queue.empty()) return kNoBufferAvailable;
    const QueuedImage from = std::move(queue.front());
    queue.pop_front();
    taken.notify_all();
    auto buffer = take_buffer(uint32_t(from.width), uint32_t(from.height));
    if (!buffer) return kErrorUnknown;
    const bool yuv = buffer->layout.yuv;
    {
      std::lock_guard<std::mutex> copying(buffer->copying);
      if (from.pixels->data.size() < size_t(from.width) * size_t(from.height) || !set_buffer_rgba(*buffer, from.pixels->data.data(), true)) {
        log::error(kTag, "[AnyAndroid] image RGBA sans conversion vers le format " + std::to_string(hal));
        give_back(buffer);
        return kErrorUnknown;
      }
    }
    auto image = std::make_unique<Image>();
    image->reader = shared_from_this();
    image->format = int32_t(buffer->description.format), image->planes = planes;
    image->width = from.width, image->height = from.height;
    image->timestamp = from.timestamp, image->transform = int32_t(from.transform);
    image->data_space = yuv ? kSpaceJfif : from.data_space ? from.data_space : space;  // what the pixels were written as
    buffer->data_space = image->data_space;
    image->buffer = std::move(buffer);
    images.push_back(image.get());
    *out = image.release();
    return kOk;
  }

  // One of the reader's buffers nobody has: the one given back first, or a new one.
  std::shared_ptr<HardwareBuffer> take_buffer(uint32_t w, uint32_t h) {
    // A PRIVATE reader gets what its producer makes: RGBA pictures.
    BufferDescription d{w, h, 1, hal == kBufferImplementationDefined ? uint32_t(kBufferRgba8888) : hal, usage, 0, 0, 0};
    for (size_t i = 0; i < free.size();) {
      const BufferDescription& had = free[i]->description;
      if (had.width == w && had.height == h && had.format == d.format && had.usage == d.usage) {
        auto buffer = std::move(free[i]);
        free.erase(free.begin() + ptrdiff_t(i));
        return buffer;
      }
      remove_buffer(std::move(free[i]));  // of another size or format: the queue frees its slot
      free.erase(free.begin() + ptrdiff_t(i));
    }
    HardwareBuffer* b = nullptr;
    if (allocate_buffer(d, &b) != 0) return nullptr;
    auto buffer = hold_buffer(b);
    release_buffer(b);
    return buffer;
  }
  void give_back(std::shared_ptr<HardwareBuffer> buffer) { free.push_back(std::move(buffer)); }
  void remove_buffer(std::shared_ptr<HardwareBuffer> buffer) {
    if (!removed_listener.removed) return;
    callbacks->post([call = removed_listener, this, buffer = std::move(buffer)] { call.removed(call.context, this, buffer.get()); });
  }

  // AImage::close.
  void release(Image& image) {
    if (!image.buffer) return;
    if (open) give_back(std::move(image.buffer));
    image.buffer = nullptr;
    image.locked = false;
    images.erase(std::remove(images.begin(), images.end(), &image), images.end());
  }

  void close() {
    void* its_window = nullptr;
    {
      std::lock_guard<std::mutex> guard(lock);
      if (!open) return;
      open = false;
      listener = {};
      removed_listener = {};
      its_window = std::exchange(window, nullptr);
    }
    taken.notify_all();
    callbacks->stop();
    {
      std::lock_guard<std::mutex> guard(lock);
      while (!images.empty()) release(*images.back());  // the application still deletes the AImage
      queue.clear();
      free.clear();
    }
    release_native_window(its_window);
  }

  std::mutex lock;
  std::condition_variable taken;
  bool open = true;
  int32_t width, height;
  uint32_t format, hal;
  uint64_t usage;
  int32_t max_images, planes, space;
  void* window = nullptr;  // one reference
  std::deque<QueuedImage> queue;
  std::vector<Image*> images;                          // acquired
  std::vector<std::shared_ptr<HardwareBuffer>> free;  // the first given back first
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
    r->release(*last);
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
  if (max_images < int32_t(r->images.size())) return invalid("AImageReader_setMaxImages");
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
    image->reader->release(*image);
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
