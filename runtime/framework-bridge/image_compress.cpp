// See image_compress.h.
#include "framework-bridge/image_compress.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#include "framework-bridge/bridge.h"
#include "framework-bridge/image_animation.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkData.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkRefCnt.h"
#include "include/encode/SkICC.h"
#include "modules/skcms/skcms.h"
#include "third_party/miniz/miniz.h"

namespace aa::bridge {

namespace {

// SkImageEncoderFns.h's icc_from_color_space.
sk_sp<SkData> profile_of(const SkColorSpace* space) {
  skcms_Matrix3x3 gamut;
  if (!space || !space->toXYZD50(&gamut)) return nullptr;
  skcms_TransferFunction fn;
  space->transferFn(&fn);
  return SkWriteICCProfile(fn, gamut);
}

std::vector<uint8_t> jpeg(const SkPixmap& image, int32_t quality) {
  const int w = image.width(), h = image.height();
  // The colours as they are, whatever the alpha: SkJpegEncoder ignores it.
  std::vector<uint32_t> colors(size_t(w) * size_t(h));
  const SkImageInfo to = image.info().makeColorType(kBGRA_8888_SkColorType);
  if (!image.readPixels(to, colors.data(), size_t(w) * 4)) return {};
  for (uint32_t& c : colors) c |= 0xFF000000u;
  std::vector<uint8_t> file = encode_with_platform_codec(EncodedFormat::kJpeg, quality, uint32_t(w), uint32_t(h), colors.data());
  const sk_sp<SkData> icc = profile_of(image.colorSpace());
  // SkJpegMetadataEncoder::AppendICC: one APP2 segment, after JFIF's APP0.
  static const char kName[] = "ICC_PROFILE";
  constexpr size_t kHeader = 2 + sizeof kName + 2;
  if (!icc || icc->size() + kHeader > 0xFFFF || file.size() < 6) return file;
  size_t at = 2;
  if (file[2] == 0xFF && file[3] == 0xE0) at += 2 + ((size_t(file[4]) << 8) | file[5]);
  if (at > file.size()) return file;
  const size_t length = icc->size() + kHeader;
  std::vector<uint8_t> segment{0xFF, 0xE2, uint8_t(length >> 8), uint8_t(length)};
  segment.insert(segment.end(), kName, kName + sizeof kName);
  segment.push_back(1), segment.push_back(1);  // the first part, of one
  segment.insert(segment.end(), icc->bytes(), icc->bytes() + icc->size());
  file.insert(file.begin() + std::ptrdiff_t(at), segment.begin(), segment.end());
  return file;
}

void put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(v >> shift));
}

void chunk(std::vector<uint8_t>& out, std::string_view type, const std::vector<uint8_t>& data) {
  put32(out, uint32_t(data.size()));
  const size_t start = out.size();
  out.insert(out.end(), type.begin(), type.end());
  out.insert(out.end(), data.begin(), data.end());
  put32(out, uint32_t(mz_crc32(MZ_CRC32_INIT, out.data() + start, out.size() - start)));
}

bool deflated(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
  mz_ulong size = mz_compressBound(mz_ulong(in.size()));
  const size_t start = out.size();
  out.resize(start + size);
  if (mz_compress2(out.data() + start, &size, in.data(), mz_ulong(in.size()), 6) != MZ_OK) return false;
  out.resize(start + size);
  return true;
}

