// What android.graphics.drawable.AnimatedImageDrawable and android.graphics.Movie are made of, by
// HWUI's sources (hwui/AnimatedImageDrawable.cpp, jni/MovieImpl.cpp, jni/GIFMovie.cpp, tag
// android-17.0.0_r1), without the Java runtime: the natives are in framework_animated_image.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "framework-bridge/image_animation.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkPicture.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"

class SkAnimatedImage;
class SkCanvas;

namespace aa::bridge {

// HWUI's AnimatedImageDrawable drawn on a software canvas, the only kind of the windows here: no
// thread of its own. Each drawing advances the animation to the time given and says when the next
// one is due; the framework's Java then invalidates the drawable at that time. An image that is not
// drawn (hidden, stopped) therefore costs nothing.
class AnimatedImage {
 public:
  static constexpr int64_t kFinished = -1;  // SkAnimatedImage::kFinished, Java's FINISHED

  // The decoder of `image` is taken when this succeeds. `width` x `height`: the size drawn, of which
  // `crop` is kept, then `post_process` drawn over it (may be null). `extended`: half-float pixels.
  // Null when the crop is not inside, or when the pixels cannot be allocated.
  static std::unique_ptr<AnimatedImage> make(EncodedImage& image, int32_t width, int32_t height, const SkIRect& crop,
                                             sk_sp<SkPicture> post_process, sk_sp<SkColorSpace> color_space,
                                             bool extended);
  ~AnimatedImage();

  bool start();  // false when it was already running
  bool stop();   // false when it was not
  bool running() const;
  int32_t repetition_count() const;  // -1: for ever
  void set_repetition_count(int32_t count);
  int32_t alpha() const;
  void set_alpha(int32_t alpha);
  void set_color_filter(sk_sp<SkColorFilter> filter);
  void set_mirrored(bool mirrored);
  void set_bounds(const SkRect& bounds);  // at first, the size of the crop
  bool filter_bitmap() const;
  bool set_filter_bitmap(bool filter);  // false when nothing changes
  // Called by start (images per second) and by stop (0), on the caller's thread.
  void set_frame_rate_listener(std::function<void(float)> listener);
  size_t byte_size() const { return bytes_; }

  // AnimatedImageDrawable::drawStaging: draws the image due at `now` (monotonic nanoseconds) and
  // returns the milliseconds until the next: 0 when the animation is stopped, kFinished when it has
  // just ended.
  int64_t draw(SkCanvas* canvas, int64_t now);
  // The current image, the time standing still: for a display list, which HWUI's render thread
  // would animate.
  void draw_still(SkCanvas* canvas);

 private:
  AnimatedImage(sk_sp<SkAnimatedImage> image, size_t bytes, bool gif);
  int32_t adjusted(int32_t duration_ms) const;
  void prepare(SkCanvas* canvas) const;  // bounds, mirroring, alpha and colour filter

  mutable std::mutex lock_;
  sk_sp<SkAnimatedImage> image_;
  size_t bytes_;
  bool gif_;
  bool running_ = false, starting_ = false;
  int64_t next_due_ = 0, time_ = 0, last_wall_time_ = 0;
  int32_t alpha_ = 255;
  sk_sp<SkColorFilter> filter_;
  bool mirrored_ = false;
  SkRect bounds_;
  std::function<void(float)> frame_rate_;
};

// jni/GIFMovie.cpp. Android reads the file with giflib, not with SkCodec, and composes the images
// itself, not quite as the GIF specification says; its composition is followed here, on images
// decoded one by one by EncodedImage. As with giflib, a file that is not whole up to its trailer gives
// a movie without size nor duration.
class GifMovie {
 public:
  // Movie::DecodeStream: null when the bytes do not start as a GIF.
  static std::unique_ptr<GifMovie> open(std::vector<uint8_t> data);

  int32_t width() const { return width_; }
  int32_t height() const { return height_; }
  uint32_t duration() const { return duration_; }  // the sum of the images', in milliseconds
  bool set_time(uint32_t ms);                      // true when the image changes
  // The canvas at that time, the first image without set_time; not ready to draw on failure.
  const SkBitmap& bitmap();

 private:
  struct Image {
    int32_t left = 0, top = 0, width = 0, height = 0;
    uint8_t flags = 0;                  // of the image descriptor
    size_t palette = 0, palette_size = 0;  // the local one, in data_
    size_t pixels = 0, pixels_size = 0;    // the code size and the blocks
    uint32_t duration = 0;
    int32_t disposal = 0;
    bool transparent = false;
    uint8_t transparent_index = 0;
  };
  static constexpr uint32_t kUninitialized = uint32_t(-1);

  bool parse();
  bool decode(const Image& image, std::vector<uint32_t>& rgba) const;
  bool draw_until(int32_t last);
  void draw_image(const Image& image);
  void dispose(const Image& current, const Image& next);

  std::vector<uint8_t> data_;
  std::vector<Image> images_;
  int32_t width_ = 0, height_ = 0;
  size_t palette_size_ = 0;  // the global palette, after the screen descriptor
  uint32_t background_ = 0;  // its background colour, RGBA bytes
  uint32_t duration_ = 0, time_ = kUninitialized;
  int32_t current_ = -1, drawn_ = -1;
  bool stale_ = true;
  uint32_t painting_ = 0;
  SkBitmap bitmap_, backup_;
};

}  // namespace aa::bridge
