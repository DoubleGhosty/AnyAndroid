// GIF and WebP files, still or animated, by the decoders of Android 17 (Skia's SkWuffsCodec and
// SkWebpCodec behind SkAndroidCodec, runtime/third_party/skia): opening the bytes, what the file
// says of itself and of each of its images, and the pixels of any image at any smaller size. And the WebP encoder.
//
// Nothing here depends on the Java runtime: BitmapFactory, BitmapRegionDecoder, ImageDecoder,
// AnimatedImageDrawable and Movie use it through the bridge, and AImageDecoder (libjnigraphics)
// can through native code. The numbering of the results, disposals and blends is given below.
//
// An EncodedImage is not thread-safe: reading an image moves the decoder. Two threads need two of
// them, or a lock.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "include/core/SkRefCnt.h"

class SkAndroidCodec;
class SkColorSpace;
class SkPixmap;
struct SkImageInfo;

namespace aa::bridge {

// SkCodec::Result, in its order.
enum class CodecResult {
  kSuccess,            // every pixel is there
  kIncompleteInput,    // the file is cut: the pixels hold what could be read, the rest is transparent
  kErrorInInput,       // the data is wrong at some point: the same, up to there
  kInvalidConversion,
  kInvalidScale,       // a size larger than the image, or empty
  kInvalidParameters,  // an image that does not exist, an unusable prior image, short rows
  kInvalidInput,       // not a GIF nor a WebP, or a broken header
  kCouldNotRewind,
  kInternalError,
  kUnimplemented,
  kOutOfMemory,        // the image would take more than INT32_MAX bytes
};
// SkCodec::ResultToString: "success", "incomplete input"... the text Android puts in its messages.
const char* codec_result_text(CodecResult result);

class EncodedImage {
 public:
  enum class Format { kGif, kWebp };
  // SkCodecAnimation::DisposalMethod: what becomes of an image's rectangle before the next one is
  // drawn. The values are those of a GIF file.
  enum class Disposal { kKeep = 1, kRestoreBackground = 2, kRestorePrevious = 3 };
  // SkCodecAnimation::Blend: drawn over what is there, or in place of it.
  enum class Blend { kSourceOver, kSource };
  enum class Alpha { kPremultiplied, kUnpremultiplied };

  struct Size {
    int32_t width = 0, height = 0;
    bool operator==(const Size&) const = default;
  };
  // Left and top inclusive, right and bottom exclusive.
  struct Rect {
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    bool operator==(const Rect&) const = default;
  };

  static constexpr int32_t kNoFrame = -1;           // no image is needed first
  static constexpr int32_t kRepeatForever = -1;     // SkCodec::kRepetitionCountInfinite

  // SkCodec::FrameInfo.
  struct Frame {
    int32_t duration_ms = 0;          // as the file says, 0 included; the player adjusts it
    int32_t required = kNoFrame;      // the image that must be drawn first, itself possibly on another
    Rect rect;                        // the part of the canvas it draws, not clipped to the canvas
    Disposal disposal = Disposal::kKeep;
    Blend blend = Blend::kSourceOver;
    bool has_alpha = false;           // the canvas has transparent pixels once this image is drawn
    bool alpha_within_rect = false;   // the image itself has transparent pixels
    bool complete = false;            // all its data is in the file (fFullyReceived)
  };

  // Whether the bytes start as a GIF or a WebP (SkGifDecoder::IsGif, SkWebpDecoder::IsWebp). Says
  // nothing of the rest.
  static bool recognizes(const uint8_t* data, size_t size);

  // Reads the header. The bytes are copied. Null when it cannot be read, with the reason in
  // `result` when it is given: kIncompleteInput for a file cut in its header.
  static std::unique_ptr<EncodedImage> open(const uint8_t* data, size_t size, CodecResult* result = nullptr);
  ~EncodedImage();
  EncodedImage(const EncodedImage&) = delete;
  EncodedImage& operator=(const EncodedImage&) = delete;

  Format format() const;
  const char* mime() const;  // "image/gif", "image/webp"
  Size size() const;         // of the canvas, as stored (before the orientation)
  // The EXIF orientation of a WebP (SkEncodedOrigin), 1 to 8; 1 for a GIF. The pixels this class
  // gives are never turned: it is for the caller to do.
  int32_t origin() const;
  bool opaque() const;  // the first image covers the canvas and has no transparent pixel

