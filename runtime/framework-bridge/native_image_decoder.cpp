// The decoder behind AImageDecoder (libjnigraphics; bionic::Process::image_decoder): HWUI's
// ImageDecoder (frameworks/base/libs/hwui/hwui/ImageDecoder.cpp at android-17.0.0_r1), written on
// the images the Java decoders read (image_source.h) in place of an SkAndroidCodec.
//
// Nothing here touches the Java runtime: native code calls it on its own threads, without the
// runtime's lock, one thread at a time for a decoder as on Android.
#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "framework-bridge/data_space.h"
#include "framework-bridge/image_animation.h"
#include "framework-bridge/image_source.h"
#include "framework-bridge/internal.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSamplingOptions.h"

namespace aa::bridge {

namespace {

using R = bionic::ImageDecoder::Result;

// imagedecoder.cpp's ResultToErrorCode.
int result_code(CodecResult result) {
  switch (result) {
    case CodecResult::kSuccess: return R::kSuccess;
    case CodecResult::kIncompleteInput: return R::kIncomplete;
    case CodecResult::kErrorInInput: return R::kError;
    case CodecResult::kInvalidInput: return R::kInvalidInput;
    case CodecResult::kCouldNotRewind: return R::kSeekError;
    case CodecResult::kUnimplemented: return R::kUnsupportedFormat;
    case CodecResult::kInvalidConversion: return R::kInvalidConversion;
    case CodecResult::kInvalidParameters: return R::kBadParameter;
    case CodecResult::kInvalidScale: return R::kInvalidScale;
    default: return R::kInternalError;
  }
}

constexpr int32_t kFormatRgba8888 = 1, kFormatRgb565 = 4, kFormatA8 = 8, kFormatRgbaF16 = 9, kFormatRgba1010102 = 10;

// imagedecoder.cpp's getColorType: A_8 is a grey image. RGBA_4444, which setOutColorType refuses,
// is left with the unknown ones.
SkColorType color_type_of(int32_t format) {
  switch (format) {
    case kFormatRgba8888: return kN32_SkColorType;
    case kFormatRgb565: return kRGB_565_SkColorType;
    case kFormatA8: return kGray_8_SkColorType;
    case kFormatRgbaF16: return kRGBA_F16_SkColorType;
    case kFormatRgba1010102: return kRGBA_1010102_SkColorType;
    default: return kUnknown_SkColorType;
  }
}

SkISize swapped(SkISize s) { return {s.height(), s.width()}; }

class NativeImageDecoder final : public bionic::ImageDecoder {
 public:
  // `file`: the bytes, kept until the pixels of a still image are read from them.
  NativeImageDecoder(std::span<const uint8_t> file, PngDecoded&& header)
      : image_(std::move(header)),
        decode_size_(SkISize::Make(int32_t(image_.width), int32_t(image_.height))),
        type_(default_type()),
        space_(image_.color_space) {
    if (!image_.codec) file_.assign(file.begin(), file.end());
    target_size_ = swaps() ? swapped(decode_size_) : decode_size_;
    rewind_frames();
  }

  int32_t width() const override { return int32_t(swaps() ? image_.height : image_.width); }
  int32_t height() const override { return int32_t(swaps() ? image_.width : image_.height); }
  const char* mime() const override {  // a constant: it outlives the decoder
    for (const char* known : {"image/jpeg", "image/png", "image/gif", "image/webp", "image/bmp", "image/x-ico", "image/heif"}) {
      if (image_.mime == known) return known;
    }
    return "";
  }
  int32_t data_space() const override { return data_space_of(image_.color_space.get(), default_type()); }
  int32_t format() const override { return image_.deep ? kFormatRgbaF16 : kFormatRgba8888; }
  int32_t alpha_flags() const override { return image_.opaque ? 1 /* ..._ALPHA_OPAQUE */ : 0 /* ..._ALPHA_PREMUL */; }

