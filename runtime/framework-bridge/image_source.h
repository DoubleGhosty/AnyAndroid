// An encoded image as every decoder reads it: BitmapFactory, BitmapRegionDecoder and ImageDecoder
// (framework_images.cpp), and AImageDecoder of libjnigraphics (native_image_decoder.cpp). What the
// file says of itself, its pixels, and Skia's sizes and sampling (SkAndroidCodec, SkSampledCodec).
//
// PNG is read here, GIF and WebP by Skia's decoders (image_animation.h), JPEG, BMP, ICO and HEIF by
// the platform's (image_codecs.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "framework-bridge/image_animation.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkRefCnt.h"

namespace aa::bridge {

struct ResPng9Patch {
  int8_t was_deserialized = 0;
  uint8_t num_x_divs = 0;
  uint8_t num_y_divs = 0;
  uint8_t num_colors = 0;
  int32_t padding_left = 0;
  int32_t padding_right = 0;
  int32_t padding_top = 0;
  int32_t padding_bottom = 0;
  std::vector<int32_t> x_divs;
  std::vector<int32_t> y_divs;
  std::vector<uint32_t> colors;
};

struct PngDecoded {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint32_t> pixels;  // 0xAARRGGBB
  // kIncompleteInput or kErrorInInput: `pixels` hold what comes before the cut or the error, the
  // rest being transparent, or black in an opaque image (SkCodec::fillIncompleteImage).
  CodecResult pixels_result = CodecResult::kSuccess;
  bool opaque = false;           // the format has no alpha here (SkCodec::getInfo().isOpaque())
  bool gray = false;             // a single grey channel (kGray_8_SkColorType)
  bool deep = false;             // 16 bits per channel in the file; `pixels` keep 8
  int32_t origin = 1;            // SkEncodedOrigin, 1 to 8: the EXIF orientation of a JPEG or a WebP
  // The colour space of `pixels`: the file's profile, sRGB without one, null for a profile
  // SkColorSpace cannot hold (then no colour is converted). For Java, the pixels are taken as sRGB.
  sk_sp<SkColorSpace> color_space;
  std::vector<uint8_t> nptc_chunk;
  bool has_nptc = false;
  ResPng9Patch patch;
  bool has_optical = false;
  int32_t optical_left = 0, optical_top = 0, optical_right = 0, optical_bottom = 0;
  bool has_outline = false;
  int32_t outline_left = 0, outline_top = 0, outline_right = 0, outline_bottom = 0;
  float outline_radius = 0.0f;
  int32_t outline_alpha = 0;
  std::string mime = "image/png";  // another format: decode_with_platform_codec
  // A GIF or a WebP: `pixels` stays empty, each reading decodes what it asks for.
  std::shared_ptr<EncodedImage> codec;
};

bool parse_9patch_chunk(const uint8_t* data, size_t size, ResPng9Patch& out);

// `bounds_only`: what the header says and the nine-patch chunks, without the pixels (a BMP or an
// ICO is then taken as opaque). `why`: SkCodec's reason for a refusal.
bool decode_png(const uint8_t* data, size_t size, PngDecoded& out, bool bounds_only = false,
                CodecResult* why = nullptr);

struct Size {
  int32_t w = 0, h = 0;
  bool operator==(const Size&) const = default;
};
// Bitmap::computeAllocationSize: no bitmap takes more than INT32_MAX bytes.
inline bool allocatable(Size size) { return int64_t(size.w) * size.h <= INT32_MAX / 4; }
// Whether a codec left an image to show (complete, or up to where the file is cut or wrong).
inline bool partly_decoded(CodecResult r) {
  return r == CodecResult::kSuccess || r == CodecResult::kIncompleteInput || r == CodecResult::kErrorInInput;
}

inline bool swaps_sides(int32_t origin) { return origin >= 5; }  // SkEncodedOriginSwapsWidthHeight
// SkCodecPriv::GetSampledDimension.
inline int32_t sampled_dimension(int32_t size, int32_t sample) { return sample > size ? 1 : size / sample; }
// SkAndroidCodec::getSampledDimensions.
Size sampled_size(const PngDecoded& d, int32_t sample);
// SkAndroidCodec::computeSampleSize: the sample size to decode with before drawing at `size`, which
// becomes the decoded one.
int32_t sample_size_for(const PngDecoded& d, Size& size);
// The pixels of the image from (left, top), one in `sample`, as straight colours: SkSampler takes
// the middle one of each group, a JPEG is first averaged (native_reduction).
std::vector<uint32_t> sampled_pixels(const PngDecoded& d, int32_t left, int32_t top, int32_t sample, Size size);
// SkEncodedOriginToMatrix, for a drawing of w x h.
SkMatrix origin_matrix(int32_t origin, float w, float h);

}  // namespace aa::bridge
