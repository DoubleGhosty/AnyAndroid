// See image_queue.h. After BufferItemConsumer and BufferQueueConsumer (libs/gui) and PublicFormat.cpp (libs/ui) of
// android-17.0.0_r1.
#include "framework-bridge/image_queue.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include "common/log.h"

namespace aa::bridge {

namespace {
// android_dataspace.
constexpr int32_t kSpaceArbitrary = 1, kSpaceDepth = 0x1000, kSpaceDynamicDepth = 0x1002, kSpaceHeif = 0x1004, kSpaceJpegR = 0x1005,
                  kSpaceHeifUltraHdr = 0x1006;
}  // namespace

uint32_t hal_format(uint32_t format) {
  switch (format) {
    case kPublicJpeg: case kPublicDepthPointCloud: case kPublicDepthJpeg: case kPublicHeic: case kPublicHeicUltraHdr:
    case kPublicJpegR: return kBufferBlob;
    case kPublicDepth16: return kBufferY16;
    case kPublicRawDepth: return kBufferRaw16;
    case kPublicRawDepth10: return kPublicRaw10;
    default: return format;
  }
}

int32_t default_data_space(uint32_t format) {
  switch (format) {
    case kPublicJpeg: case kBufferYuv420: case kBufferNv21: case kBufferYv12: return kDataSpaceJfif;
    case kPublicDepthPointCloud: case kPublicDepth16: case kPublicRawDepth: case kPublicRawDepth10: return kSpaceDepth;
    case kBufferRaw16: case kPublicRawPrivate: case kPublicRaw10: case kPublicRaw12: return kSpaceArbitrary;
    case kPublicDepthJpeg: return kSpaceDynamicDepth;
    case kPublicHeic: return kSpaceHeif;
    case kPublicHeicUltraHdr: return kSpaceHeifUltraHdr;
    case kPublicJpegR: return kSpaceJpegR;
    default: return 0;
  }
}

uint32_t public_format(uint32_t hal, int32_t data_space) {
  switch (hal) {
    case kPublicRaw10: return data_space == kSpaceDepth ? kPublicRawDepth10 : kPublicRaw10;
    case kBufferRaw16: return data_space == kSpaceDepth ? uint32_t(kPublicRawDepth) : uint32_t(kBufferRaw16);
    case kBufferY16: return data_space == kSpaceDepth ? uint32_t(kPublicDepth16) : 0;
    case kBufferBlob:
      switch (data_space) {
        case kSpaceDepth: return kPublicDepthPointCloud;
        case kDataSpaceJfif: return kPublicJpeg;
        case kSpaceHeif: return kPublicHeic;
        case kSpaceHeifUltraHdr: return kPublicHeicUltraHdr;
        case kSpaceDynamicDepth: return kPublicDepthJpeg;
        case kSpaceJpegR: return kPublicJpegR;
        default: return 0;
      }
    default: return hal;
  }
}

bool ImageQueue::default_size(int32_t& w, int32_t& h) {
  std::lock_guard<std::mutex> guard(lock);
  w = width, h = height;
  return open;
}

int32_t ImageQueue::window_format() {
  return hal == kBufferRgbx8888 || hal == kBufferRgb565 ? int32_t(hal) : int32_t(kBufferRgba8888);
}

size_t ImageQueue::room() const { return size_t(std::max(max_images, 2)); }

std::function<void(rt::Runtime&)> ImageQueue::queue_image(QueuedImage image) {
  std::lock_guard<std::mutex> guard(lock);
  if (!open || (!image.pixels && !image.lent) || image.width <= 0 || image.height <= 0) return nullptr;
  // A producer that does not wait for room sees its last image replaced: nobody is told (onFrameReplaced).
  if (queue_.size() >= room() && queue_.back().droppable) {
    queue_.back() = std::move(image);
    return nullptr;
  }
  queue_.push_back(std::move(image));
  return available();
}

bool ImageQueue::has_room(int64_t nanos) {
  std::unique_lock<std::mutex> guard(lock);
  return changed_.wait_for(guard, std::chrono::nanoseconds(nanos), [&] { return !open || queue_.size() < room(); });
}

Taken ImageQueue::take(TakenImage& image) {
  if (taken_count >= max_images) return Taken::kTooMany;
  if (queue_.empty()) return Taken::kNothing;
  QueuedImage from = std::move(queue_.front());
  queue_.pop_front();
  changed_.notify_all();
  image.width = from.width, image.height = from.height;
  image.timestamp = from.timestamp, image.transform = int32_t(from.transform), image.scaling_mode = from.scaling_mode;
  if (!from.pixels) {
    if (!from.lent->buffer) return Taken::kFailed;
    image.crop = from.crop;
    if (!image.crop.empty()) image.width = image.crop.right - image.crop.left, image.height = image.crop.bottom - image.crop.top;
    image.data_space = from.data_space ? from.data_space : space;
    image.buffer = from.lent->buffer;
    image.lent = std::move(from.lent);
    ++taken_count;
    return Taken::kImage;
  }
  auto buffer = take_buffer(uint32_t(from.width), uint32_t(from.height));
  if (!buffer) return Taken::kFailed;
  {
    std::lock_guard<std::mutex> copying(buffer->copying);
    if (from.pixels->data.size() < size_t(from.width) * size_t(from.height) || !set_buffer_rgba(*buffer, from.pixels->data.data(), true)) {
      log::error("ImageReader", "[AnyAndroid] image RGBA sans conversion vers le format " + std::to_string(hal));
      free_.push_back(std::move(buffer));
      return Taken::kFailed;
    }
  }
  image.data_space = buffer->layout.yuv ? kDataSpaceJfif : from.data_space ? from.data_space : space;  // what the pixels were written as
  buffer->data_space = image.data_space;
  image.buffer = std::move(buffer);
  ++taken_count;
  return Taken::kImage;
}

// One of the queue's buffers nobody has: the one given back first, or a new one.
std::shared_ptr<HardwareBuffer> ImageQueue::take_buffer(uint32_t w, uint32_t h) {
  // A PRIVATE reader gets what its producer makes: RGBA pictures.
  const BufferDescription d{w, h, 1, hal == kBufferImplementationDefined ? uint32_t(kBufferRgba8888) : hal, usage, 0, 0, 0};
  while (!free_.empty()) {
    auto buffer = std::move(free_.front());
    free_.erase(free_.begin());
    const BufferDescription& had = buffer->description;
    if (had.width == w && had.height == h && had.format == d.format && had.usage == d.usage) return buffer;
    removed(std::move(buffer));  // of another size or format: the queue frees its slot
  }
  HardwareBuffer* b = nullptr;
  if (allocate_buffer(d, &b) != 0) return nullptr;
  auto buffer = hold_buffer(b);
  release_buffer(b);
  return buffer;
}

void ImageQueue::release(TakenImage& image) {
  if (!image.buffer) return;
  if (open && !image.lent) free_.push_back(std::move(image.buffer));
  image.buffer = nullptr;
  image.lent = nullptr;
  --taken_count;
}

void ImageQueue::detach(TakenImage& image) {
  if (!image.buffer) return;
  if (image.lent) image.lent->buffer = nullptr;  // its producer has a free place, without a buffer
  image.lent = nullptr;
  removed(std::move(image.buffer));
  image.buffer = nullptr;
  --taken_count;
}

void ImageQueue::discard_free() {
  for (auto& buffer : std::exchange(free_, {})) removed(std::move(buffer));
}

void ImageQueue::abandon() {
  {
    std::lock_guard<std::mutex> guard(lock);
    open = false;
    queue_.clear();
    free_.clear();
  }
  changed_.notify_all();
}

}  // namespace aa::bridge
