// See image_source.h.
//
// PNG: IHDR, PLTE, tRNS, IDAT (inflated via miniz), unfiltering (None, Sub, Up, Average, Paeth),
// every colour type and bit depth (1 to 16) and Adam7 interlacing, into 32-bit ARGB_8888 pixels;
// iCCP, sRGB, cHRM and gAMA for their colour space; and the chunks aapt2 writes for Android, npTc
// (Res_png_9patch layout, padding, stretch divs, colors), npLb (optical insets) and npOl (outlines).
#include "framework-bridge/image_source.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/bridge.h"
#include "modules/skcms/skcms.h"
#include "third_party/miniz/miniz.h"

namespace aa::bridge {

namespace {

uint8_t paeth(int a, int b, int c) {
  int p = a + b - c;
  int pa = std::abs(p - a);
  int pb = std::abs(p - b);
  int pc = std::abs(p - c);
  if (pa <= pb && pa <= pc) return uint8_t(a);
  if (pb <= pc) return uint8_t(b);
  return uint8_t(c);
}

// SkParseEncodedOrigin: the orientation tag (0x0112) of the first directory of EXIF data; 1
// without a valid one.
int32_t exif_orientation(const uint8_t* tiff, size_t size) {
  if (size < 8) return 1;
  const bool little = tiff[0] == 'I' && tiff[1] == 'I';
  if (!little && !(tiff[0] == 'M' && tiff[1] == 'M')) return 1;
  auto u16 = [&](size_t at) {
    return uint32_t(little ? tiff[at] | (tiff[at + 1] << 8) : (tiff[at] << 8) | tiff[at + 1]);
  };
  auto u32 = [&](size_t at) { return little ? u16(at) | (u16(at + 2) << 16) : (u16(at) << 16) | u16(at + 2); };
  if (u16(2) != 42) return 1;
  const size_t directory = u32(4);
  if (directory + 2 > size) return 1;
  const size_t entries = u16(directory);
  for (size_t i = 0; i < entries; ++i) {
    const size_t entry = directory + 2 + 12 * i;
    if (entry + 12 > size) return 1;
    if (u16(entry) != 0x0112) continue;
    const uint32_t value = u16(entry + 8);
    return u16(entry + 2) == 3 /* SHORT */ && u32(entry + 4) == 1 && value >= 1 && value <= 8 ? int32_t(value) : 1;
  }
  return 1;
}

uint32_t be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

// Inflates a zlib stream up to `size` bytes, into what `out` ends up holding. False when the data
// is wrong; a stream that is only cut gives fewer bytes.
bool inflate_part(const std::vector<uint8_t>& in, size_t size, std::vector<uint8_t>& out) {
  // Deflate makes at most 1032 bytes out of one: a header alone cannot ask for more memory.
  out.resize(std::min(size, in.size() * 1032 + 1));
  mz_stream z{};
  if (mz_inflateInit(&z) != MZ_OK) return false;
  size_t taken = 0, given = 0;
  int status = MZ_OK;
  while (given < out.size() && status == MZ_OK) {
    constexpr size_t kMost = size_t(1) << 30;
    z.next_in = in.data() + taken;
    z.avail_in = unsigned(std::min(kMost, in.size() - taken));
    z.next_out = out.data() + given;
    z.avail_out = unsigned(std::min(kMost, out.size() - given));
    const unsigned had_in = z.avail_in, had_out = z.avail_out;
    status = mz_inflate(&z, MZ_SYNC_FLUSH);
    taken += had_in - z.avail_in, given += had_out - z.avail_out;
    if (had_in == z.avail_in && had_out == z.avail_out) break;
  }
  mz_inflateEnd(&z);
  out.resize(given);
  return status == MZ_OK || status == MZ_BUF_ERROR || (status == MZ_STREAM_END && given == size) || given == size;
}

// The colour space of an ICC profile of this kind of image: sRGB for a profile that cannot be used,
// null for one SkColorSpace cannot hold (HWUI's ImageDecoder::getDefaultColorSpace).
sk_sp<SkColorSpace> profile_space(const std::vector<uint8_t>& icc, bool gray_ok, bool rgb_ok) {
  skcms_ICCProfile profile;
  if (!skcms_Parse(icc.data(), icc.size(), &profile)) return SkColorSpace::MakeSRGB();
  const bool gray = profile.data_color_space == skcms_Signature_Gray, cmyk = profile.data_color_space == skcms_Signature_CMYK;
  if (cmyk || (gray ? !gray_ok : !rgb_ok)) return SkColorSpace::MakeSRGB();
  return SkColorSpace::Make(profile);
}

// The chunks SkPngCodec's read_color_profile reads.
struct PngColors {
  std::vector<uint8_t> icc;
  bool srgb = false, has_primaries = false, has_gamma = false;
  float primaries[8] = {};  // white, red, green, blue: x, y
  float gamma = 0;