  void sampled_size(int32_t sample, int32_t& width, int32_t& height) const override {
    const Size size = bridge::sampled_size(image_, sample);
    width = swaps() ? size.h : size.w;
    height = swaps() ? size.w : size.h;
  }

  int set_format(int32_t format) override {
    if (frame_ != 0) return R::kInvalidState;
    const SkColorType type = color_type_of(format);
    if (type == kUnknown_SkColorType || (type == kRGB_565_SkColorType && !frame_opaque_) ||
        (type == kGray_8_SkColorType && !image_.gray)) {
      return R::kInvalidConversion;
    }
    type_ = type;
    return R::kSuccess;
  }

  int set_data_space(int32_t data_space) override {
    sk_sp<SkColorSpace> space = data_space == kDataSpaceUnknown ? nullptr : color_space_of(data_space);
    if (!space) return R::kBadParameter;
    if (frame_ != 0) return R::kInvalidState;
    space_ = std::move(space);
    return R::kSuccess;
  }

  int set_unpremultiplied(bool required) override {
    if (frame_ != 0) return R::kInvalidState;
    if (required && !frame_opaque_ && scales()) return R::kInvalidConversion;
    unpremultiplied_ = required;
    return R::kSuccess;
  }

  int set_target_size(int32_t width, int32_t height) override {
    if (frame_ != 0) return R::kInvalidState;
    if (width <= 0 || height <= 0) return R::kInvalidScale;
    // Bitmap::computeAllocationSize.
    const uint64_t row_bytes = uint64_t(width) * uint64_t(SkColorTypeBytesPerPixel(type_));
    if (row_bytes > INT32_MAX || row_bytes * uint64_t(height) > INT32_MAX) return R::kInvalidScale;
    if (crop_ && (crop_->right() > width || crop_->bottom() > height)) return R::kInvalidScale;
    Size decoded = swaps() ? Size{height, width} : Size{width, height};
    const int32_t sample = sample_size_for(image_, decoded);
    const SkISize decode_size{decoded.w, decoded.h}, target_size{width, height};
    if (unpremultiplied_ && !frame_opaque_ && scales(decode_size, target_size)) return R::kInvalidScale;
    target_size_ = target_size;
    decode_size_ = decode_size;
    sample_ = sample;
    return R::kSuccess;
  }

  int set_crop(int32_t left, int32_t top, int32_t right, int32_t bottom) override {
    if (frame_ != 0) return R::kInvalidState;
    if (left == 0 && top == 0 && right == 0 && bottom == 0) {
      crop_.reset();
      return R::kSuccess;
    }
    if (left >= right || top >= bottom || left < 0 || top < 0 || right > target_size_.width() ||
        bottom > target_size_.height()) {
      return R::kBadParameter;
    }
    crop_ = SkIRect::MakeLTRB(left, top, right, bottom);
    return R::kSuccess;
  }

  size_t minimum_stride() const override { return output_info().minRowBytes(); }

  int decode(void* pixels, size_t stride, size_t size) override {
    const SkImageInfo info = output_info();
    const size_t least = info.computeByteSize(stride);
    if (SkImageInfo::ByteSizeOverflowed(least) || size < least || !info.validRowBytes(stride)) return R::kBadParameter;
    if (finished()) return R::kFinished;
    return result_code(decode_frame(info, pixels, stride));
  }

  bool animated() override { return frame_count() > 1; }
  int32_t repeat_count() override {
    const int32_t count = image_.codec ? image_.codec->repetition_count() : 0;
    return count < 0 ? INT32_MAX /* ANDROID_IMAGE_DECODER_INFINITE */ : count;
  }

  int advance() override {
    if (!animated()) return R::kBadParameter;
    if (type_ != kN32_SkColorType && type_ != kRGBA_F16_SkColorType) return R::kInvalidState;
    return advance_frame() ? R::kSuccess : R::kFinished;
  }
  int rewind() override {
    if (!animated()) return R::kBadParameter;
    rewind_frames();
    return R::kSuccess;
  }
  void handle_dispose_previous(bool handle) override {
    handle_previous_ = handle;
    if (!handle) restored_.clear();
  }

