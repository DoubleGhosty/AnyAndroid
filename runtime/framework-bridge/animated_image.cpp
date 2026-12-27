// See animated_image.h.
#include "framework-bridge/animated_image.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "include/android/SkAnimatedImage.h"
#include "include/codec/SkAndroidCodec.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPicture.h"
#include "include/core/SkSamplingOptions.h"

namespace aa::bridge {

static_assert(SkAnimatedImage::kFinished == AnimatedImage::kFinished);

namespace {
constexpr int64_t kNanosPerMilli = 1000000;
}

std::unique_ptr<AnimatedImage> AnimatedImage::make(EncodedImage& image, int32_t width, int32_t height,
                                                   const SkIRect& crop, sk_sp<SkPicture> post_process,
                                                   sk_sp<SkColorSpace> color_space, bool extended) {
  // SkAnimatedImage allocates up to the whole canvas: what no bitmap may take is refused first.
  const EncodedImage::Size whole = image.size();
  if (int64_t(whole.width) * whole.height > INT32_MAX / (extended ? 8 : 4)) return nullptr;
  if (width <= 0 || height <= 0 || !SkIRect::MakeWH(width, height).contains(crop)) return nullptr;
  const bool gif = image.format() == EncodedImage::Format::kGif;
  // One bitmap to decode, one more to restore, and the two pictures HWUI keeps (nCreate).
  size_t copies = 3;
  EncodedImage::Frame frame;
  for (int32_t i = 0; gif && copies == 3 && i < image.frame_count(); ++i) {
    if (image.frame(i, frame) && frame.disposal == EncodedImage::Disposal::kRestorePrevious) copies = 4;
  }
  std::unique_ptr<SkAndroidCodec> codec = image.take_codec();
  SkImageInfo info = codec->getInfo().makeWH(width, height).makeColorSpace(std::move(color_space));
  if (extended) info = info.makeColorType(kRGBA_F16_SkColorType);
  const size_t bytes = info.computeMinByteSize() * copies + (post_process ? post_process->approximateBytesUsed() : 0) +
                       sizeof(SkAnimatedImage*) + sizeof(AnimatedImage);
  sk_sp<SkAnimatedImage> animated = SkAnimatedImage::Make(std::move(codec), info, crop, std::move(post_process));
  if (!animated) return nullptr;
  return std::unique_ptr<AnimatedImage>(new AnimatedImage(std::move(animated), bytes, gif));
}

AnimatedImage::AnimatedImage(sk_sp<SkAnimatedImage> image, size_t bytes, bool gif)
    : image_(std::move(image)), bytes_(bytes), gif_(gif), bounds_(image_->getBounds()) {
  next_due_ = adjusted(image_->currentFrameDuration()) * kNanosPerMilli;
}
AnimatedImage::~AnimatedImage() = default;

// "Match Chrome & Firefox behavior that gifs with a duration <= 10ms is bumped to 100ms".
int32_t AnimatedImage::adjusted(int32_t duration_ms) const {
  if (duration_ms == kFinished) return duration_ms;
  return gif_ && duration_ms <= 10 ? 100 : duration_ms;
}

bool AnimatedImage::start() {
  std::lock_guard<std::mutex> guard(lock_);
  if (running_) return false;
  starting_ = running_ = true;
  if (frame_rate_) frame_rate_(1000.0f / float(adjusted(image_->currentFrameDuration())));
  return true;
}

bool AnimatedImage::stop() {
  std::lock_guard<std::mutex> guard(lock_);
  const bool was_running = std::exchange(running_, false);
  if (frame_rate_) frame_rate_(0.0f);
  return was_running;
}

bool AnimatedImage::running() const {
  std::lock_guard<std::mutex> guard(lock_);
  return running_;
}
int32_t AnimatedImage::repetition_count() const {
  std::lock_guard<std::mutex> guard(lock_);
  return image_->getRepetitionCount();
}
void AnimatedImage::set_repetition_count(int32_t count) {
  std::lock_guard<std::mutex> guard(lock_);
  image_->setRepetitionCount(count);
}
int32_t AnimatedImage::alpha() const {
  std::lock_guard<std::mutex> guard(lock_);
  return alpha_;
}
void AnimatedImage::set_alpha(int32_t alpha) {
  std::lock_guard<std::mutex> guard(lock_);
  alpha_ = alpha;
}
void AnimatedImage::set_color_filter(sk_sp<SkColorFilter> filter) {
  std::lock_guard<std::mutex> guard(lock_);
  filter_ = std::move(filter);
}
void AnimatedImage::set_mirrored(bool mirrored) {
  std::lock_guard<std::mutex> guard(lock_);
  mirrored_ = mirrored;
}
void AnimatedImage::set_bounds(const SkRect& bounds) {
  std::lock_guard<std::mutex> guard(lock_);
  bounds_ = bounds;
}
bool AnimatedImage::filter_bitmap() const {
  std::lock_guard<std::mutex> guard(lock_);
  return image_->getFilterMode() == SkFilterMode::kLinear;
}
bool AnimatedImage::set_filter_bitmap(bool filter) {
  std::lock_guard<std::mutex> guard(lock_);
  const SkFilterMode mode = filter ? SkFilterMode::kLinear : SkFilterMode::kNearest;
  if (image_->getFilterMode() == mode) return false;
  image_->setFilterMode(mode);
  return true;
}
void AnimatedImage::set_frame_rate_listener(std::function<void(float)> listener) {
  std::lock_guard<std::mutex> guard(lock_);
  frame_rate_ = std::move(listener);
}

void AnimatedImage::prepare(SkCanvas* canvas) const {
  const SkRect own = image_->getBounds();
  SkMatrix matrix;
  matrix.preTranslate(bounds_.left(), bounds_.top());
  matrix.preScale(bounds_.width() / own.width(), bounds_.height() / own.height());
  if (mirrored_) {
    matrix.preTranslate(own.width(), 0);
    matrix.preScale(-1, 1);
  }
  canvas->concat(matrix);
  if (alpha_ != SK_AlphaOPAQUE || filter_) {
    SkPaint paint;
    paint.setAlpha(U8CPU(alpha_));
    paint.setColorFilter(filter_);
    SkMatrix inverse;
    (void)matrix.invert(&inverse);
    SkRect layer = bounds_;
    inverse.mapRect(&layer);
    canvas->saveLayer(layer, &paint);
  }
}

void AnimatedImage::draw_still(SkCanvas* canvas) {
  std::lock_guard<std::mutex> guard(lock_);
  SkAutoCanvasRestore restore(canvas, true);
  prepare(canvas);
  canvas->drawDrawable(image_.get());
}

int64_t AnimatedImage::draw(SkCanvas* canvas, int64_t now) {
  std::lock_guard<std::mutex> guard(lock_);
  SkAutoCanvasRestore restore(canvas, true);
  prepare(canvas);
  if (!running_) {
    canvas->drawDrawable(image_.get());
    return 0;
  }
  if (std::exchange(starting_, false)) {
    image_->reset();
    last_wall_time_ = 0;
    next_due_ = adjusted(image_->currentFrameDuration()) * kNanosPerMilli;
  }
  bool update = false;
  if (last_wall_time_ == 0) {
    time_ = now;
    next_due_ += now;
  } else {
    time_ += now - last_wall_time_;
    update = time_ >= next_due_;
  }
  last_wall_time_ = now;
  int32_t duration = 0;
  if (update) duration = adjusted(image_->decodeNextFrame());
  canvas->drawDrawable(image_.get());
  if (update) {
    if (duration == kFinished) {
      running_ = false;
      return kFinished;
    }
    const int64_t due = next_due_;
    next_due_ += duration * kNanosPerMilli;
    // Not drawn for a while: this image is shown for its whole duration, instead of catching up.
    if (time_ >= next_due_) time_ = due;
  }
  // drawStaging gives 0 for less than a millisecond, or for an image without duration (WebP), which
  // Java takes for a stopped animation. On a device windows are drawn by the render thread, which
  // then asks for another drawing at once; here it is Java that has to.
  return std::max<int64_t>((next_due_ - time_) / kNanosPerMilli, 1);
}

// --- GIFMovie ----------------------------------------------------------------------------------

std::unique_ptr<GifMovie> GifMovie::open(std::vector<uint8_t> data) {
  auto starts = [&](const char* stamp) { return data.size() >= 6 && std::memcmp(data.data(), stamp, 6) == 0; };
  if (!starts("GIFVER") && !starts("GIF87a") && !starts("GIF89a")) return nullptr;
  std::unique_ptr<GifMovie> movie(new GifMovie);
  movie->data_ = std::move(data);
  if (!movie->parse()) {  // DGifSlurp fails: fGIF is null, Movie::ensureInfo gives zeros
    movie->images_.clear();
    movie->width_ = movie->height_ = 0;
    movie->duration_ = 0;
  }
  return movie;
}

// DGifOpen and DGifSlurp.
bool GifMovie::parse() {
  const std::vector<uint8_t>& d = data_;
  auto word = [&](size_t at) { return int32_t(d[at] | (d[at + 1] << 8)); };
  if (d.size() < 13) return false;
  width_ = word(6), height_ = word(8);
  if (d[10] & 0x80) palette_size_ = size_t(3) << ((d[10] & 7) + 1);
  size_t at = 13 + palette_size_;
  if (at > d.size()) return false;
  if (d[11] < palette_size_ / 3) {
    const uint8_t* c = &d[13 + size_t(d[11]) * 3];
    background_ = 0xFF000000u | uint32_t(c[2]) << 16 | uint32_t(c[1]) << 8 | c[0];
  }
  // Sub-blocks from `at` to the empty one, included; false when the file ends before.
  auto skip_blocks = [&] {
    while (at < d.size() && d[at] != 0) at += size_t(d[at]) + 1;
    return at++ < d.size();
  };
  std::vector<uint32_t> pixels;
  Image next;  // what the extensions before an image say of it
  bool timed = false;
  for (;;) {
    if (at >= d.size()) return false;
    const uint8_t record = d[at++];
    if (record == 0x3B) return !images_.empty();
    if (record == 0x21) {
      if (at + 1 >= d.size()) return false;
      const bool graphics = d[at++] == 0xF9;
      const size_t block = at;
      if (!skip_blocks()) return false;
      const uint8_t length = d[block];
      // savedimage_duration reads the first graphics extension, the others the last of 4 bytes.
      if (graphics && length >= 3 && !std::exchange(timed, true)) next.duration = uint32_t(word(block + 2)) * 10;
      if (graphics && length == 4) {
        next.transparent = d[block + 1] & 1;
        if (next.transparent) next.transparent_index = d[block + 4];
        next.disposal = (d[block + 1] >> 2) & 7;
      }
      continue;
    }
    if (record != 0x2C || at + 9 > d.size()) return false;
    Image image = std::exchange(next, Image{});
    timed = false;
    image.left = word(at), image.top = word(at + 2), image.width = word(at + 4), image.height = word(at + 6);
    image.flags = d[at + 8];
    at += 9;
    if (image.width == 0 || image.height == 0) return false;
    image.palette = at;
    if (image.flags & 0x80) image.palette_size = size_t(3) << ((image.flags & 7) + 1);
    at += image.palette_size;
    image.pixels = at++;
    if (at > d.size() || !skip_blocks()) return false;
    image.pixels_size = at - image.pixels;
    // A code has at least 3 bits and gives at most 4096 pixels: fewer bytes cannot fill the image,
    // which giflib refuses at the end of the data, and is refused here before any allocation.
    if (int64_t(image.width) * image.height > int64_t(image.pixels_size) * 8 / 3 * 4096) return false;
    if (!decode(image, pixels)) return false;
    duration_ += image.duration;
    images_.push_back(image);
  }
}

// The pixels of one image alone, RGBA bytes, transparent where it leaves the canvas as it is: the
// image is given to the decoder as a file of its own.
bool GifMovie::decode(const Image& image, std::vector<uint32_t>& rgba) const {
  std::vector<uint8_t> file(data_.begin(), data_.begin() + 6);
  const uint8_t size[] = {uint8_t(image.width), uint8_t(image.width >> 8), uint8_t(image.height), uint8_t(image.height >> 8)};
  file.insert(file.end(), size, size + 4);
  file.insert(file.end(), {uint8_t(palette_size_ ? data_[10] & 0x87 : 0), 0, 0});
  if (!image.palette_size) {
    file.insert(file.end(), data_.begin() + 13, data_.begin() + std::ptrdiff_t(13 + palette_size_));
  } else {
    file[10] = 0;
  }
  if (image.transparent) file.insert(file.end(), {0x21, 0xF9, 4, 1, 0, 0, image.transparent_index, 0});
  file.insert(file.end(), {0x2C, 0, 0, 0, 0});
  file.insert(file.end(), size, size + 4);
  file.push_back(image.flags);
  file.insert(file.end(), data_.begin() + std::ptrdiff_t(image.palette),
              data_.begin() + std::ptrdiff_t(image.palette + image.palette_size));
  file.insert(file.end(), data_.begin() + std::ptrdiff_t(image.pixels),
              data_.begin() + std::ptrdiff_t(image.pixels + image.pixels_size));
  file.push_back(0x3B);
  std::unique_ptr<EncodedImage> alone = EncodedImage::open(file.data(), file.size());
  if (!alone || int64_t(image.width) * image.height > INT32_MAX / 4) return false;
  rgba.resize(size_t(image.width) * size_t(image.height));
  return alone->decode(0, {image.width, image.height}, EncodedImage::Alpha::kUnpremultiplied, rgba.data(),
                       size_t(image.width) * 4) == CodecResult::kSuccess;
}

bool GifMovie::set_time(uint32_t ms) {
  ms = std::min(ms, duration_);
  if (ms == time_) return false;
  time_ = ms;
  if (images_.empty()) return false;
  bool changed = true;
  current_ = int32_t(images_.size()) - 1;
  uint32_t end = 0;
  for (size_t i = 0; i < images_.size(); ++i) {
    end += images_[i].duration;
    if (end >= ms) {
      current_ = int32_t(i);
      changed = drawn_ != current_;
      break;
    }
  }
  stale_ |= changed;
  return changed;
}

const SkBitmap& GifMovie::bitmap() {
  if (time_ == kUninitialized) set_time(0);
  if (stale_ && !draw_until(current_)) bitmap_.reset();
  stale_ = false;
  return bitmap_;
}

// blitNormal, on the pixels of an image that are not transparent and fall on the canvas.
void GifMovie::draw_image(const Image& image) {
  // "bad colortable setup": without any palette, nothing.
  std::vector<uint32_t> rgba;
  if ((!image.palette_size && !palette_size_) || !decode(image, rgba)) return;
  const int32_t rows = std::min(image.height, height_ - image.top), columns = std::min(image.width, width_ - image.left);
  for (int32_t y = 0; y < rows; ++y) {
    const uint32_t* from = rgba.data() + size_t(y) * size_t(image.width);
    for (int32_t x = 0; x < columns; ++x) {
      if (from[x] >> 24) *bitmap_.getAddr32(image.left + x, image.top + y) = from[x];
    }
  }
}

// disposeFrameIfNeeded: what `current` leaves, unless `next` hides it.
void GifMovie::dispose(const Image& current, const Image& next) {
  const bool covered = next.left <= current.left && current.left + current.width <= next.left + next.width &&
                       next.top <= current.top && current.top + current.height <= next.top + next.height;
  if (next.transparent || !covered) {
    if (current.disposal == 2) {
      // fillRect is a memset: every byte takes the low one of the colour (a SkColor), its blue.
      const uint32_t byte = (painting_ >> 16) & 0xFF;
      const int32_t right = std::min(current.left + current.width, width_);
      for (int32_t y = current.top; y < std::min(current.top + current.height, height_); ++y) {
        for (int32_t x = current.left; x < right; ++x) *bitmap_.getAddr32(x, y) = byte * 0x01010101u;
      }
    } else if (current.disposal == 3) {
      bitmap_.swap(backup_);
    }
  }
  if (next.disposal == 3) std::memcpy(backup_.getPixels(), bitmap_.getPixels(), bitmap_.computeByteSize());
}

// GIFMovie::onGetBitmap.
bool GifMovie::draw_until(int32_t last) {
  if (images_.empty() || width_ <= 0 || height_ <= 0) return false;
  if (drawn_ >= 0 && drawn_ == last) return true;
  int32_t first = drawn_ + 1;
  if (drawn_ < 0 || !bitmap_.readyToDraw()) {
    first = 0;
    if (int64_t(width_) * height_ > INT32_MAX / 4) return false;
    const SkImageInfo info = SkImageInfo::Make(width_, height_, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    if (!bitmap_.tryAllocPixels(info) || !backup_.tryAllocPixels(info)) return false;
  } else if (first > last) {
    first = 0;  // played again
  }
  last = std::max(last, 0);
  for (int32_t i = first; i <= last; ++i) {
    const Image& image = images_[size_t(i)];
    if (i == 0) {
      painting_ = !image.transparent && palette_size_ ? background_ : 0;
      for (SkBitmap* b : {&bitmap_, &backup_}) {
        std::fill_n(b->getAddr32(0, 0), size_t(width_) * size_t(height_), painting_);
      }
    } else {
      dispose(images_[size_t(i) - 1], image);
    }
    // One that is about to be cleared is only drawn when it is the one to show.
    if (i == last || (image.disposal != 2 && image.disposal != 3)) draw_image(image);
  }
  drawn_ = last;
  return true;
}

}  // namespace aa::bridge