  void read(const uint8_t* type, const uint8_t* data, size_t size) {
    auto is = [&](const char* name) { return std::memcmp(type, name, 4) == 0; };
    auto fixed = [&](size_t i) { return float(int32_t(be32(data + 4 * i))) * 0.00001f; };
    if (is("sRGB")) {
      srgb = true;
    } else if (is("gAMA") && size == 4 && be32(data) != 0) {
      gamma = 1.0f / fixed(0);
      has_gamma = true;
    } else if (is("cHRM") && size == 32) {
      for (size_t i = 0; i < 8; ++i) primaries[i] = fixed(i);
      has_primaries = true;
    } else if (is("iCCP")) {
      // A name of 1 to 79 characters and its NUL, the method (0), then the deflated profile.
      const auto* end = static_cast<const uint8_t*>(std::memchr(data, 0, std::min<size_t>(size, 80)));
      if (!end || size_t(end - data) + 2 > size || end[1] != 0) return;
      constexpr size_t kLargest = size_t(4) << 20;
      inflate_part({end + 2, data + size}, kLargest, icc);  // what is missing of it, skcms_Parse sees
    }
  }

  sk_sp<SkColorSpace> space(bool gray) const {
    if (!icc.empty()) return profile_space(icc, gray, true);
    if (srgb || (!has_primaries && !has_gamma)) return SkColorSpace::MakeSRGB();
    skcms_Matrix3x3 gamut = SkNamedGamut::kSRGB, read;
    const float* p = primaries;
    if (has_primaries && skcms_PrimariesToXYZD50(p[2], p[3], p[4], p[5], p[6], p[7], p[0], p[1], &read)) gamut = read;
    skcms_TransferFunction fn = SkNamedTransferFn::kSRGB;
    if (has_gamma) fn = {gamma, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    return SkColorSpace::MakeRGB(fn, gamut);
  }
};

// What the segments of a JPEG say before its first scan.
struct JpegHeader {
  bool valid = false;  // starts as a JPEG
  bool cut = false;    // ends before the first scan
  bool ended = false;  // the end-of-image marker follows the scans
  int components = 0;
  int32_t origin = 1;
  std::vector<uint8_t> icc;
};

JpegHeader read_jpeg_header(const uint8_t* data, size_t size) {
  JpegHeader h;
  if (size < 3 || data[0] != 0xFF || data[1] != 0xD8 || data[2] != 0xFF) return h;
  h.valid = h.cut = true;
  static const uint8_t kExif[6] = {'E', 'x', 'i', 'f', 0, 0};
  static const char kIcc[12] = "ICC_PROFILE";  // and its NUL
  std::vector<std::pair<const uint8_t*, size_t>> parts;  // of the ICC profile, in their order
  bool has_exif = false;
  size_t found = 0;
  for (size_t at = 2; at + 4 <= size && data[at] == 0xFF;) {
    const uint8_t marker = data[at + 1];
    if (marker == 0xFF) { ++at; continue; }  // fill byte
    if (marker == 0xD9) break;
    const size_t length = (size_t(data[at + 2]) << 8) | data[at + 3];
    if (length < 2 || length > size - at - 2) break;
    const uint8_t* body = data + at + 4;
    const size_t n = length - 2;
    at += 2 + length;
    if (marker == 0xDA) {
      h.cut = false;
      for (; at + 1 < size && !h.ended; ++at) h.ended = data[at] == 0xFF && data[at + 1] == 0xD9;
      break;
    }
    const bool frame = marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
    if (frame && n >= 6) h.components = body[5];
    if (marker == 0xE1 && !has_exif && n >= 6 && std::memcmp(body, kExif, 6) == 0) {
      h.origin = exif_orientation(body + 6, n - 6);
      has_exif = true;
    }
    if (marker == 0xE2 && n > 14 && std::memcmp(body, kIcc, 12) == 0) {
      const size_t index = body[12], count = body[13];  // from 1
      if (parts.empty()) parts.resize(count);
      if (index < 1 || index > parts.size() || count != parts.size() || parts[index - 1].first) continue;
      parts[index - 1] = {body + 14, n - 14};
      ++found;
    }
  }
  if (found == parts.size()) {
    for (const auto& [bytes, n] : parts) h.icc.insert(h.icc.end(), bytes, bytes + n);
  }
  return h;
}

// The other formats of SkCodec, by the platform's codecs.
bool decode_platform(const uint8_t* data, size_t size, PngDecoded& out, bool bounds_only, CodecResult* why) {
  const JpegHeader jpeg = read_jpeg_header(data, size);
  DecodedImage image;
  bool decoded = decode_with_platform_codec(data, size, image, bounds_only);
  // A JPEG whose header is whole has its size, even without a row that can be read.
  const bool no_rows = !decoded && !bounds_only && jpeg.valid && !jpeg.cut;
  if (no_rows) decoded = decode_with_platform_codec(data, size, image, true);
  if (!decoded) {
    // A BMP says its size, and the platform's codec wants all of it.
    const bool cut_bmp = size >= 6 && data[0] == 'B' && data[1] == 'M' &&
                         size < (uint32_t(data[2]) | uint32_t(data[3]) << 8 | uint32_t(data[4]) << 16 | uint32_t(data[5]) << 24);
    if (why) {
      constexpr size_t kPeeked = 32;  // SkCodec::MinBufferedBytesNeeded
      *why = jpeg.valid                   ? (jpeg.cut ? CodecResult::kIncompleteInput : CodecResult::kInvalidInput)
             : cut_bmp || size < kPeeked ? CodecResult::kIncompleteInput
                                         : CodecResult::kUnimplemented;
    }
    return false;
  }
  out.width = image.width, out.height = image.height;
  out.pixels = std::move(image.pixels);
  out.mime = std::move(image.mime);
  out.opaque = out.mime == "image/jpeg" || out.mime == "image/heif" ||
               std::all_of(out.pixels.begin(), out.pixels.end(), [](uint32_t c) { return (c >> 24) == 0xFF; });
  out.color_space = SkColorSpace::MakeSRGB();
  if (out.mime == "image/jpeg") {
    out.origin = jpeg.origin;
    out.gray = jpeg.components == 1;
    if (!jpeg.icc.empty() && jpeg.components != 4) out.color_space = profile_space(jpeg.icc, out.gray, true);
    if (!jpeg.ended) out.pixels_result = CodecResult::kIncompleteInput;
  }
  if (no_rows) {
    if (jpeg.ended) out.pixels_result = CodecResult::kErrorInInput;
    if (uint64_t(out.width) * out.height > (uint64_t(1) << 28)) return false;
    out.pixels.assign(size_t(out.width) * out.height, 0xFF000000u);
  }
  return true;
}

}  // namespace

bool parse_9patch_chunk(const uint8_t* data, size_t size, ResPng9Patch& out) {
  if (size < 32) return false;
  out.was_deserialized = int8_t(data[0]);
  out.num_x_divs = data[1];
  out.num_y_divs = data[2];
  out.num_colors = data[3];

  size_t expected = 32 + size_t(out.num_x_divs) * 4 + size_t(out.num_y_divs) * 4 + size_t(out.num_colors) * 4;
  if (size < expected) return false;

  auto read_i32 = [](const uint8_t* p) -> int32_t {
    return int32_t(uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24));
  };
  auto read_u32 = [](const uint8_t* p) -> uint32_t {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
  };