  // ImageDecoder::getCurrentFrameInfo.
  int frame(Frame& out) override {
    if (finished()) return R::kFinished;
    EncodedImage::Frame f;
    // SkCodec describes no image of a still WebP, nor of the formats without animation.
    const bool described = image_.codec && (animated() || image_.codec->format() == EncodedImage::Format::kGif);
    if (!described || !image_.codec->frame(frame_, f)) {
      f = {};
      f.rect = {0, 0, int32_t(image_.width), int32_t(image_.height)};
      f.alpha_within_rect = !image_.opaque;
      f.blend = EncodedImage::Blend::kSource;
    }
    SkIRect rect = SkIRect::MakeLTRB(f.rect.left, f.rect.top, f.rect.right, f.rect.bottom);
    if (image_.origin != 1) {
      origin_matrix(image_.origin, float(width()), float(height())).mapRect(SkRect::Make(rect)).roundIn(&rect);
    }
    out.duration_ms = f.duration_ms;
    out.left = rect.left(), out.top = rect.top(), out.right = rect.right(), out.bottom = rect.bottom();
    out.dispose = int32_t(f.disposal);  // SkCodecAnimation::DisposalMethod, as ANDROID_IMAGE_DECODER_DISPOSE_OP_*
    out.blend = f.blend == EncodedImage::Blend::kSource ? 1 /* ..._BLEND_OP_SRC */ : 2 /* ..._BLEND_OP_SRC_OVER */;
    out.alpha_within_bounds = f.alpha_within_rect;
    return R::kSuccess;
  }

 private:
  // What to do for the images whose disposal is kRestorePrevious (ImageDecoder::RestoreState): the
  // first of a run keeps the pixels it is given, the others and the one after the run get them back.
  enum class Restore { kNothing, kFirst, kNext, kAfter };

  SkColorType default_type() const { return image_.deep ? kRGBA_F16_SkColorType : kN32_SkColorType; }
  bool swaps() const { return swaps_sides(image_.origin); }
  bool scales(SkISize decoded, SkISize target) const { return decoded != (swaps() ? swapped(target) : target); }
  bool scales() const { return scales(decode_size_, target_size_); }
  int32_t frame_count() const { return image_.codec ? image_.codec->frame_count() : 1; }
  bool finished() const { return frame_ >= frame_count(); }
  SkAlphaType alpha_type() const {
    return frame_opaque_ ? kOpaque_SkAlphaType : unpremultiplied_ ? kUnpremul_SkAlphaType : kPremul_SkAlphaType;
  }
  SkImageInfo info_of(SkISize size) const {
    return SkImageInfo::Make(size, type_, alpha_type(), type_ == kGray_8_SkColorType ? nullptr : space_);
  }
  SkImageInfo output_info() const { return info_of(crop_ ? crop_->size() : target_size_); }

  void rewind_frames() {
    frame_ = 0;
    prior_ = EncodedImage::kNoFrame;
    independent_ = true;
    frame_opaque_ = image_.opaque;
    restore_ = Restore::kNothing;
    restored_.clear();
  }

  bool advance_frame() {
    const int32_t count = frame_count();
    EncodedImage::Frame f;
    if (++frame_ >= count || !image_.codec->frame(frame_, f) || !f.complete) {
      frame_ = count;  // finished, until rewind
      return false;
    }
    independent_ = f.required == EncodedImage::kNoFrame;
    frame_opaque_ = !f.has_alpha;
    if (f.disposal == EncodedImage::Disposal::kRestorePrevious) {
      if (restore_ == Restore::kNothing || restore_ == Restore::kAfter) {
        restore_ = Restore::kFirst;
        prior_ = frame_ - 1;
      } else {
        restore_ = Restore::kNext;
      }
    } else if (restore_ == Restore::kFirst || restore_ == Restore::kNext) {
      restore_ = Restore::kAfter;
    } else {
      restore_ = Restore::kNothing;
      restored_.clear();
      prior_ = frame_ - 1;
    }
    return true;
  }