  // The number of images whose description is in the file, found by reading it to its end once. 1
  // for a still image; 0 for a GIF cut before its first image. A cut file gives those that are there.
  int32_t frame_count();
  bool animated() { return frame_count() > 1; }  // what ImageDecoder calls animated
  // How many times the animation plays again after the first: 0 for once, kRepeatForever.
  int32_t repetition_count();
  // The description of an image; false when it does not exist. The one image of a still WebP covers
  // the canvas, lasts 0 ms, and `complete` is not known: false (decoding tells).
  bool frame(int32_t index, Frame& out);

  // SkAndroidCodec::getSampledDimensions: the size of the image reduced by inSampleSize.
  Size sampled_size(int32_t sample) const;
  // SkAndroidCodec::computeSampleSize: the size to decode at before drawing at `wanted`; at least
  // as large, unless `wanted` is larger than the image. An animated WebP is only given whole.
  Size size_to_decode(Size wanted) const;

  // The canvas once the image `index` is drawn, reduced to `size` (1x1 up to size()), as rows of
  // `row_bytes` bytes of R, G, B, A in sRGB: the colour profile of the file is applied. Pixels are
  // written for kSuccess, kIncompleteInput and kErrorInInput; for the others they are undefined.
  //
  // The images it depends on are decoded first, one after the other: this takes time in proportion
  // to their number. To play an animation, give in `prior` the image `pixels` already hold (at the
  // same size and alpha): any one from the required one to index - 1, but not one whose disposal is
  // kRestorePrevious. The disposal of the prior image is done here.
  CodecResult decode(int32_t index, Size size, Alpha alpha, void* pixels, size_t row_bytes,
                     int32_t prior = kNoFrame);

  // The same into pixels of any description Skia's decoders accept: its size, its colour type, its
  // alpha and its colour space (null: the colours are given as the file holds them). `prior` is
  // needed for an image that depends on another.
  CodecResult decode_as(const SkImageInfo& info, int32_t index, void* pixels, size_t row_bytes,
                        int32_t prior = kNoFrame);
  // The colour space of the file (HWUI's ImageDecoder::getDefaultColorSpace): sRGB when it has no
  // profile, null when SkColorSpace cannot hold its profile.
  sk_sp<SkColorSpace> color_space() const;

  // The part of the first image of a WebP a region decoder reads (SkCodec::getValidSubset): left
  // and top become even. False for a rectangle out of the image, and always for a GIF.
  bool readable_region(Rect& region) const;
  // SkAndroidCodec::getSampledSubsetDimensions, for a region readable_region gave.
  Size sampled_region_size(int32_t sample, const Rect& region) const;
  // That region of the first image, reduced to `size`. As decode for the rest.
  CodecResult decode_region(const Rect& region, Size size, Alpha alpha, void* pixels, size_t row_bytes);

  // Gives Skia's decoder away, for a player written on it (SkAnimatedImage). Nothing but can_decode
  // and the destructor may be called afterwards.
  std::unique_ptr<SkAndroidCodec> take_codec();
  bool can_decode() const { return codec_ != nullptr; }  // false once it is taken

 private:
  explicit EncodedImage(std::unique_ptr<SkAndroidCodec> codec);
  std::unique_ptr<SkAndroidCodec> codec_;
};

// SkWebpEncoder: an image as a WebP file with the profile of its colour space. `quality`, 0 to 100: of the image when lossy; the effort when lossless, which
// keeps every colour but that of the transparent pixels. Empty when it cannot be done: more than
// 16383 pixels on a side (WEBP_MAX_DIMENSION), short rows, no memory.
enum class WebpCompression { kLossy, kLossless };
std::vector<uint8_t> encode_webp(const SkPixmap& image, WebpCompression compression, int32_t quality);
// The same from rows of `row_bytes` bytes of R, G, B, A in sRGB.
std::vector<uint8_t> encode_webp(const void* pixels, EncodedImage::Size size, size_t row_bytes, EncodedImage::Alpha alpha,
                                 WebpCompression compression, int32_t quality);

}  // namespace aa::bridge