  out.padding_left = read_i32(data + 12);
  out.padding_right = read_i32(data + 16);
  out.padding_top = read_i32(data + 20);
  out.padding_bottom = read_i32(data + 24);

  size_t off = 32;
  out.x_divs.resize(out.num_x_divs);
  for (uint8_t i = 0; i < out.num_x_divs; ++i, off += 4) out.x_divs[i] = read_i32(data + off);

  out.y_divs.resize(out.num_y_divs);
  for (uint8_t i = 0; i < out.num_y_divs; ++i, off += 4) out.y_divs[i] = read_i32(data + off);

  out.colors.resize(out.num_colors);
  for (uint8_t i = 0; i < out.num_colors; ++i, off += 4) out.colors[i] = read_u32(data + off);

  return true;
}

bool decode_png(const uint8_t* data, size_t size, PngDecoded& out, bool bounds_only, CodecResult* why) {
  if (EncodedImage::recognizes(data, size)) {
    out.codec = EncodedImage::open(data, size, why);
    if (!out.codec) return false;
    out.width = uint32_t(out.codec->size().width), out.height = uint32_t(out.codec->size().height);
    out.mime = out.codec->mime();
    out.opaque = out.codec->opaque();
    out.origin = out.codec->origin();
    out.color_space = out.codec->color_space();
    return true;
  }
  static const uint8_t kMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (size < 8 || std::memcmp(data, kMagic, 8) != 0) {
    return decode_platform(data, size, out, bounds_only, why);
  }
  if (why) *why = CodecResult::kInvalidInput;

  size_t off = 8;
  uint32_t width = 0, height = 0;
  uint8_t bit_depth = 0, color_type = 0, interlace = 0;
  std::vector<uint8_t> idat;
  bool has_data = false;
  std::vector<uint8_t> plte;
  std::vector<uint8_t> trns;
  PngColors colors;
  bool cut = true;  // until the IEND chunk
  auto refuse = [&](CodecResult reason) {
    if (why) *why = reason;
    return false;
  };

  while (off + 8 <= size) {
    uint32_t len = (uint32_t(data[off]) << 24) | (uint32_t(data[off + 1]) << 16) |
                   (uint32_t(data[off + 2]) << 8) | uint32_t(data[off + 3]);
    off += 4;
    const uint8_t* type = data + off;
    off += 4;
    const uint8_t* chunk_data = data + off;
    if (size - off < size_t(len) + 4) {
      if (std::memcmp(type, "IDAT", 4) == 0) {
        idat.insert(idat.end(), chunk_data, chunk_data + std::min(size_t(len), size - off));
        has_data = true;
      }
      break;
    }

    if (std::memcmp(type, "IHDR", 4) == 0 && len >= 13) {
      width = (uint32_t(chunk_data[0]) << 24) | (uint32_t(chunk_data[1]) << 16) |
              (uint32_t(chunk_data[2]) << 8) | uint32_t(chunk_data[3]);
      height = (uint32_t(chunk_data[4]) << 24) | (uint32_t(chunk_data[5]) << 16) |
               (uint32_t(chunk_data[6]) << 8) | uint32_t(chunk_data[7]);
      bit_depth = chunk_data[8];
      color_type = chunk_data[9];
      interlace = chunk_data[12];
    } else if (std::memcmp(type, "PLTE", 4) == 0) {
      plte.assign(chunk_data, chunk_data + len);
    } else if (std::memcmp(type, "tRNS", 4) == 0) {
      trns.assign(chunk_data, chunk_data + len);
    } else if (std::memcmp(type, "npTc", 4) == 0) {
      // Res_png_9patch::fileToDevice: the file stores the divisions, the paddings and the
      // colours in network byte order; Java and the natives see them in the device's.
      out.nptc_chunk.assign(chunk_data, chunk_data + len);
      if (len >= 32) {
        auto swap = [&](size_t at) {
          if (at + 4 <= out.nptc_chunk.size()) std::reverse(out.nptc_chunk.begin() + std::ptrdiff_t(at),
                                                            out.nptc_chunk.begin() + std::ptrdiff_t(at + 4));
        };
        for (size_t at = 12; at < 28; at += 4) swap(at);  // paddingLeft, Right, Top, Bottom
        size_t words = size_t(chunk_data[1]) + size_t(chunk_data[2]) + size_t(chunk_data[3]);
        for (size_t k = 0; k < words; ++k) swap(32 + 4 * k);  // xDivs, yDivs, colors
        // Res_png_9patch::deserialize, before: an application that reads the chunk itself
        // (Gallery2's NinePatchChunk) refuses one whose first byte is 0.
        auto put = [&](size_t at, size_t value) {
          for (size_t i = 0; i < 4; ++i) out.nptc_chunk[at + i] = uint8_t(value >> (8 * i));
        };
        out.nptc_chunk[0] = 1;                                                        // wasDeserialized
        put(4, 32);                                                                   // xDivsOffset
        put(8, 32 + 4 * size_t(chunk_data[1]));                                       // yDivsOffset
        put(28, 32 + 4 * (size_t(chunk_data[1]) + size_t(chunk_data[2])));            // colorsOffset
        // NinePatchPeeker::readChunk: the length is exactly the serialized size.
        out.has_nptc = len == 32 + 4 * words &&
                       parse_9patch_chunk(out.nptc_chunk.data(), out.nptc_chunk.size(), out.patch);
      }
      if (!out.has_nptc) out.nptc_chunk.clear();
    } else if (std::memcmp(type, "npLb", 4) == 0 && len == 16) {
      out.has_optical = true;
      auto read_i32 = [](const uint8_t* p) -> int32_t {
        return int32_t(uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24));
      };
      out.optical_left = read_i32(chunk_data);
      out.optical_top = read_i32(chunk_data + 4);
      out.optical_right = read_i32(chunk_data + 8);
      out.optical_bottom = read_i32(chunk_data + 12);
    } else if (std::memcmp(type, "npOl", 4) == 0 && len == 24) {
      out.has_outline = true;
      auto read_i32 = [](const uint8_t* p) -> int32_t {
        return int32_t(uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24));
      };
      out.outline_left = read_i32(chunk_data);
      out.outline_top = read_i32(chunk_data + 4);
      out.outline_right = read_i32(chunk_data + 8);
      out.outline_bottom = read_i32(chunk_data + 12);
      std::memcpy(&out.outline_radius, chunk_data + 16, 4);
      out.outline_alpha = read_i32(chunk_data + 20);
    } else if (std::memcmp(type, "IDAT", 4) == 0) {
      idat.insert(idat.end(), chunk_data, chunk_data + len);
      has_data = true;
      if (bounds_only) break;
    } else if (std::memcmp(type, "IEND", 4) == 0) {
      cut = false;
      break;
    } else {
      colors.read(type, chunk_data, len);
    }
    off += len + 4;  // skip data + crc
  }

  if (!has_data && cut) return refuse(CodecResult::kIncompleteInput);
  if (width == 0 || height == 0 || !has_data) return false;
  // PNG specification, table 11.1: the allowed bit depths for each colour type.
  int channels = 0;
  bool depth_ok = false;
  switch (color_type) {
    case 0: channels = 1; depth_ok = bit_depth == 1 || bit_depth == 2 || bit_depth == 4 || bit_depth == 8 || bit_depth == 16; break;
    case 2: channels = 3; depth_ok = bit_depth == 8 || bit_depth == 16; break;
    case 3: channels = 1; depth_ok = bit_depth == 1 || bit_depth == 2 || bit_depth == 4 || bit_depth == 8; break;
    case 4: channels = 2; depth_ok = bit_depth == 8 || bit_depth == 16; break;
    case 6: channels = 4; depth_ok = bit_depth == 8 || bit_depth == 16; break;
    default: return false;
  }
  if (!depth_ok || interlace > 1) return false;
  constexpr uint32_t kMaxSide = 1'000'000;  // PNG_USER_WIDTH_MAX, PNG_USER_HEIGHT_MAX
  if (width > kMaxSide || height > kMaxSide) return false;
  out.opaque = (color_type == 0 || color_type == 2 || color_type == 3) && trns.empty();
  out.gray = color_type == 0 && out.opaque;
  out.deep = bit_depth == 16 && (color_type == 2 || color_type == 6);
  out.color_space = colors.space(color_type == 0 || color_type == 4);
  out.width = width, out.height = height;
  if (bounds_only) return true;
  if (uint64_t(width) * height > (uint64_t(1) << 28)) return refuse(CodecResult::kOutOfMemory);

  const size_t bits_per_pixel = size_t(channels) * bit_depth;
  const size_t bpp = std::max<size_t>(1, bits_per_pixel / 8);  // filter distance in bytes
  auto row_bytes_of = [&](uint32_t w) { return (size_t(w) * bits_per_pixel + 7) / 8; };

  // Adam7 (interlace method 1): x0, y0, dx, dy of the seven passes; method 0 is one pass.
  struct Pass { uint32_t x0, y0, dx, dy; };
  static const Pass kAdam7[7] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                                 {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};
  static const Pass kSingle[1] = {{0, 0, 1, 1}};
  const Pass* passes = interlace ? kAdam7 : kSingle;
  const int pass_count = interlace ? 7 : 1;
  auto pass_size = [&](const Pass& p, uint32_t& pw, uint32_t& ph) {
    pw = width > p.x0 ? (width - p.x0 + p.dx - 1) / p.dx : 0;
    ph = height > p.y0 ? (height - p.y0 + p.dy - 1) / p.dy : 0;
  };

  size_t decompressed_size = 0;
  for (int k = 0; k < pass_count; ++k) {
    uint32_t pw, ph;
    pass_size(passes[k], pw, ph);
    if (pw && ph) decompressed_size += size_t(ph) * (1 + row_bytes_of(pw));
  }
  // What the data inflates to: all the rows, or those before the cut or the error.
  std::vector<uint8_t> raw;
  const bool wrong = !inflate_part(idat, decompressed_size, raw);
  auto stopped = [&] {
    out.pixels_result = wrong || !cut ? CodecResult::kErrorInInput : CodecResult::kIncompleteInput;
    return true;
  };
  out.pixels.assign(size_t(width) * height, out.opaque ? 0xFF000000u : 0u);

  // A sample of a row at bit depth bit_depth, as stored (not scaled).
  auto sample = [&](const uint8_t* row, size_t index) -> uint32_t {
    if (bit_depth == 8) return row[index];
    if (bit_depth == 16) return (uint32_t(row[2 * index]) << 8) | row[2 * index + 1];
    size_t bit = index * bit_depth;
    uint32_t mask = (1u << bit_depth) - 1;
    return (uint32_t(row[bit / 8]) >> (8 - bit_depth - bit % 8)) & mask;
  };
  // Scales a grey or colour sample to 8 bits (libpng: bit replication; 16 bits: high byte).
  auto to8 = [&](uint32_t v) -> uint32_t {
    switch (bit_depth) {
      case 1: return v * 0xFF;
      case 2: return v * 0x55;
      case 4: return v * 0x11;
      case 16: return v >> 8;
      default: return v;
    }
  };
  // tRNS for grey (one 2-byte sample) and RGB (three): that exact colour is transparent.
  const bool key_grey = color_type == 0 && trns.size() >= 2;
  const bool key_rgb = color_type == 2 && trns.size() >= 6;
  auto trns_at = [&](size_t i) { return (uint32_t(trns[2 * i]) << 8) | trns[2 * i + 1]; };

  size_t at = 0;
  for (int k = 0; k < pass_count; ++k) {
    const Pass& p = passes[k];
    uint32_t pw, ph;
    pass_size(p, pw, ph);
    if (!pw || !ph) continue;
    const size_t row_bytes = row_bytes_of(pw);
    std::vector<uint8_t> prev_row(row_bytes, 0);
    std::vector<uint8_t> cur_row(row_bytes, 0);
    for (uint32_t py = 0; py < ph; ++py) {
      if (raw.size() - at < 1 + row_bytes) return stopped();
      const uint8_t* scanline = raw.data() + at;
      at += 1 + row_bytes;
      uint8_t filter = scanline[0];
      const uint8_t* src = scanline + 1;
      for (size_t x = 0; x < row_bytes; ++x) {
        uint8_t a = x >= bpp ? cur_row[x - bpp] : 0;
        uint8_t b = prev_row[x];
        uint8_t c = x >= bpp ? prev_row[x - bpp] : 0;
        uint8_t val = src[x];
        switch (filter) {
          case 0: cur_row[x] = val; break;
          case 1: cur_row[x] = uint8_t(val + a); break;
          case 2: cur_row[x] = uint8_t(val + b); break;
          case 3: cur_row[x] = uint8_t(val + ((a + b) / 2)); break;
          case 4: cur_row[x] = uint8_t(val + paeth(a, b, c)); break;
          default: out.pixels_result = CodecResult::kErrorInInput; return true;
        }
      }
      const uint8_t* row = cur_row.data();
      const uint32_t y = p.y0 + py * p.dy;
      for (uint32_t px = 0; px < pw; ++px) {
        const size_t s = size_t(px) * size_t(channels);
        uint32_t pixel = 0;
        if (color_type == 6) {  // RGBA
          pixel = (to8(sample(row, s + 3)) << 24) | (to8(sample(row, s)) << 16) |
                  (to8(sample(row, s + 1)) << 8) | to8(sample(row, s + 2));
        } else if (color_type == 2) {  // RGB
          uint32_t r = sample(row, s), g = sample(row, s + 1), bl = sample(row, s + 2);
          bool clear = key_rgb && r == trns_at(0) && g == trns_at(1) && bl == trns_at(2);
          pixel = (clear ? 0u : 0xFF000000u) | (to8(r) << 16) | (to8(g) << 8) | to8(bl);
        } else if (color_type == 0) {  // Grey
          uint32_t raw_v = sample(row, s);
          uint32_t v = to8(raw_v);
          bool clear = key_grey && raw_v == trns_at(0);
          pixel = (clear ? 0u : 0xFF000000u) | (v << 16) | (v << 8) | v;
        } else if (color_type == 4) {  // Grey + alpha
          uint32_t v = to8(sample(row, s));
          pixel = (to8(sample(row, s + 1)) << 24) | (v << 16) | (v << 8) | v;
        } else {  // Indexed
          uint32_t idx = sample(row, s);
          if (size_t(idx) * 3 + 2 < plte.size()) {
            uint32_t a = size_t(idx) < trns.size() ? trns[idx] : 0xFF;
            pixel = (a << 24) | (uint32_t(plte[idx * 3]) << 16) | (uint32_t(plte[idx * 3 + 1]) << 8) |
                    uint32_t(plte[idx * 3 + 2]);
          }
        }
        out.pixels[size_t(y) * width + p.x0 + px * p.dx] = pixel;
      }
      prev_row.swap(cur_row);
    }
  }
  return true;
}