// SkPngEncoder: straight colours of 8 bits a channel, 16 for a deeper image, without the alpha when
// the image is opaque; each row filtered as libpng chooses (the smallest sum of absolute values).
std::vector<uint8_t> png(const SkPixmap& image) {
  const int w = image.width(), h = image.height();
  const bool opaque = image.isOpaque(), deep = SkColorTypeBytesPerPixel(image.colorType()) == 8 ||
                                               image.colorType() == kRGBA_1010102_SkColorType;
  const SkImageInfo row_info =
      SkImageInfo::Make(w, 1, deep ? kR16G16B16A16_unorm_SkColorType : kRGBA_8888_SkColorType,
                        opaque ? kOpaque_SkAlphaType : kUnpremul_SkAlphaType, image.info().refColorSpace());
  const size_t channels = opaque ? 3 : 4, depth = deep ? 2 : 1, bpp = channels * depth, row_bytes = size_t(w) * bpp;
  if (uint64_t(row_bytes + 1) * uint64_t(h) > 0x7FFFFFFF) return {};  // miniz counts in 32 bits
  std::vector<uint8_t> source(row_info.minRowBytes()), row(row_bytes), before(row_bytes), rows, tries[5];
  rows.reserve((row_bytes + 1) * size_t(h));
  for (auto& t : tries) t.resize(row_bytes);
  for (int y = 0; y < h; ++y) {
    if (!image.readPixels(row_info, source.data(), source.size(), 0, y)) return {};
    for (size_t x = 0; x < size_t(w); ++x) {
      for (size_t c = 0; c < channels; ++c) {
        const uint8_t* from = source.data() + (x * 4 + c) * depth;
        uint8_t* to = row.data() + x * bpp + c * depth;
        to[0] = from[depth - 1];  // big-endian
        if (deep) to[1] = from[0];
      }
    }
    size_t best = 0, best_sum = SIZE_MAX;
    for (size_t f = 0; f < 5; ++f) {
      size_t sum = 0;
      for (size_t i = 0; i < row_bytes; ++i) {
        const int a = i >= bpp ? row[i - bpp] : 0, b = before[i], c = i >= bpp ? before[i - bpp] : 0;
        int guess = 0;
        if (f == 1) guess = a;
        if (f == 2) guess = b;
        if (f == 3) guess = (a + b) / 2;
        if (f == 4) {
          const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
          guess = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
        }
        const uint8_t v = uint8_t(row[i] - guess);
        tries[f][i] = v;
        sum += v < 128 ? v : 256 - v;
      }
      if (sum < best_sum) best = f, best_sum = sum;
    }
    rows.push_back(uint8_t(best));
    rows.insert(rows.end(), tries[best].begin(), tries[best].end());
    std::swap(row, before);
  }
  std::vector<uint8_t> out{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, data;
  put32(data, uint32_t(w)), put32(data, uint32_t(h));
  for (int v : {deep ? 16 : 8, opaque ? 2 : 6, 0, 0, 0}) data.push_back(uint8_t(v));
  chunk(out, "IHDR", data);
  if (const SkColorSpace* space = image.colorSpace(); space && space->isSRGB()) {
    chunk(out, "sRGB", {0 /* PNG_sRGB_INTENT_PERCEPTUAL */});
  } else if (const sk_sp<SkData> icc = profile_of(space)) {
    data = {'S', 'k', 'i', 'a', 0, 0};
    if (deflated({icc->bytes(), icc->bytes() + icc->size()}, data)) chunk(out, "iCCP", data);
  }
  data.clear();
  if (!deflated(rows, data)) return {};
  chunk(out, "IDAT", data);
  chunk(out, "IEND", {});
  return out;
}

}  // namespace

std::vector<uint8_t> compress_image(const SkPixmap& image, CompressFormat format, int32_t quality) {
  if (!image.addr() || image.width() < 1 || image.height() < 1 || image.colorType() == kAlpha_8_SkColorType) return {};
  switch (format) {
    case CompressFormat::kJpeg: return jpeg(image, quality);
    case CompressFormat::kPng: return png(image);
    case CompressFormat::kWebp:
      // Lossless at 100, 75 being the effort.
      return quality >= 100 ? encode_webp(image, WebpCompression::kLossless, 75)
                            : encode_webp(image, WebpCompression::kLossy, quality);
    case CompressFormat::kWebpLossy: return encode_webp(image, WebpCompression::kLossy, quality);
    case CompressFormat::kWebpLossless: return encode_webp(image, WebpCompression::kLossless, quality);
  }
  return {};
}

}  // namespace aa::bridge
