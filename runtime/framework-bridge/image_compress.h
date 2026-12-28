// Bitmap::compress (HWUI): the one encoder of Bitmap.compress and of AndroidBitmap_compress. JPEG by
// the platform's encoder (image_codecs.cpp), PNG as SkPngEncoder writes it, WebP by Skia's encoder.
#pragma once

#include <cstdint>
#include <vector>

#include "include/core/SkPixmap.h"

namespace aa::bridge {

// JavaCompressFormat, the values of Bitmap.CompressFormat.nativeInt.
enum class CompressFormat { kJpeg = 0, kPng = 1, kWebp = 2, kWebpLossy = 3, kWebpLossless = 4 };

// The file, with the profile of the image's colour space (sRGB: a PNG says so without one). A JPEG
// has no alpha: the colours are written as `image` holds them, so black where a premultiplied one is
// transparent. Empty when it cannot be done, and for an ALPHA_8 image, which no format holds.
std::vector<uint8_t> compress_image(const SkPixmap& image, CompressFormat format, int32_t quality);

}  // namespace aa::bridge