  // ImageDecoder::handleRestorePrevious.
  void restore_previous(const SkImageInfo& info, void* pixels, size_t stride) {
    if (!handle_previous_ || restore_ == Restore::kNothing) return;
    const size_t row = info.minRowBytes(), rows = size_t(info.height());
    auto* at = static_cast<uint8_t*>(pixels);
    if (restore_ == Restore::kFirst) {
      restored_.resize(row * rows);
      for (size_t y = 0; y < rows; ++y) std::memcpy(restored_.data() + y * row, at + y * stride, row);
    } else if (restored_.size() == row * rows) {  // empty when the first of the run was not decoded
      for (size_t y = 0; y < rows; ++y) std::memcpy(at + y * stride, restored_.data() + y * row, row);
    }
  }

  // ImageDecoder::decode.
  CodecResult decode_frame(const SkImageInfo& output, void* pixels, size_t stride) {
    // The first image may have been opaque, and this one not.
    if (unpremultiplied_ && !frame_opaque_ && scales()) return CodecResult::kInvalidScale;
    restore_previous(output, pixels, stride);
    const SkImageInfo info = info_of(decode_size_);
    const bool scale = decode_size_ != target_size_;
    if (!scale && image_.origin == 1 && !crop_) return read_pixels(info, pixels, stride);

    SkMatrix matrix = crop_ ? SkMatrix::Translate(float(-crop_->left()), float(-crop_->top())) : SkMatrix::I();
    SkISize target = target_size_;
    matrix.preConcat(origin_matrix(image_.origin, float(target.width()), float(target.height())));
    if (swaps()) target = swapped(target);
    if (scale) {
      matrix.preScale(float(target.width()) / float(decode_size_.width()), float(target.height()) / float(decode_size_.height()));
    }
    // This part may have alpha even when the whole image does not.
    SkBitmap whole;
    if (!whole.tryAllocPixels(info.makeAlphaType(unpremultiplied_ ? kUnpremul_SkAlphaType : kPremul_SkAlphaType))) {
      return CodecResult::kInternalError;
    }
    whole.eraseColor(0);
    const SkPixmap out(output, pixels, stride);
    const SkSamplingOptions linear(SkFilterMode::kLinear);
    if (!independent_) {
      if (const std::optional<SkMatrix> inverse = matrix.invert()) {
        SkCanvas canvas(whole, SkCanvas::ColorBehavior::kLegacy);
        canvas.setMatrix(*inverse);
        canvas.drawImage(SkImages::RasterFromPixmap(out, nullptr, nullptr), 0, 0, linear);
      }
    }
    const CodecResult result = read_pixels(info, whole.getPixels(), whole.rowBytes());
    SkBitmap drawn;
    if (!drawn.installPixels(output, pixels, stride)) return CodecResult::kInternalError;
    whole.setImmutable();
    SkPaint paint;
    paint.setBlendMode(SkBlendMode::kSrc);
    SkCanvas canvas(drawn, SkCanvas::ColorBehavior::kLegacy);
    canvas.setMatrix(matrix);
    canvas.drawImage(whole.asImage(), 0, 0, linear, &paint);
    return result;
  }

