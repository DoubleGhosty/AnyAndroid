#pragma once
// The queue of images behind AImageReader (native_image_reader.cpp) and android.media.ImageReader
// (framework_image_reader.cpp): what a BufferItemConsumer is to both on Android.
//
// EGL, Canvas and video give RGBA images (QueuedImage): one becomes a buffer of the reader's
// format when it is taken, so that those nobody takes cost nothing. As with a BufferQueue, a buffer comes back once its
// image is released: an application that keeps an EGLImage per buffer finds the same few again. ImageWriter has buffers
// of its own (LentBuffer): one of the reader's format is given as it is, and goes back to the writer.
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

// The formats of android.graphics.ImageFormat that no buffer has (libs/ui/include/ui/PublicFormat.h): the others have the
// value of their AHARDWAREBUFFER_FORMAT_*.
enum PublicFormat : uint32_t {
  kPublicJpeg = 0x100, kPublicDepthPointCloud = 0x101, kPublicDepth16 = 0x44363159, kPublicHeic = 0x48454946,
  kPublicHeicUltraHdr = 0x1006, kPublicJpegR = 0x1005, kPublicDepthJpeg = 0x69656963, kPublicRawDepth = 0x1002,
  kPublicRawDepth10 = 0x1003, kPublicRawPrivate = 0x24, kPublicRaw10 = 0x25, kPublicRaw12 = 0x26, kPublicRaw14 = 0x2C,
};
constexpr int32_t kDataSpaceJfif = 0x08C20000;
constexpr int32_t kBufferSlots = 64;  // BufferQueueDefs::NUM_BUFFER_SLOTS

uint32_t hal_format(uint32_t format);                         // mapPublicFormatToHalFormat
int32_t default_data_space(uint32_t format);                  // mapPublicFormatToHalDataspace
uint32_t public_format(uint32_t hal, int32_t data_space);     // mapHalFormatDataspaceToPublicFormat, 0: none

// An image taken from the queue: a BufferItem.
struct TakenImage {
  std::shared_ptr<HardwareBuffer> buffer;  // null once released
  std::shared_ptr<LentBuffer> lent;        // whose it is, null for one of the queue's
  int32_t width = 0, height = 0;           // of the crop when there is one
  int64_t timestamp = 0;
  int32_t data_space = 0, transform = 0, scaling_mode = 0;
  CropRect crop;
};

enum class Taken { kImage, kNothing, kTooMany, kFailed };

struct ImageQueue : ImageConsumer {
  ImageQueue(int32_t w, int32_t h, uint32_t hal_, uint64_t u, int32_t max, int32_t data_space)
      : width(w), height(h), hal(hal_), usage(u), max_images(max), space(data_space) {}

  // --- The producers' side ---
  bool default_size(int32_t& w, int32_t& h) override;
  int32_t window_format() override;
  std::function<void(rt::Runtime&)> queue_image(QueuedImage image) override;
  bool has_room(int64_t nanos) override;
  QueueDefaults defaults() override { return {hal, space, usage, max_images}; }
  // A PRIVATE reader takes them all.
  bool takes_buffer(uint32_t format) override { return format == hal || hal == kBufferImplementationDefined; }

  // --- The application's side, with the lock ---
  Taken take(TakenImage& image);
  // Once for each image taken: its buffer comes back to the queue, or leaves it (detachBuffer).
  void release(TakenImage& image);
  void detach(TakenImage& image);
  void discard_free();
  // No image more, in either direction: the producers are told at their next one. Without the lock.
  void abandon();

  // With the lock: an image was queued, that replaces none (onFrameAvailable). What it returns is queue_image's.
  virtual std::function<void(rt::Runtime&)> available() = 0;
  // With the lock: a buffer is no longer one of the queue's.
  virtual void removed(std::shared_ptr<HardwareBuffer>) {}

  std::mutex lock;
  bool open = true;
  int32_t width, height;
  uint32_t hal;
  uint64_t usage;
  int32_t max_images, space;
  int32_t taken_count = 0;

 private:
  size_t room() const;
  std::shared_ptr<HardwareBuffer> take_buffer(uint32_t w, uint32_t h);

  std::condition_variable changed_;
  std::deque<QueuedImage> queue_;
  std::vector<std::shared_ptr<HardwareBuffer>> free_;  // the first given back first
};

// The buffer of an image of android.media.ImageReader (Image.getNativeContext), null when it is none.
std::shared_ptr<HardwareBuffer> reader_image_buffer(int64_t image);

}  // namespace aa::bridge