// SkSampledCodec::accountForNativeScaling: libjpeg reduces a JPEG by 2, 4 or 8 itself, averaging
// the pixels; what is left of the sample size only skips some.
static int32_t native_reduction(const PngDecoded& d, int32_t& sample) {
  if (d.mime != "image/jpeg") return 1;
  for (int32_t n : {8, 4, 2}) {
    if (sample % n == 0) {
      sample /= n;
      return n;
    }
  }
  return 1;
}

Size sampled_size(const PngDecoded& d, int32_t sample) {
  Size size{int32_t(d.width), int32_t(d.height)};
  if (sample <= 1) return size;
  if (d.codec) {
    const EncodedImage::Size reduced = d.codec->sampled_size(sample);
    return {reduced.width, reduced.height};
  }
  const int32_t n = native_reduction(d, sample);
  return {sampled_dimension((size.w + n - 1) / n, sample), sampled_dimension((size.h + n - 1) / n, sample)};
}

int32_t sample_size_for(const PngDecoded& d, Size& size) {
  const Size whole{int32_t(d.width), int32_t(d.height)};
  auto smaller = [](const Size& a, const Size& b) { return a.w < b.w || a.h < b.h; };
  if (size == whole) return 1;
  if (smaller(whole, size)) return size = whole, 1;
  if (d.codec) {
    const EncodedImage::Size decoded = d.codec->size_to_decode({size.w, size.h});
    return size = {decoded.width, decoded.height}, 1;  // the size alone tells the codec what to do
  }
  int32_t sample = std::min(whole.w / size.w, whole.h / size.h);
  Size computed = sampled_size(d, sample);
  if (computed == size) return sample;
  if (computed == whole || sample == 1) return size = computed, 1;
  if (computed.w > size.w && computed.h > size.h) {
    while (true) {  // a tighter fit
      const Size next = sampled_size(d, sample + 1);
      if (next == size) return sample + 1;
      if (next == computed || smaller(next, size)) return size = computed, sample;
      ++sample;
      computed = next;
    }
  }
  if (!smaller(computed, size)) return size = computed, sample;
  while (sample > 2) {
    const Size bigger = sampled_size(d, sample - 1);
    if (bigger == size || !smaller(bigger, size)) return size = bigger, sample - 1;
    --sample;
  }
  return size = whole, 1;
}