  // SkAndroidCodec::getAndroidPixels at decode_size_.
  CodecResult read_pixels(const SkImageInfo& info, void* pixels, size_t stride) {
    if (image_.codec) return image_.codec->decode_as(info, frame_, pixels, stride, prior_);
    // SkCodec::conversionSupported: only a HEIF gives 10 bits.
    if (type_ == kRGBA_1010102_SkColorType && image_.mime != "image/heif") return CodecResult::kInvalidConversion;
    if (image_.pixels.empty()) {
      PngDecoded read;
      CodecResult why = CodecResult::kInvalidInput;
      if (!decode_png(file_.data(), file_.size(), read, false, &why)) return why;
      if (read.width != image_.width || read.height != image_.height) return CodecResult::kInternalError;
      image_.pixels = std::move(read.pixels);
      image_.pixels_result = read.pixels_result;
      file_ = {};
    }
    const std::vector<uint32_t> colors = sampled_pixels(image_, 0, 0, sample_, {info.width(), info.height()});
    const size_t width = size_t(info.width());
    const bool same_space = !space_ || !image_.color_space || SkColorSpace::Equals(space_.get(), image_.color_space.get());
    if (type_ == kGray_8_SkColorType || (same_space && type_ != kRGBA_F16_SkColorType && type_ != kRGBA_1010102_SkColorType)) {
      // As SkSwizzler and libjpeg write them, to the last bit: Skia's pipeline rounds otherwise.
      const bool premultiply = info.alphaType() == kPremul_SkAlphaType;
      for (int y = 0; y < info.height(); ++y) {
        const uint32_t* from = colors.data() + size_t(y) * width;
        auto* row = static_cast<uint8_t*>(pixels) + size_t(y) * stride;
        for (size_t x = 0; x < width; ++x) {
          const uint32_t c = from[x], a = c >> 24;
          if (type_ == kGray_8_SkColorType) {
            row[x] = uint8_t(c);
          } else if (type_ == kRGB_565_SkColorType) {
            const uint16_t v = uint16_t(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
            std::memcpy(row + 2 * x, &v, 2);
          } else {
            auto channel = [&](int shift) {  // SkMulDiv255Round
              const uint32_t v = (c >> shift) & 0xFF, product = v * a + 128;
              return uint8_t(premultiply ? (product + (product >> 8)) >> 8 : v);
            };
            const uint8_t rgba[4] = {channel(16), channel(8), channel(0), uint8_t(a)};
            std::memcpy(row + 4 * x, rgba, 4);
          }
        }
      }
      return image_.pixels_result;
    }
    const SkImageInfo from = SkImageInfo::Make(info.width(), info.height(), kBGRA_8888_SkColorType,
                                               image_.opaque ? kOpaque_SkAlphaType : kUnpremul_SkAlphaType,
                                               same_space ? info.refColorSpace() : image_.color_space);
    if (!SkPixmap(from, colors.data(), width * 4).readPixels(info, pixels, stride)) return CodecResult::kInvalidConversion;
    return image_.pixels_result;
  }

  PngDecoded image_;
  std::vector<uint8_t> file_;
  SkISize target_size_{}, decode_size_;
  int32_t sample_ = 1;
  SkColorType type_;
  bool unpremultiplied_ = false;
  sk_sp<SkColorSpace> space_;
  std::optional<SkIRect> crop_;
  int32_t frame_ = 0, prior_ = EncodedImage::kNoFrame;
  bool independent_ = true, frame_opaque_ = false;
  bool handle_previous_ = true;
  Restore restore_ = Restore::kNothing;
  std::vector<uint8_t> restored_;
};

}  // namespace

int open_native_image(std::span<const uint8_t> file, std::unique_ptr<bionic::ImageDecoder>& out) {
  PngDecoded header;
  CodecResult why = CodecResult::kInvalidInput;
  if (!decode_png(file.data(), file.size(), header, true, &why)) return result_code(why);
  // Only the pixels of a BMP or of an ICO say whether it is opaque.
  if (!header.codec && (header.mime == "image/bmp" || header.mime == "image/x-ico")) {
    header = {};
    if (!decode_png(file.data(), file.size(), header, false, &why)) return result_code(why);
  }
  out = std::make_unique<NativeImageDecoder>(file, std::move(header));
  return R::kSuccess;
}

}  // namespace aa::bridge