std::vector<uint32_t> sampled_pixels(const PngDecoded& d, int32_t left, int32_t top, int32_t sample, Size size) {
  std::vector<uint32_t> out(size_t(size.w) * size_t(size.h));
  int32_t step = std::max(1, sample);
  const int32_t n = native_reduction(d, step);
  const int32_t w = int32_t(d.width), h = int32_t(d.height);
  const int32_t last_x = (w + n - 1) / n - 1, last_y = (h + n - 1) / n - 1;
  for (int32_t y = 0; y < size.h; ++y) {
    const int32_t sy = std::min(last_y, top / n + step / 2 + y * step);
    uint32_t* row = out.data() + size_t(y) * size_t(size.w);
    for (int32_t x = 0; x < size.w; ++x) {
      const int32_t sx = std::min(last_x, left / n + step / 2 + x * step);
      if (n == 1) {
        row[x] = d.pixels[size_t(sy) * size_t(w) + size_t(sx)];
        continue;
      }
      uint32_t sums[3] = {}, count = 0;
      for (int32_t by = sy * n; by < std::min(h, sy * n + n); ++by) {
        for (int32_t bx = sx * n; bx < std::min(w, sx * n + n); ++bx, ++count) {
          const uint32_t c = d.pixels[size_t(by) * size_t(w) + size_t(bx)];
          sums[0] += (c >> 16) & 0xFF, sums[1] += (c >> 8) & 0xFF, sums[2] += c & 0xFF;
        }
      }
      auto mean = [&](uint32_t sum) { return (sum + count / 2) / count; };
      row[x] = 0xFF000000u | (mean(sums[0]) << 16) | (mean(sums[1]) << 8) | mean(sums[2]);
    }
  }
  return out;
}

SkMatrix origin_matrix(int32_t origin, float w, float h) {
  switch (origin) {
    case 2: return SkMatrix::MakeAll(-1, 0, w, 0, 1, 0, 0, 0, 1);
    case 3: return SkMatrix::MakeAll(-1, 0, w, 0, -1, h, 0, 0, 1);
    case 4: return SkMatrix::MakeAll(1, 0, 0, 0, -1, h, 0, 0, 1);
    case 5: return SkMatrix::MakeAll(0, 1, 0, 1, 0, 0, 0, 0, 1);
    case 6: return SkMatrix::MakeAll(0, -1, w, 1, 0, 0, 0, 0, 1);
    case 7: return SkMatrix::MakeAll(0, -1, w, -1, 0, h, 0, 0, 1);
    case 8: return SkMatrix::MakeAll(0, 1, 0, -1, 0, h, 0, 0, 1);
    default: return SkMatrix::I();
  }
}

}  // namespace aa::bridge
