// android.graphics.ImageDecoder, Bitmap and NinePatch natives (G3, ADR-006 J4),
// each signature checked against the framework.jar of Android 17.
//
// - PNG decoder: IHDR, PLTE, tRNS, IDAT (inflated via miniz), unfiltering
//   (None, Sub, Up, Average, Paeth), every colour type and bit depth (1 to 16)
//   and Adam7 interlacing, into 32-bit ARGB_8888 pixels.
// - 9-patch chunks: npTc (Res_png_9patch layout, padding, stretch divs, colors),
//   npLb (optical insets / layout bounds) and npOl (outlines).
// - Native handles live in bounded handle tables (handles.h):
//   0x110B (Bitmap), 0x110C (NinePatch chunk), 0x110D (ImageDecoder),
//   0x1141 (BitmapRegionDecoder).
// - GIF and WebP: Skia's decoders, as Android (image_animation.h); JPEG, BMP, ICO and HEIF: the
//   platform's (image_codecs.cpp).
// - The three decoders (BitmapFactory, BitmapRegionDecoder, ImageDecoder) share Skia's sizes and
//   sampling (SkAndroidCodec, SkSampledCodec) and draw the remaining scale as HWUI does.
#include "framework-bridge/internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "common/log.h"
#include "dex-engine/jni.h"

#include "framework-bridge/framework_images.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/image_animation.h"
#include "framework-bridge/native_memory.h"
#include "framework-bridge/skia_bridge.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkData.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPixmap.h"
#include "third_party/miniz/miniz.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;

inline uint32_t lo(uint64_t v) { return uint32_t(v & 0xffffffff); }
inline uint32_t hi(uint64_t v) { return uint32_t((v >> 32) & 0xffffffff); }
inline uint32_t float_bits(float f) {
  uint32_t b;
  std::memcpy(&b, &f, 4);
  return b;
}

// -----------------------------------------------------------------------------
// PNG and NinePatch Chunk Data Structures
// -----------------------------------------------------------------------------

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
  bool opaque = false;           // the format has no alpha here (SkCodec::getInfo().isOpaque())
  int32_t origin = 1;            // SkEncodedOrigin, 1 to 8: the EXIF orientation of a JPEG or a WebP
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
  // A GIF or a WebP: `pixels` stays empty, each reading decodes what it asks for (decode_whole,
  // decode_drawn, decode_region).
  std::shared_ptr<EncodedImage> codec;
};

static uint8_t paeth(int a, int b, int c) {
  int p = a + b - c;
  int pa = std::abs(p - a);
  int pb = std::abs(p - b);
  int pc = std::abs(p - c);
  if (pa <= pb && pa <= pc) return uint8_t(a);
  if (pb <= pc) return uint8_t(b);
  return uint8_t(c);
}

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

// The EXIF data of a JPEG (its APP1 segment); a WebP's is read by its codec.
int32_t encoded_origin(const uint8_t* data, size_t size, const std::string& mime) {
  static const uint8_t kExif[6] = {'E', 'x', 'i', 'f', 0, 0};
  auto tiff = [&](size_t at, size_t length) {
    const bool header = length >= 6 && std::memcmp(data + at, kExif, 6) == 0;
    return header ? exif_orientation(data + at + 6, length - 6) : exif_orientation(data + at, length);
  };
  if (mime == "image/jpeg") {
    for (size_t at = 2; at + 4 <= size && data[at] == 0xFF;) {
      const uint8_t marker = data[at + 1];
      if (marker == 0xFF) { ++at; continue; }        // fill byte
      if (marker == 0xDA || marker == 0xD9) break;  // the scan, or the end
      const size_t length = (size_t(data[at + 2]) << 8) | data[at + 3];
      if (length < 2 || at + 2 + length > size) break;
      if (marker == 0xE1 && length >= 8 && std::memcmp(data + at + 4, kExif, 6) == 0) return tiff(at + 4, length - 2);
      at += 2 + length;
    }
  }
  return 1;
}

// `bounds_only`: the size, the MIME type and the nine-patch chunks, without the pixels.
// `why`: SkCodec's reason for a refusal; only GIF and WebP tell a cut file from a wrong one.
bool decode_png(const uint8_t* data, size_t size, PngDecoded& out, bool bounds_only = false,
                CodecResult* why = nullptr) {
  if (EncodedImage::recognizes(data, size)) {
    out.codec = EncodedImage::open(data, size, why);
    if (!out.codec) return false;
    out.width = uint32_t(out.codec->size().width), out.height = uint32_t(out.codec->size().height);
    out.mime = out.codec->mime();
    out.opaque = out.codec->opaque();
    out.origin = out.codec->origin();
    return true;
  }
  static const uint8_t kMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (size < 8 || std::memcmp(data, kMagic, 8) != 0) {
    // The other formats of SkCodec, by the platform's codecs.
    if (why) *why = CodecResult::kUnimplemented;
    DecodedImage image;
    if (!decode_with_platform_codec(data, size, image, bounds_only)) return false;
    out.width = image.width, out.height = image.height;
    out.pixels = std::move(image.pixels);
    out.mime = std::move(image.mime);
    out.opaque = out.mime == "image/jpeg" || out.mime == "image/heif" ||
                 std::all_of(out.pixels.begin(), out.pixels.end(), [](uint32_t c) { return (c >> 24) == 0xFF; });
    out.origin = encoded_origin(data, size, out.mime);
    return true;
  }
  if (why) *why = CodecResult::kInvalidInput;

  size_t off = 8;
  uint32_t width = 0, height = 0;
  uint8_t bit_depth = 0, color_type = 0, interlace = 0;
  std::vector<uint8_t> idat;
  std::vector<uint8_t> plte;
  std::vector<uint8_t> trns;

  while (off + 8 <= size) {
    uint32_t len = (uint32_t(data[off]) << 24) | (uint32_t(data[off + 1]) << 16) |
                   (uint32_t(data[off + 2]) << 8) | uint32_t(data[off + 3]);
    off += 4;
    const uint8_t* type = data + off;
    off += 4;
    if (off + len + 4 > size) return false;
    const uint8_t* chunk_data = data + off;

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
      if (bounds_only) break;
    } else if (std::memcmp(type, "IEND", 4) == 0) {
      break;
    }
    off += len + 4;  // skip data + crc
  }

  if (width == 0 || height == 0 || idat.empty()) return false;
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
  if (width > 0x4000 || height > 0x4000) return false;
  out.opaque = (color_type == 0 || color_type == 2 || color_type == 3) && trns.empty();
  if (bounds_only) {
    out.width = width, out.height = height;
    return true;
  }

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
  std::vector<uint8_t> raw(decompressed_size);
  mz_ulong dest_len = (mz_ulong)decompressed_size;
  int status = mz_uncompress(raw.data(), &dest_len, idat.data(), (mz_ulong)idat.size());
  if (status != MZ_OK || dest_len != decompressed_size) return false;

  out.width = width;
  out.height = height;
  out.pixels.assign(size_t(width) * height, 0);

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
          default: return false;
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

// -----------------------------------------------------------------------------
// Native States and Tables
// -----------------------------------------------------------------------------

struct BitmapState {
  mutable std::mutex lock;
  int32_t width = 0;
  int32_t height = 0;
  int32_t density = 0;
  int32_t config = 5;  // Config.ARGB_8888 (nativeInt: 5)
  bool is_mutable = true;
  bool is_premultiplied = true;
  bool has_alpha = true;
  bool has_mipmap = false;
  int32_t generation_id = 1;
  // Skia's N32 (RGBA bytes), premultiplied unless !is_premultiplied, shared
  // with the canvases that draw into it.
  std::shared_ptr<PixelBuffer> pixels = std::make_shared<PixelBuffer>();
  std::vector<uint8_t> nine_patch_chunk;
  sk_sp<SkColorSpace> color_space;  // sRGB when null
  bool recycled = false;
  // Pixels that processes share (Android's ashmem bitmaps). Once the bitmap is immutable, `shared`
  // holds its pixels as its Config lays them out in memory.
  bool ashmem = false;
  std::shared_ptr<vfs::OpenFile> shared;
  std::shared_ptr<int32_t> shared_fd;  // its descriptor once asked for, closed with the bitmap

  void copy_from(const BitmapState& o) {
    width = o.width;
    height = o.height;
    density = o.density;
    config = o.config;
    is_mutable = o.is_mutable;
    is_premultiplied = o.is_premultiplied;
    has_alpha = o.has_alpha;
    has_mipmap = o.has_mipmap;
    generation_id = o.generation_id;
    pixels = std::make_shared<PixelBuffer>(*o.pixels);
    nine_patch_chunk = o.nine_patch_chunk;
    color_space = o.color_space;
    recycled = o.recycled;
  }

  // The pixels as Skia sees them: sRGB (as Android's bitmaps by default),
  // opaque when they have no alpha.
  SkImageInfo info() const {
    SkAlphaType at = !has_alpha ? kOpaque_SkAlphaType : is_premultiplied ? kPremul_SkAlphaType : kUnpremul_SkAlphaType;
    return SkImageInfo::Make(width, height, kN32_SkColorType, at, SkColorSpace::MakeSRGB());
  }
  SkPixmap pixmap() const { return SkPixmap(info(), pixels->data.data(), size_t(width) * 4); }
  void allocate() { pixels = std::make_shared<PixelBuffer>(PixelBuffer{std::vector<uint32_t>(size_t(width) * size_t(height), 0)}); }
};

// SkColor values (unpremultiplied ARGB, as Java's int colors), as Android's
// GraphicsJNI reads and writes them: kBGRA_8888 unpremultiplied sRGB.
SkImageInfo color_info(int32_t w, int32_t h) {
  return SkImageInfo::Make(w, h, kBGRA_8888_SkColorType, kUnpremul_SkAlphaType, SkColorSpace::MakeSRGB());
}

// The memory layout Android gives a bitmap of this Config (what copyPixelsToBuffer shows); ours is
// always N32. ARGB_4444 bitmaps are made ARGB_8888, as Android's.
SkImageInfo config_info(const BitmapState& b) {
  SkImageInfo info = b.info();
  switch (b.config) {
    case 1: return info.makeColorType(kAlpha_8_SkColorType).makeAlphaType(kPremul_SkAlphaType);
    case 3: return info.makeColorType(kRGB_565_SkColorType).makeAlphaType(kOpaque_SkAlphaType);
    case 6: return info.makeColorType(kRGBA_F16_SkColorType);
    case 8: return info.makeColorType(kRGBA_1010102_SkColorType);
    default: return info;
  }
}

constexpr int32_t kAlpha8 = 1, kRgb565 = 3;  // Bitmap.Config nativeInt
// The Configs that keep less than the colors given.
bool loses_colors(int32_t config) { return config == kAlpha8 || config == kRgb565; }

int32_t bytes_per_pixel(const BitmapState& b) { return config_info(b).bytesPerPixel(); }

// The bytes of a java.nio.Buffer from its position (AutoBufferPointer): at least `size` of them.
uint8_t* buffer_bytes(Runtime& rt, Handle buffer, size_t size, bool writes) {
  if (buffer == kNull) rt.throw_npe("buffer");
  int64_t address = int64_t(rt.call_static("Ljava/nio/NIOAccess;", "getBasePointer", "(Ljava/nio/Buffer;)J", {buffer}));
  if (address != 0) return native_span(rt, address, size, writes).data();
  Handle array = Handle(rt.call_static("Ljava/nio/NIOAccess;", "getBaseArray", "(Ljava/nio/Buffer;)Ljava/lang/Object;", {buffer}));
  int32_t offset = int32_t(rt.call_static("Ljava/nio/NIOAccess;", "getBaseArrayOffset", "(Ljava/nio/Buffer;)I", {buffer}));
  if (array == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;", "buffer");
  auto& data = rt.array(array, "array").data;
  if (offset < 0 || size_t(offset) > data.size() || data.size() - size_t(offset) < size) {
    rt.throw_new("Ljava/lang/RuntimeException;", "Buffer not large enough for pixels");
  }
  return data.data() + offset;
}

// Bitmap_getPixels: the colors of [x, x+w) x [y, y+h) into dst (row stride).
void read_colors(const BitmapState& b, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t* dst, size_t stride) {
  if (w <= 0 || h <= 0) return;
  if (!loses_colors(b.config)) {
    b.pixmap().readPixels(color_info(w, h), dst, stride * 4, x, y);
    return;
  }
  const SkImageInfo info = config_info(b).makeWH(w, h);
  std::vector<uint8_t> kept(info.computeMinByteSize());
  b.pixmap().readPixels(info, kept.data(), info.minRowBytes(), x, y);
  SkPixmap(info, kept.data(), info.minRowBytes()).readPixels(color_info(w, h), dst, stride * 4);
}

// Writes into [x, x+w) x [y, y+h) what `fill` puts into pixels of the bitmap's Config: a color
// loses there what Android's bitmap loses.
void fill_as_config(BitmapState& b, int32_t x, int32_t y, int32_t w, int32_t h,
                    const std::function<void(const SkPixmap&)>& fill) {
  const SkPixmap dst = b.pixmap();
  const SkPixmap part(dst.info().makeWH(w, h), dst.addr(x, y), dst.rowBytes());
  if (!loses_colors(b.config)) return fill(part);
  const SkImageInfo info = config_info(b).makeWH(w, h);
  std::vector<uint8_t> kept(info.computeMinByteSize());
  const SkPixmap as_config(info, kept.data(), info.minRowBytes());
  fill(as_config);
  as_config.readPixels(part);
}

// GraphicsJNI::SetPixels: colors written at (x, y) with the bitmap's format.
void write_colors(BitmapState& b, int32_t x, int32_t y, int32_t w, int32_t h, const uint32_t* src, size_t stride) {
  if (w <= 0 || h <= 0) return;
  const SkPixmap colors(color_info(w, h), src, stride * 4);
  fill_as_config(b, x, y, w, h, [&](const SkPixmap& dst) { colors.readPixels(dst); });
}

struct NinePatchChunkState {
  std::vector<uint8_t> chunk;
  ResPng9Patch patch;
};

struct ImageDecoderState {
  PngDecoded decoded;
};

struct RegionDecoderState {
  PngDecoded decoded;
};

struct ImageTables {
  HandleTable<BitmapState> bitmaps{0x110B};
  HandleTable<NinePatchChunkState> nine_patch_chunks{0x110C};
  HandleTable<ImageDecoderState> decoders{0x110D};
  HandleTable<RegionDecoderState> regions{0x1141};
};

ImageTables& img_tables() {
  static auto* t = new ImageTables;
  return *t;
}

std::shared_ptr<BitmapState> bitmap(Runtime& rt, int64_t h) {
  auto b = img_tables().bitmaps.get(h);
  if (!b) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] Bitmap invalide ou recyclé");
  return b;
}

std::shared_ptr<ImageDecoderState> decoder(Runtime& rt, int64_t h) {
  auto d = img_tables().decoders.get(h);
  if (!d) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] ImageDecoder invalide ou fermé");
  return d;
}

// -----------------------------------------------------------------------------
// Java Helpers
// -----------------------------------------------------------------------------

Handle create_rect(Runtime& rt, int32_t left, int32_t top, int32_t right, int32_t bottom) {
  return construct(rt, "Landroid/graphics/Rect;", "(IIII)V",
                   {uint32_t(left), uint32_t(top), uint32_t(right), uint32_t(bottom)});
}

Handle create_nine_patch_insets(Runtime& rt, int32_t ol, int32_t ot, int32_t oright, int32_t ob,
                                int32_t opt_l, int32_t opt_t, int32_t opt_r, int32_t opt_b,
                                float radius, int32_t alpha, float scale = 1.0f) {
  return construct(rt, "Landroid/graphics/NinePatch$InsetStruct;", "(IIIIIIIIFIF)V",
                   {uint32_t(ol), uint32_t(ot), uint32_t(oright), uint32_t(ob),
                    uint32_t(opt_l), uint32_t(opt_t), uint32_t(opt_r), uint32_t(opt_b),
                    float_bits(radius), uint32_t(alpha), float_bits(scale)});
}

Handle create_bitmap_object(Runtime& rt, int64_t native_ptr, int32_t width, int32_t height, int32_t density,
                            bool premultiplied, Handle nine_patch_chunk, Handle nine_patch_insets) {
  Handle h = construct(rt, "Landroid/graphics/Bitmap;",
                       "(JIIIZ[BLandroid/graphics/NinePatch$InsetStruct;)V",
                       {lo(native_ptr), hi(native_ptr), uint32_t(width), uint32_t(height), uint32_t(density),
                        uint32_t(premultiplied ? 1 : 0), nine_patch_chunk, nine_patch_insets});
  if (h != kNull) {
    if (rt::Object* o = rt.object(h)) {
      if (rt::Field* f = o->klass->declared_field("mNativePtr", "J")) {
        o->fields.at(f->slot) = lo(native_ptr);
        o->fields.at(f->slot + 1) = hi(native_ptr);
      }
      if (nine_patch_chunk != kNull) {
        if (rt::Field* f = o->klass->declared_field("mNinePatchChunk", "[B")) {
          o->fields.at(f->slot) = nine_patch_chunk;
        }
      }
    }
  }
  return h;
}

Handle build_byte_array(Runtime& rt, const std::vector<uint8_t>& vec) {
  if (vec.empty()) return kNull;
  Handle h = rt.new_array("[B", int32_t(vec.size()));
  std::memcpy(rt.array(h, "byte[]").data.data(), vec.data(), vec.size());
  return h;
}

// -----------------------------------------------------------------------------
// NinePatch Natives
// -----------------------------------------------------------------------------

void register_nine_patch(rt::NativeRegistry& r) {
  const char* np = "Landroid/graphics/NinePatch;";

  r.bind(np, "isNinePatchChunk", "([B)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull) return rt::ret_bool(false);
    rt::ArrayObject& arr = rt.array(a.h(0), "byte[]");
    return rt::ret_bool(arr.length >= 32 && arr.data.data()[0] != 0xFF);
  });

  r.bind(np, "validateNinePatchChunk", "([B)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull) rt.throw_new("Ljava/lang/RuntimeException;", "Array too small for chunk.");
    rt::ArrayObject& arr = rt.array(a.h(0), "byte[]");
    auto chunk_state = std::make_shared<NinePatchChunkState>();
    chunk_state->chunk.assign(arr.data.data(), arr.data.data() + arr.length);
    if (!parse_9patch_chunk(chunk_state->chunk.data(), chunk_state->chunk.size(), chunk_state->patch)) {
      rt.throw_new("Ljava/lang/RuntimeException;", "Array too small for chunk.");
    }
    return uint64_t(img_tables().nine_patch_chunks.add(std::move(chunk_state)));
  });

  r.bind(np, "nativeFinalize", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    img_tables().nine_patch_chunks.remove(a.i64(0));
    return 0;
  });

  r.bind(np, "nativeGetTransparentRegion", "(JJLandroid/graphics/Rect;)J",
         [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
}

// -----------------------------------------------------------------------------
// Bitmap Natives
// -----------------------------------------------------------------------------

// A Color long (android.graphics.Color): sRGB as ARGB in the high 32 bits
// (color space id 0), otherwise half-float red, green, blue and a 10-bit
// alpha; the components are taken as sRGB (GraphicsJNI::convertColorLong).
SkColor4f color4f_of_long(int64_t color) {
  uint64_t c = uint64_t(color);
  if ((c & 0x3f) == 0) return SkColor4f::FromColor(SkColor(uint32_t(c >> 32)));
  auto half = [](uint16_t h) {
    int32_t e = (h >> 10) & 0x1f, m = h & 0x3ff;
    float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 0x400), e - 25);
    return (h & 0x8000) ? -v : v;
  };
  return SkColor4f{half(uint16_t(c >> 48)), half(uint16_t(c >> 32)), half(uint16_t(c >> 16)),
                   float((c >> 6) & 0x3ff) / 1023.0f};
}

// ColorSpace.get(ColorSpace.Named.valueOf(name)).
Handle named_color_space(Runtime& rt, const char* name) {
  Handle n = Handle(rt.call_static("Landroid/graphics/ColorSpace$Named;", "valueOf",
                                   "(Ljava/lang/String;)Landroid/graphics/ColorSpace$Named;",
                                   {rt.new_string_utf8(name)}));
  return Handle(rt.call_static("Landroid/graphics/ColorSpace;", "get",
                               "(Landroid/graphics/ColorSpace$Named;)Landroid/graphics/ColorSpace;", {n}));
}

// --- Bitmaps in parcels (Bitmap_writeToParcel, Bitmap_createFromParcel) ---

int32_t install_shared(Runtime& rt, const std::shared_ptr<vfs::OpenFile>& region) {
  try {
    return libcore_vfs().install(region, vfs::kO_RDWR, "/dev/ashmem");
  } catch (const vfs::VfsError& e) {
    throw_errno(rt, "ashmem", e.err);
  }
}

// The bitmap's pixels in a region that other processes can only read, once.
void share_pixels(Runtime& rt, BitmapState& b) {
  if (b.shared) return;
  const SkImageInfo info = config_info(b);
  std::vector<uint8_t> bytes(info.computeMinByteSize());
  b.pixmap().readPixels(info, bytes.data(), info.minRowBytes());
  try {
    b.shared = vfs::shared_memory(bytes.size());
    b.shared->write(0, {bytes.data(), bytes.size()});
    b.shared->set_prot_mask(1);  // PROT_READ (F_SEAL_FUTURE_WRITE)
  } catch (const vfs::VfsError& e) {
    b.shared.reset();
    throw_errno(rt, "ashmem", e.err);
  }
}

constexpr int32_t kBlobInPlace = 0, kBlobAshmem = 1;  // BlobType
constexpr size_t kBlobInPlaceLimit = 12 * 1024, kBlobMaxInPlaceLimit = 1024 * 1024;

uint64_t write_bitmap_to_parcel(Runtime& rt, NativeArgs& a) {
  auto b = bitmap(rt, a.i64(0));
  const Handle parcel = a.h(3);
  if (parcel == kNull) return rt::ret_bool(false);
  std::lock_guard<std::mutex> guard(b->lock);
  const SkImageInfo info = config_info(*b);
  const size_t size = info.computeMinByteSize();
  const bool ashmem = size > kBlobInPlaceLimit && parcel_allows_fds(rt, parcel);
  // In a region the pixels no longer change with the bitmap: immutable there (shouldParcelAsMutable).
  parcel_write_i32(rt, parcel, b->is_mutable && !ashmem);
  parcel_write_i32(rt, parcel, b->config);
  parcel_write_i32(rt, parcel, int32_t(info.alphaType()));
  std::vector<uint8_t> space;
  if (b->color_space && b->config != kAlpha8) {
    sk_sp<SkData> data = b->color_space->serialize();
    space.assign(data->bytes(), data->bytes() + data->size());
  }
  parcel_write_byte_vector(rt, parcel, space);
  parcel_write_i32(rt, parcel, b->width);
  parcel_write_i32(rt, parcel, b->height);
  parcel_write_i32(rt, parcel, a.i32(2));  // density
  const bool own_region = b->ashmem && !b->is_mutable && parcel_allows_fds(rt, parcel);
  if (own_region || ashmem) {
    std::shared_ptr<vfs::OpenFile> region;
    if (own_region) {
      share_pixels(rt, *b);
      region = b->shared;
    } else {
      BitmapState now;
      now.copy_from(*b);
      share_pixels(rt, now);
      region = now.shared;
    }
    parcel_write_i32(rt, parcel, kBlobAshmem);
    parcel_write_i32(rt, parcel, int32_t(size));
    parcel_write_fd(rt, parcel, install_shared(rt, region));
    return rt::ret_bool(true);
  }
  if (size > kBlobMaxInPlaceLimit) rt.throw_new("Ljava/lang/RuntimeException;", "Could not copy bitmap to parcel blob.");
  std::vector<uint8_t> bytes(size);
  b->pixmap().readPixels(info, bytes.data(), info.minRowBytes());
  parcel_write_i32(rt, parcel, kBlobInPlace);
  parcel_write_byte_vector(rt, parcel, bytes);
  return rt::ret_bool(true);
}

std::shared_ptr<BitmapState> read_bitmap_from_parcel(Runtime& rt, Handle parcel) {
  if (parcel == kNull) rt.throw_npe("parcel cannot be null");
  auto bad = [&rt](const std::string& why) { rt.throw_new("Landroid/os/BadParcelableException;", why); };
  bool ok = true;
  auto b = std::make_shared<BitmapState>();
  b->is_mutable = parcel_read_i32(rt, parcel, &ok) != 0;
  b->config = parcel_read_i32(rt, parcel, &ok);
  const int32_t alpha = parcel_read_i32(rt, parcel, &ok);
  const std::vector<uint8_t> space = parcel_read_byte_vector(rt, parcel, &ok);
  b->width = parcel_read_i32(rt, parcel, &ok);
  b->height = parcel_read_i32(rt, parcel, &ok);
  b->density = parcel_read_i32(rt, parcel, &ok);
  const int32_t type = parcel_read_i32(rt, parcel, &ok);
  if (b->config != kAlpha8 && b->config != kRgb565 && b->config != 5 && b->config != 6 && b->config != 8) {
    bad("Bitmap_createFromParcel unknown colortype: " + std::to_string(b->config));
  }
  if (!ok || b->width <= 0 || b->height <= 0 || int64_t(b->width) * b->height > INT32_MAX / 8) {
    bad("Received bad bitmap size: width=" + std::to_string(b->width) + ", height=" + std::to_string(b->height));
  }
  b->has_alpha = alpha != kOpaque_SkAlphaType && b->config != kRgb565;
  b->is_premultiplied = alpha != kUnpremul_SkAlphaType;
  if (!space.empty()) b->color_space = SkColorSpace::Deserialize(space.data(), space.size());
  const SkImageInfo info = config_info(*b);
  const size_t size = info.computeMinByteSize();
  std::vector<uint8_t> bytes;
  if (type == kBlobInPlace) {
    bytes = parcel_read_byte_vector(rt, parcel, &ok);
  } else if (type == kBlobAshmem) {
    const int32_t length = parcel_read_i32(rt, parcel, &ok);
    const int32_t fd = parcel_read_fd(rt, parcel);
    if (length < 0 || size_t(length) < size || fd < 0) bad("Failed to read from Parcel, error=-22");
    bytes.resize(size);
    try {
      if (libcore_vfs().pread(fd, {bytes.data(), size}, 0) != size) ok = false;
      b->shared = libcore_vfs().open_file(fd);
    } catch (const vfs::VfsError&) {
      ok = false;
    }
    b->ashmem = true;
  } else {
    ok = false;
  }
  if (!ok || bytes.size() < size) bad("Failed to read from Parcel, error=-22");
  b->allocate();
  SkPixmap(info, bytes.data(), info.minRowBytes()).readPixels(b->pixmap());
  return b;
}

void register_bitmap(rt::NativeRegistry& r) {
  const char* bm = "Landroid/graphics/Bitmap;";
  static const int64_t bm_free = register_free_function([](int64_t h) { img_tables().bitmaps.remove(h); });

  r.bind(bm, "nativeGetNativeFinalizer", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(bm_free);
  });

  r.bind(bm, "nativeGetNativeNoop", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return 0;
  });

  r.bind(bm, "nativeCreate", "([IIIIIIZJ)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int32_t offset = a.i32(1), stride = a.i32(2), width = a.i32(3), height = a.i32(4);
           int32_t config = a.i32(5);
           bool is_mutable = a.z(6);
           int64_t cs_ptr = a.i64(7);

           if (width <= 0 || height <= 0) {
             rt.throw_new("Ljava/lang/IllegalArgumentException;", "width and height must be > 0");
           }

           auto state = std::make_shared<BitmapState>();
           state->width = width;
           state->height = height;
           state->config = config;
           state->has_alpha = config != kRgb565;
           state->is_mutable = is_mutable;
           state->color_space = skia_color_space(rt, cs_ptr);
           state->allocate();

           if (a.h(0) != kNull) {
             rt::ArrayObject& colors = rt.array(a.h(0), "int[]");
             // Bitmap.createBitmap checked the offset and stride against the array.
             if (offset < 0 || stride < width ||
                 int64_t(offset) + int64_t(stride) * (height - 1) + width > int64_t(colors.length)) {
               rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
             }
             const uint32_t* src = reinterpret_cast<const uint32_t*>(colors.data.data()) + offset;
             write_colors(*state, 0, 0, width, height, src, size_t(stride));
           }

           int64_t handle = img_tables().bitmaps.add(std::move(state));
           return create_bitmap_object(rt, handle, width, height, 0, true, kNull, kNull);
         });

  // Gainmaps (HDR) are not kept: a bitmap never has one. Canvas(Bitmap)
  // clears it before drawing into the bitmap (RippleDrawable's mask).
  r.bind(bm, "nativeSetGainmap", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bitmap(rt, a.i64(0));
    return 0;
  }, S::kPartial, "pas de gainmap (HDR) : ignorée");
  r.bind(bm, "nativeHasGainmap", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bitmap(rt, a.i64(0));
    return rt::ret_bool(false);
  });
  r.bind(bm, "nativeExtractGainmap", "(J)Landroid/graphics/Gainmap;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bitmap(rt, a.i64(0));
    return rt::ret_obj(kNull);
  });

  r.bind(bm, "nativeRowBytes", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    return rt::ret_int(b->width * bytes_per_pixel(*b));
  });

  r.bind(bm, "nativeConfig", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    return rt::ret_int(b->config);
  });

  r.bind(bm, "nativeHasAlpha", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    return rt::ret_bool(b->has_alpha);
  });

  r.bind(bm, "nativeIsPremultiplied", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    return rt::ret_bool(b->is_premultiplied);
  });

  r.bind(bm, "nativeSetPremultiplied", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    b->is_premultiplied = a.z(2);
    return 0;
  });

  r.bind(bm, "nativeSetHasAlpha", "(JZZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    b->has_alpha = a.z(2) && b->config != kRgb565;
    return 0;
  });

  r.bind(bm, "nativeHasMipMap", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    return rt::ret_bool(b->has_mipmap);
  });

  r.bind(bm, "nativeSetHasMipMap", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    b->has_mipmap = a.z(2);
    return 0;
  });

  r.bind(bm, "nativeSameAs", "(JJ)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b1 = bitmap(rt, a.i64(0)), b2 = bitmap(rt, a.i64(2));
    if (b1 == b2) return rt::ret_bool(true);
    std::lock_guard<std::mutex> g1(b1->lock), g2(b2->lock);
    if (b1->width != b2->width || b1->height != b2->height || b1->config != b2->config) {
      return rt::ret_bool(false);
    }
    // The memory may be larger than the image (nativeReconfigure).
    const size_t count = size_t(b1->width) * size_t(b1->height);
    const auto &p1 = b1->pixels->data, &p2 = b2->pixels->data;
    if (p1.size() < count || p2.size() < count) return rt::ret_bool(p1 == p2);
    return rt::ret_bool(std::equal(p1.begin(), p1.begin() + std::ptrdiff_t(count), p2.begin()));
  });

  r.bind(bm, "nativePrepareToDraw", "(J)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });

  r.bind(bm, "nativeGetPixel", "(JII)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    int32_t x = a.i32(2), y = a.i32(3);
    std::lock_guard<std::mutex> guard(b->lock);
    if (x < 0 || x >= b->width || y < 0 || y >= b->height) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "coordinates out of range");
    }
    uint32_t color = 0;
    read_colors(*b, x, y, 1, 1, &color, 1);
    return rt::ret_int(int32_t(color));
  });

  r.bind(bm, "nativeSetPixel", "(JIII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    int32_t x = a.i32(2), y = a.i32(3), color = a.i32(4);
    std::lock_guard<std::mutex> guard(b->lock);
    if (x < 0 || x >= b->width || y < 0 || y >= b->height) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "coordinates out of range");
    }
    uint32_t c = uint32_t(color);
    write_colors(*b, x, y, 1, 1, &c, 1);
    ++b->generation_id;
    return 0;
  });

  r.bind(bm, "nativeGetPixels", "(J[IIIIIII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    if (a.h(2) == kNull) rt.throw_npe("pixels");
    rt::ArrayObject& dst_arr = rt.array(a.h(2), "int[]");
    int32_t offset = a.i32(3), stride = a.i32(4), x = a.i32(5), y = a.i32(6);
    int32_t width = a.i32(7), height = a.i32(8);

    std::lock_guard<std::mutex> guard(b->lock);
    // Bitmap.getPixels checked the rectangle, the offset and the stride.
    if (x < 0 || y < 0 || width < 0 || height < 0 || int64_t(x) + width > b->width ||
        int64_t(y) + height > b->height || offset < 0 || (height > 0 && stride < width) ||
        (height > 0 && int64_t(offset) + int64_t(stride) * (height - 1) + width > int64_t(dst_arr.length))) {
      rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
    }
    read_colors(*b, x, y, width, height, reinterpret_cast<uint32_t*>(dst_arr.data.data()) + offset, size_t(stride));
    return 0;
  });

  // Bitmap_getColor: RGBA_F16 unpremultiplied, in the bitmap's colour space.
  r.bind(bm, "nativeGetColor", "(JII)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    uint64_t color = 0;
    SkImageInfo info = SkImageInfo::Make(1, 1, kRGBA_F16_SkColorType, kUnpremul_SkAlphaType, b->info().refColorSpace());
    b->pixmap().readPixels(info, &color, sizeof color, a.i32(2), a.i32(3));
    return rt::ret_long(int64_t(color));
  });

  // copyPixelsTo/FromBuffer: the pixels as they are in memory for the bitmap's Config, without
  // unpremultiplying (Java checked the buffer's size).
  r.bind(bm, "nativeCopyPixelsToBuffer", "(JLjava/nio/Buffer;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    SkImageInfo info;
    {
      std::lock_guard<std::mutex> guard(b->lock);
      info = config_info(*b);
    }
    uint8_t* out = buffer_bytes(rt, a.h(2), info.computeMinByteSize(), true);
    std::lock_guard<std::mutex> guard(b->lock);
    SkPixmap src = b->pixmap();
    if (info.alphaType() == kOpaque_SkAlphaType) src = SkPixmap(src.info().makeAlphaType(kOpaque_SkAlphaType), src.addr(), src.rowBytes());
    src.readPixels(info, out, info.minRowBytes());
    return 0;
  });
  r.bind(bm, "nativeCopyPixelsFromBuffer", "(JLjava/nio/Buffer;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    SkImageInfo info;
    {
      std::lock_guard<std::mutex> guard(b->lock);
      info = config_info(*b);
    }
    const uint8_t* in = buffer_bytes(rt, a.h(2), info.computeMinByteSize(), false);
    std::lock_guard<std::mutex> guard(b->lock);
    SkPixmap dst = b->pixmap();
    SkPixmap(info, in, info.minRowBytes()).readPixels(dst.info(), dst.writable_addr(), dst.rowBytes());
    ++b->generation_id;
    return 0;
  });

  // SkBitmap::extractAlpha: an ALPHA_8 bitmap, grown by the paint's mask filter; offsetXY says by how much.
  r.bind(bm, "nativeExtractAlpha", "(JJ[I)Landroid/graphics/Bitmap;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    SkPaint paint;
    if (a.i64(2) != 0) paint = skia_paint_of(rt, a.i64(2)).paint;
    SkBitmap alpha;
    SkIPoint offset = {0, 0};
    {
      std::lock_guard<std::mutex> guard(b->lock);
      SkBitmap src;
      src.installPixels(b->pixmap());
      if (!src.extractAlpha(&alpha, a.i64(2) != 0 ? &paint : nullptr, &offset)) {
        rt.throw_new("Ljava/lang/OutOfMemoryError;", "failed to allocate pixels for alpha");
      }
    }
    if (a.h(4) != kNull) {
      rt::ArrayObject& xy = rt.array(a.h(4), "int[]");
      if (xy.length >= 2) {
        const int32_t values[2] = {offset.fX, offset.fY};
        std::memcpy(xy.data.data(), values, sizeof values);
      }
    }
    auto state = std::make_shared<BitmapState>();
    state->width = alpha.width();
    state->height = alpha.height();
    state->config = 1;  // ALPHA_8
    state->allocate();
    SkPixmap dst = state->pixmap();
    alpha.pixmap().readPixels(dst.info(), dst.writable_addr(), dst.rowBytes());
    const int32_t width = state->width, height = state->height;
    return create_bitmap_object(rt, img_tables().bitmaps.add(std::move(state)), width, height, 0, true, kNull, kNull);
  });

  r.bind(bm, "nativeSetPixels", "(J[IIIIIII)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    if (a.h(2) == kNull) rt.throw_npe("pixels");
    rt::ArrayObject& src_arr = rt.array(a.h(2), "int[]");
    int32_t offset = a.i32(3), stride = a.i32(4), x = a.i32(5), y = a.i32(6);
    int32_t width = a.i32(7), height = a.i32(8);

    std::lock_guard<std::mutex> guard(b->lock);
    if (x < 0 || y < 0 || width < 0 || height < 0 || int64_t(x) + width > b->width ||
        int64_t(y) + height > b->height || offset < 0 || (height > 0 && stride < width) ||
        (height > 0 && int64_t(offset) + int64_t(stride) * (height - 1) + width > int64_t(src_arr.length))) {
      rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
    }
    write_colors(*b, x, y, width, height, reinterpret_cast<const uint32_t*>(src_arr.data.data()) + offset,
                 size_t(stride));
    ++b->generation_id;
    return 0;
  });

  r.bind(bm, "nativeGenerationId", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    return rt::ret_int(b->generation_id);
  });

  r.bind(bm, "nativeGetAllocationByteCount", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    // The memory, kept by nativeReconfigure.
    return rt::ret_int(int32_t(b->pixels->data.size() * size_t(bytes_per_pixel(*b))));
  });

  r.bind(bm, "nativeIsImmutable", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    return rt::ret_bool(!b->is_mutable);
  });

  r.bind(bm, "nativeSetImmutable", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    b->is_mutable = false;
    return 0;
  });

  r.bind(bm, "nativeIsSRGB", "(J)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(bm, "nativeIsSRGBLinear", "(J)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(false); });

  // Bitmap_computeColorSpace and GraphicsJNI::getColorSpace: none for ALPHA_8; the named sRGB
  // spaces (their EXTENDED variants for RGBA_F16); else the matching ColorSpace, or a new
  // ColorSpace.Rgb "Unknown" of the same XYZ D50 matrix and transfer function.
  r.bind(bm, "nativeComputeColorSpace", "(J)Landroid/graphics/ColorSpace;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    int32_t config;
    sk_sp<SkColorSpace> space;
    {
      std::lock_guard<std::mutex> guard(b->lock);
      config = b->config, space = b->color_space;
    }
    constexpr int32_t kRgbaF16 = 6;  // Bitmap.Config nativeInt
    if (config == kAlpha8) return kNull;
    sk_sp<SkColorSpace> cs = space ? space : SkColorSpace::MakeSRGB();
    auto named = [&](const char* name) -> uint64_t { return named_color_space(rt, name); };
    sk_sp<SkColorSpace> linear = SkColorSpace::MakeSRGBLinear();
    bool is_linear = SkColorSpace::Equals(cs.get(), linear.get());
    if (config == kRgbaF16) {
      if (cs->isSRGB()) return named("EXTENDED_SRGB");
      if (is_linear) return named("LINEAR_EXTENDED_SRGB");
    } else if (cs->isSRGB()) {
      return named("SRGB");
    } else if (is_linear) {
      return named("LINEAR_SRGB");
    }
    skcms_Matrix3x3 xyz;
    if (!cs->toXYZD50(&xyz)) return kNull;
    skcms_TransferFunction fn;
    cs->transferFn(&fn);
    skcms_TFType type = skcms_TransferFunction_getType(&fn);
    if (type == skcms_TFType_PQish) return named("BT2020_PQ");
    if (type == skcms_TFType_HLGish) return named("BT2020_HLG");
    auto words = [](double v) {
      uint64_t bits;
      std::memcpy(&bits, &v, sizeof bits);
      return std::pair<uint32_t, uint32_t>{uint32_t(bits), uint32_t(bits >> 32)};
    };
    std::vector<uint32_t> args;
    for (float v : {fn.a, fn.b, fn.c, fn.d, fn.e, fn.f, fn.g}) {
      auto [lo_word, hi_word] = words(double(v));
      args.push_back(lo_word), args.push_back(hi_word);
    }
    Handle params = construct(rt, "Landroid/graphics/ColorSpace$Rgb$TransferParameters;", "(DDDDDDD)V", args);
    Handle matrix = rt.new_array("[F", 9);
    // Java's matrix is column-major (GraphicsJNI::getColorSpace).
    float values[9];
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) values[3 * j + i] = xyz.vals[i][j];
    }
    std::memcpy(rt.array(matrix, "float[]").data.data(), values, sizeof values);
    Handle match = Handle(rt.call_static("Landroid/graphics/ColorSpace;", "match",
                                         "([FLandroid/graphics/ColorSpace$Rgb$TransferParameters;)Landroid/graphics/ColorSpace;",
                                         {matrix, params}));
    if (match != kNull) return rt::ret_obj(match);
    return rt::ret_obj(construct(rt, "Landroid/graphics/ColorSpace$Rgb;",
                                 "(Ljava/lang/String;[FLandroid/graphics/ColorSpace$Rgb$TransferParameters;)V",
                                 {rt.new_string_utf8("Unknown"), matrix, params}));
  });

  r.bind(bm, "nativeSetColorSpace", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    sk_sp<SkColorSpace> space = skia_color_space(rt, a.i64(2));
    std::lock_guard<std::mutex> guard(b->lock);
    b->color_space = std::move(space);
    return 0;
  });

  // Bitmap_compress and Bitmap::compress (hwui): JPEG and PNG encoded by the platform, WebP by
  // Skia's encoder and libwebp, then written to the stream through tempStorage. False for an ALPHA_8
  // bitmap, which no format holds sensibly, when the encoder fails, or when the stream throws:
  // SkJavaOutputStream::write clears the exception.
  r.bind(bm, "nativeCompress", "(JIILjava/io/OutputStream;[B)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    int32_t format = a.i32(2), quality = a.i32(3);
    Handle stream = a.h(4), storage = a.h(5);
    // Bitmap.CompressFormat nativeInt; 1 is PNG, 3 WEBP_LOSSY.
    constexpr int32_t kJpeg = 0, kWebp = 2, kWebpLossless = 4;
    if (format < kJpeg || format > kWebpLossless) return rt::ret_bool(false);
    const bool is_webp = format >= kWebp;
    auto alpha = EncodedImage::Alpha::kPremultiplied;
    std::vector<uint32_t> colors;  // the bitmap's own pixels for WebP
    int32_t w, h;
    {
      std::lock_guard<std::mutex> guard(b->lock);
      if (b->recycled || b->config == kAlpha8) return rt::ret_bool(false);
      w = b->width, h = b->height;
      const size_t count = size_t(w) * size_t(h);
      if (is_webp) {
        const std::vector<uint32_t>& own = b->pixels->data;
        if (own.size() < count) return rt::ret_bool(false);
        colors.assign(own.begin(), own.begin() + std::ptrdiff_t(count));
        if (!b->is_premultiplied || !b->has_alpha) alpha = EncodedImage::Alpha::kUnpremultiplied;
      } else {
        colors.resize(count);
        read_colors(*b, 0, 0, w, h, colors.data(), size_t(w));
      }
    }
    std::vector<uint8_t> bytes;
    if (is_webp) {
      // WEBP at 100 is lossless, 75 being the effort.
      const bool lossless = format == kWebpLossless || (format == kWebp && quality >= 100);
      bytes = encode_webp(colors.data(), {w, h}, size_t(w) * 4, alpha,
                          lossless ? WebpCompression::kLossless : WebpCompression::kLossy,
                          format == kWebp && lossless ? 75 : quality);
    } else {
      bytes = encode_with_platform_codec(format == kJpeg ? EncodedFormat::kJpeg : EncodedFormat::kPng, quality, uint32_t(w),
                                         uint32_t(h), colors.data());
    }
    if (bytes.empty()) return rt::ret_bool(false);
    rt::ArrayObject& temp = rt.array(storage, "byte[]");
    size_t cap = temp.length;
    if (cap == 0) return rt::ret_bool(false);
    for (size_t at = 0; at < bytes.size(); at += cap) {
      size_t n = std::min(cap, bytes.size() - at);
      std::memcpy(rt.array(storage, "byte[]").data.data(), bytes.data() + at, n);
      try {
        rt.call_virtual(stream, "write", "([BII)V", {storage, 0, uint32_t(n)});
      } catch (const rt::JavaThrow& thrown) {
        const rt::Object* e = rt.object(thrown.exception);
        log::warn("images", "Bitmap.compress : le flux a levé " + (e ? std::string(e->klass->descriptor) : std::string("?")));
        return rt::ret_bool(false);
      }
    }
    return rt::ret_bool(true);
  });

  r.bind(bm, "nativeRecycle", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    b->pixels = std::make_shared<PixelBuffer>();  // canvases keep the old ones
    b->recycled = true;
    return 0;
  });

  r.bind(bm, "nativeReconfigure", "(JIIIZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    b->width = a.i32(2);
    b->height = a.i32(3);
    b->config = a.i32(4);
    b->is_premultiplied = a.z(5);
    b->has_alpha = b->config != kRgb565;  // validateAlpha
    // The memory is kept when it is large enough, as Android's reconfigure.
    size_t needed = size_t(b->width) * size_t(b->height);
    if (needed > b->pixels->data.size()) b->allocate();
    ++b->generation_id;
    return 0;
  });

  r.bind(bm, "nativeErase", "(JI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    SkColor color = SkColor(uint32_t(a.i32(2)));
    std::lock_guard<std::mutex> guard(b->lock);
    fill_as_config(*b, 0, 0, b->width, b->height, [&](const SkPixmap& p) { p.erase(color); });  // SkBitmap::eraseColor
    ++b->generation_id;
    return 0;
  });

  r.bind(bm, "nativeErase", "(JJJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    SkColor4f color = color4f_of_long(a.i64(4));
    std::lock_guard<std::mutex> guard(b->lock);
    fill_as_config(*b, 0, 0, b->width, b->height, [&](const SkPixmap& p) { p.erase(color); });
    ++b->generation_id;
    return 0;
  });

  r.bind(bm, "nativeCopy", "(JIZ)Landroid/graphics/Bitmap;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto src = bitmap(rt, a.i64(0));
    auto copy = std::make_shared<BitmapState>();
    {
      std::lock_guard<std::mutex> guard(src->lock);
      copy->copy_from(*src);
    }
    // Config.HARDWARE, a texture of the GPU: windows are drawn in software here, and a software
    // canvas refuses such bitmaps. ARGB_8888, as the decoders give for it.
    constexpr int32_t kArgb8888 = 5, kHardware = 7;
    const int32_t config = a.i32(2) == kHardware ? kArgb8888 : a.i32(2);
    if (copy->config != config) {  // bitmapCopyTo
      const auto before = copy->pixels;
      const SkPixmap from = copy->pixmap();
      copy->config = config;
      if (copy->config == kRgb565) copy->has_alpha = false;
      if (loses_colors(copy->config)) {
        copy->allocate();
        fill_as_config(*copy, 0, 0, copy->width, copy->height, [&](const SkPixmap& dst) { from.readPixels(dst); });
      }
    }
    copy->is_mutable = a.z(3);
    int64_t h = img_tables().bitmaps.add(std::move(copy));
    return create_bitmap_object(rt, h, src->width, src->height, src->density, true, kNull, kNull);
  });

  // HardwareRenderer.createHardwareBitmap (Bitmap.createBitmap of a Picture with HARDWARE, icons of
  // Settings and of the launchers): the render node drawn on a transparent bitmap, immutable.
  r.bind("Landroid/graphics/HardwareRenderer;", "nCreateHardwareBitmap", "(JII)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const int32_t width = a.i32(2), height = a.i32(3);
           if (width <= 0 || height <= 0) return kNull;
           auto state = std::make_shared<BitmapState>();
           state->width = width;
           state->height = height;
           state->config = 5;  // ARGB_8888
           state->has_alpha = true;
           state->is_mutable = false;
           state->color_space = SkColorSpace::MakeSRGB();
           state->allocate();
           if (auto canvas = SkCanvas::MakeRasterDirect(state->pixmap().info(), state->pixmap().writable_addr(),
                                                        state->pixmap().rowBytes())) {
             draw_render_node(a.i64(0), canvas.get());
           }
           return create_bitmap_object(rt, img_tables().bitmaps.add(std::move(state)), width, height, 0, true, kNull,
                                       kNull);
         }, rt::ApiStatus::kPartial, "dessinée en ARGB_8888, sans tampon de carte graphique");

  // The same Config, immutable (Bitmap.asShared and the bitmaps of HardwareBuffers use it).
  r.bind(bm, "nativeCopyPreserveInternalConfig", "(J)Landroid/graphics/Bitmap;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto src = bitmap(rt, a.i64(0));
    auto copy = std::make_shared<BitmapState>();
    {
      std::lock_guard<std::mutex> guard(src->lock);
      copy->copy_from(*src);
    }
    copy->is_mutable = false;
    const int32_t width = copy->width, height = copy->height, density = copy->density;
    const bool premultiplied = copy->is_premultiplied;
    return create_bitmap_object(rt, img_tables().bitmaps.add(std::move(copy)), width, height, density, premultiplied, kNull, kNull);
  });

  r.bind(bm, "nativeIsBackedByAshmem", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    return rt::ret_bool(b->ashmem);
  });
  // The descriptor stays the bitmap's.
  r.bind(bm, "nativeGetAshmemFD", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto b = bitmap(rt, a.i64(0));
    std::lock_guard<std::mutex> guard(b->lock);
    if (!b->ashmem || b->is_mutable) return rt::ret_int(-1);
    share_pixels(rt, *b);
    if (!b->shared_fd) {
      b->shared_fd = std::shared_ptr<int32_t>(new int32_t(install_shared(rt, b->shared)), [](int32_t* fd) {
        try {
          libcore_vfs().close(*fd);
        } catch (const vfs::VfsError&) {
        }
        delete fd;
      });
    }
    return rt::ret_int(*b->shared_fd);
  }, S::kPartial, "-1 pour un bitmap partagé encore modifiable");
  // Bitmap_copyAshmem: an immutable copy of the same Config that processes share.
  r.bind(bm, "nativeCopyAshmem", "(J)Landroid/graphics/Bitmap;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto src = bitmap(rt, a.i64(0));
    auto copy = std::make_shared<BitmapState>();
    {
      std::lock_guard<std::mutex> guard(src->lock);
      copy->copy_from(*src);
    }
    copy->ashmem = true;
    copy->is_mutable = false;
    share_pixels(rt, *copy);
    const int32_t width = copy->width, height = copy->height;
    return create_bitmap_object(rt, img_tables().bitmaps.add(std::move(copy)), width, height, -1, true, kNull, kNull);
  });
  r.bind(bm, "nativeCreateEmptyAshmemBitmap", "(IIIJ)Landroid/graphics/Bitmap;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t width = a.i32(0), height = a.i32(1), config = a.i32(2);
    if (width <= 0 || height <= 0 || int64_t(width) * height > INT32_MAX / 4) {
      rt.throw_new("Ljava/lang/OutOfMemoryError;", "");
    }
    auto state = std::make_shared<BitmapState>();
    state->width = width;
    state->height = height;
    state->config = config;
    state->has_alpha = config != kRgb565;
    if (config != kAlpha8) state->color_space = skia_color_space(rt, a.i64(3));
    state->ashmem = true;
    state->allocate();
    return create_bitmap_object(rt, img_tables().bitmaps.add(std::move(state)), width, height, -1, true, kNull, kNull);
  });
  r.bind(bm, "nativeWriteToParcel", "(JILandroid/os/Parcel;)Z", write_bitmap_to_parcel);
  r.bind(bm, "nativeCreateFromParcel", "(Landroid/os/Parcel;J)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           std::shared_ptr<BitmapState> state = read_bitmap_from_parcel(rt, a.h(0));
           const int32_t width = state->width, height = state->height, density = state->density;
           return create_bitmap_object(rt, img_tables().bitmaps.add(std::move(state)), width, height, density, true, kNull, kNull);
         });
  r.bind(bm, "nativeSkipFromParcel", "(Landroid/os/Parcel;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    read_bitmap_from_parcel(rt, a.h(0));
    return 0;
  });
  r.bind(bm, "nativeGetHardwareBuffer", "(J)Landroid/hardware/HardwareBuffer;",
         [](Runtime&, NativeArgs&) -> uint64_t { return kNull; });
}

// -----------------------------------------------------------------------------
// Sizes, sampling and scaling of the decoders (SkAndroidCodec, SkSampledCodec)
// -----------------------------------------------------------------------------

struct Size {
  int32_t w = 0, h = 0;
  bool operator==(const Size&) const = default;
};

bool swaps_sides(int32_t origin) { return origin >= 5; }  // SkEncodedOriginSwapsWidthHeight

// SkCodecPriv::GetSampledDimension.
int32_t sampled_dimension(int32_t size, int32_t sample) { return sample > size ? 1 : size / sample; }

// SkSampledCodec::accountForNativeScaling: libjpeg reduces a JPEG by 2, 4 or 8 itself, averaging
// the pixels; what is left of the sample size only skips some.
int32_t native_reduction(const PngDecoded& d, int32_t& sample) {
  if (d.mime != "image/jpeg") return 1;
  for (int32_t n : {8, 4, 2}) {
    if (sample % n == 0) {
      sample /= n;
      return n;
    }
  }
  return 1;
}

// SkAndroidCodec::getSampledDimensions.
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

// SkAndroidCodec::computeSampleSize: the sample size to decode with before drawing at `size`, which
// becomes the decoded one.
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

// The pixels of the image from (left, top), one in `sample`, as straight colours: SkSampler takes
// the middle one of each group, a JPEG is first averaged (native_reduction).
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

// SkEncodedOriginToMatrix, for a drawing of w x h.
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

// Draws decoded pixels (premultiplied, or opaque when the bitmap is) into the whole bitmap through
// `matrix`, bilinear and in place of what it held (doDecode and ImageDecoder::decode:
// SkBlendMode::kSrc, SkFilterMode::kLinear).
void draw_decoded(BitmapState& b, const std::vector<uint32_t>& source, Size size, const SkMatrix& matrix) {
  const SkAlphaType alpha = b.has_alpha ? kPremul_SkAlphaType : kOpaque_SkAlphaType;
  const SkImageInfo from = SkImageInfo::Make(size.w, size.h, kN32_SkColorType, alpha, SkColorSpace::MakeSRGB());
  const SkImageInfo to = from.makeWH(b.width, b.height);
  const bool direct = !b.has_alpha || b.is_premultiplied;
  std::vector<uint32_t> drawn(direct ? 0 : size_t(b.width) * size_t(b.height));
  uint32_t* target = direct ? b.pixels->data.data() : drawn.data();
  {
    std::unique_ptr<SkCanvas> canvas = SkCanvas::MakeRasterDirect(to, target, size_t(b.width) * 4);
    SkPaint paint;
    paint.setBlendMode(SkBlendMode::kSrc);
    canvas->setMatrix(matrix);
    canvas->drawImage(SkImages::RasterFromPixmap(SkPixmap(from, source.data(), size_t(size.w) * 4), nullptr, nullptr),
                      0, 0, SkSamplingOptions(SkFilterMode::kLinear), &paint);
  }
  if (!direct) {
    SkPixmap unpremultiplied = b.pixmap();
    SkPixmap(to, drawn.data(), size_t(b.width) * 4)
        .readPixels(unpremultiplied.info(), unpremultiplied.writable_addr(), unpremultiplied.rowBytes(), 0, 0);
  }
}

// Whether a codec left an image to show (complete, or up to where the file is cut or wrong).
bool partly_decoded(CodecResult r) {
  return r == CodecResult::kSuccess || r == CodecResult::kIncompleteInput || r == CodecResult::kErrorInInput;
}

// Bitmap::computeAllocationSize: no bitmap takes more than INT32_MAX bytes.
bool allocatable(Size size) { return int64_t(size.w) * size.h <= INT32_MAX / 4; }

// The first image decoded at `size`, that of the bitmap, straight into it.
CodecResult decode_whole(const PngDecoded& d, int32_t sample, Size size, BitmapState& b) {
  if (d.codec) {
    return d.codec->decode(0, {size.w, size.h},
                           b.is_premultiplied ? EncodedImage::Alpha::kPremultiplied : EncodedImage::Alpha::kUnpremultiplied,
                           b.pixels->data.data(), size_t(size.w) * 4);
  }
  const std::vector<uint32_t> colors = sampled_pixels(d, 0, 0, sample, size);
  write_colors(b, 0, 0, size.w, size.h, colors.data(), size_t(size.w));
  return CodecResult::kSuccess;
}

// The first image decoded at `size`, then drawn into the bitmap through `matrix`.
CodecResult decode_drawn(const PngDecoded& d, int32_t sample, Size size, BitmapState& b, const SkMatrix& matrix) {
  std::vector<uint32_t> source(size_t(size.w) * size_t(size.h));
  CodecResult result = CodecResult::kSuccess;
  if (d.codec) {
    result = d.codec->decode(0, {size.w, size.h}, EncodedImage::Alpha::kPremultiplied, source.data(), size_t(size.w) * 4);
    if (!partly_decoded(result)) return result;
  } else {
    const std::vector<uint32_t> colors = sampled_pixels(d, 0, 0, sample, size);
    const SkAlphaType alpha = b.has_alpha ? kPremul_SkAlphaType : kOpaque_SkAlphaType;
    SkPixmap(color_info(size.w, size.h), colors.data(), size_t(size.w) * 4)
        .readPixels(SkImageInfo::Make(size.w, size.h, kN32_SkColorType, alpha, SkColorSpace::MakeSRGB()), source.data(),
                    size_t(size.w) * 4, 0, 0);
  }
  draw_decoded(b, source, size, matrix);
  return result;
}

// -----------------------------------------------------------------------------
// ImageDecoder Natives
// -----------------------------------------------------------------------------

// ImageDecoder.cpp's throw_exception, with ImageDecoder$DecodeException's error codes.
constexpr int32_t kSourceIncomplete = 2, kSourceMalformedData = 3;
[[noreturn]] void throw_decode_exception(Runtime& rt, int32_t error, const std::string& message, Handle source) {
  rt::GlobalRef keep_source(rt, source);
  rt::GlobalRef text(rt, rt.new_string_utf8(message));
  throw rt::JavaThrow{construct(rt, "Landroid/graphics/ImageDecoder$DecodeException;",
                                "(ILjava/lang/String;Ljava/lang/Throwable;Landroid/graphics/ImageDecoder$Source;)V",
                                {uint32_t(error), text.get(), kNull, source})};
}

Handle build_decoder_instance(Runtime& rt, std::shared_ptr<ImageDecoderState> dec) {
  int64_t handle = img_tables().decoders.add(dec);

  Handle padding_rect = kNull;
  if (dec->decoded.has_nptc) {
    padding_rect = create_rect(rt, dec->decoded.patch.padding_left, dec->decoded.patch.padding_top,
                               dec->decoded.patch.padding_right, dec->decoded.patch.padding_bottom);
  }

  Handle mime_type = rt.new_string_utf8(dec->decoded.mime);
  Handle instance = construct(rt, "Landroid/graphics/ImageDecoder;",
                              "(JIIZZLjava/lang/String;Landroid/graphics/ColorSpace;Landroid/graphics/Rect;)V",
                              {lo(handle), hi(handle),
                               swaps_sides(dec->decoded.origin) ? dec->decoded.height : dec->decoded.width,
                               swaps_sides(dec->decoded.origin) ? dec->decoded.width : dec->decoded.height,
                               dec->decoded.codec && dec->decoded.codec->animated() ? 1u : 0u,
                               uint32_t(dec->decoded.has_nptc ? 1 : 0),
                               mime_type, kNull, padding_rect});

  rt::Class* cls = rt.find_class("Landroid/graphics/ImageDecoder;");
  rt::Object* obj = rt.object(instance);
  if (obj) {
    if (rt::Field* f = cls->declared_field("mNativePtr", "J")) {
      obj->fields.at(f->slot) = lo(handle);
      obj->fields.at(f->slot + 1) = hi(handle);
    }
    if (dec->decoded.has_nptc) {
      if (rt::Field* f = cls->declared_field("mNinePatchChunk", "[B")) {
        obj->fields.at(f->slot) = build_byte_array(rt, dec->decoded.nptc_chunk);
      }
    }
    if (dec->decoded.has_optical) {
      if (rt::Field* f = cls->declared_field("mOpticalInsets", "Landroid/graphics/Rect;")) {
        obj->fields.at(f->slot) = create_rect(rt, dec->decoded.optical_left, dec->decoded.optical_top,
                                              dec->decoded.optical_right, dec->decoded.optical_bottom);
      }
    }
    if (dec->decoded.has_outline) {
      if (rt::Field* f = cls->declared_field("mOutlineInsets", "Landroid/graphics/Rect;")) {
        obj->fields.at(f->slot) = create_rect(rt, dec->decoded.outline_left, dec->decoded.outline_top,
                                              dec->decoded.outline_right, dec->decoded.outline_bottom);
      }
      if (rt::Field* f = cls->declared_field("mOutlineRadius", "F")) {
        obj->fields.at(f->slot) = float_bits(dec->decoded.outline_radius);
      }
      if (rt::Field* f = cls->declared_field("mOutlineAlpha", "I")) {
        obj->fields.at(f->slot) = uint32_t(dec->decoded.outline_alpha);
      }
    }
  }
  return instance;
}

// ImageDecoder_nDecodeBitmap. The flags are those decodeBitmapInternal builds in this framework.jar
// (the public source passes them one by one). Not honoured: ALPHA_8, RGB_565 and RGBA_F16 results
// (kAsAlphaMask, kLowRam, kExtended) and the HARDWARE configuration, all given as ARGB_8888.
Handle image_decoder_bitmap(Runtime& rt, const std::shared_ptr<ImageDecoderState>& dec, Handle java_decoder,
                            Size target, Handle crop, int32_t flags, int64_t allocation_limit) {
  constexpr int32_t kPostProcess = 0x8, kMutable = 0x20, kUnpremultiplied = 0x40;
  const PngDecoded& d = dec->decoded;
  auto illegal_state = [&](const char* message) { rt.throw_new("Ljava/lang/IllegalStateException;", message); };
  if (target.w <= 0 || target.h <= 0) illegal_state("Could not scale to target size!");
  if (d.codec && !d.codec->can_decode()) illegal_state("[AnyAndroid] ImageDecoder déjà pris par un AnimatedImageDrawable");
  const Size upright = swaps_sides(d.origin) ? Size{target.h, target.w} : target;  // in the file's orientation
  Size decoded = upright;
  const int32_t sample = sample_size_for(d, decoded);
  const bool scale = decoded != upright;
  if ((flags & kUnpremultiplied) && !d.opaque && scale) illegal_state("Cannot scale unpremultiplied pixels!");
  int32_t left = 0, top = 0;
  Size out = target;
  if (crop != kNull) {
    rt::Object* o = rt.object(crop);
    auto side = [&](const char* name) { return int32_t(o->fields.at(o->klass->declared_field(name, "I")->slot)); };
    const int32_t right = side("right"), bottom = side("bottom");
    left = side("left"), top = side("top");
    if (left < 0 || top < 0 || left >= right || top >= bottom || right > target.w || bottom > target.h) {
      illegal_state("Invalid crop rect!");
    }
    out = {right - left, bottom - top};
  }
  const uint64_t bytes = uint64_t(out.w) * uint64_t(out.h) * 4;
  const std::string dimensions = std::to_string(out.w) + " x " + std::to_string(out.h);
  if (allocation_limit != 0 && !allocatable(out)) {
    rt.throw_new("Ljava/io/IOException;", "Error calculating bitmap allocation size with dimensions " + dimensions);
  }
  if (!allocatable(out)) {
    rt.throw_new("Ljava/lang/OutOfMemoryError;", "OOM allocating Bitmap with dimensions " + dimensions);
  }
  if (allocation_limit > 0 && bytes > uint64_t(allocation_limit)) {
    rt.throw_new("Ljava/io/IOException;", "Size (" + std::to_string(bytes) + ") exceeds allocation limit (" +
                                              std::to_string(allocation_limit) + ")");
  }
  auto state = std::make_shared<BitmapState>();
  state->width = out.w, state->height = out.h;
  state->has_alpha = !d.opaque;
  state->is_premultiplied = !(flags & kUnpremultiplied);
  state->allocate();
  CodecResult decoding;
  if (scale || d.origin != 1 || crop != kNull) {
    SkMatrix matrix = SkMatrix::Translate(float(-left), float(-top));
    matrix.preConcat(origin_matrix(d.origin, float(target.w), float(target.h)));
    if (scale) matrix.preScale(float(upright.w) / float(decoded.w), float(upright.h) / float(decoded.h));
    decoding = decode_drawn(d, sample, decoded, *state, matrix);
  } else {
    decoding = decode_whole(d, sample, decoded, *state);
  }
  if (!partly_decoded(decoding)) {
    rt.throw_new("Ljava/io/IOException;", std::string("getPixels failed with error ") + codec_result_text(decoding));
  }
  if (decoding != CodecResult::kSuccess) {
    // The application's OnPartialImageListener takes the image as it is, or this throws.
    rt::Object* o = rt.object(java_decoder);
    rt::Method* method = o->klass->declared_method("onPartialImage", "(ILjava/lang/Throwable;)V");
    const uint32_t args[] = {
        java_decoder, uint32_t(decoding == CodecResult::kIncompleteInput ? kSourceIncomplete : kSourceMalformedData),
        kNull};
    rt.invoke(method, args, 3);
  }
  const bool post_process = (flags & kPostProcess) != 0;
  Handle chunk = kNull, insets = kNull;
  rt::GlobalRef keep_chunk(rt, kNull);
  if (!post_process && d.has_nptc) {
    state->nine_patch_chunk = d.nptc_chunk;
    chunk = build_byte_array(rt, d.nptc_chunk);
    keep_chunk = rt::GlobalRef(rt, chunk);
  }
  if (!post_process && (d.has_optical || d.has_outline)) {
    insets = create_nine_patch_insets(rt, d.outline_left, d.outline_top, d.outline_right, d.outline_bottom,
                                      d.optical_left, d.optical_top, d.optical_right, d.optical_bottom,
                                      d.outline_radius, d.outline_alpha);
  }
  state->is_mutable = post_process || (flags & kMutable);
  Handle result = create_bitmap_object(rt, img_tables().bitmaps.add(state), out.w, out.h, -1,
                                       !(flags & kUnpremultiplied), chunk, insets);
  if (post_process) {
    rt::GlobalRef keep(rt, result);
    Handle canvas = construct(rt, "Landroid/graphics/Canvas;", "(Landroid/graphics/Bitmap;)V", {result});
    const int32_t format = post_process_and_release(rt, java_decoder, canvas);
    constexpr int32_t kUnknown = 0, kTranslucent = -3, kOpaque = -1;  // PixelFormat
    if (format != kUnknown && format != kTranslucent && format != kOpaque) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "invalid return from postProcess: " + std::to_string(format));
    }
    std::lock_guard<std::mutex> guard(state->lock);
    if (format != kUnknown) state->has_alpha = format == kTranslucent;
    state->is_mutable = (flags & kMutable) != 0;
  }
  return result;
}

// native_create.
Handle new_image_decoder(Runtime& rt, const uint8_t* data, size_t size, Handle source) {
  auto dec = std::make_shared<ImageDecoderState>();
  CodecResult why = CodecResult::kInvalidInput;
  if (!decode_png(data, size, dec->decoded, false, &why)) {
    if (why == CodecResult::kIncompleteInput) throw_decode_exception(rt, kSourceIncomplete, "", source);
    throw_decode_exception(rt, kSourceMalformedData,
                           std::string("Failed to create image decoder with message '") + codec_result_text(why) + "'",
                           source);
  }
  return build_decoder_instance(rt, dec);
}

void register_image_decoder(rt::NativeRegistry& r) {
  const char* id = "Landroid/graphics/ImageDecoder;";

  r.bind(id, "nClose", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    img_tables().decoders.remove(a.i64(0));
    return 0;
  });

  r.bind(id, "nCreate", "(JZLandroid/graphics/ImageDecoder$Source;)Landroid/graphics/ImageDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int64_t asset_handle = a.i64(0);
           const auto* bytes = asset_data(asset_handle);
           if (!bytes) {
             rt.throw_new("Ljava/io/IOException;", "nativeAsset invalide ou introuvable");
           }
           return new_image_decoder(rt, bytes->data(), bytes->size(), a.h(3));
         });

  r.bind(id, "nCreate", "([BIIZLandroid/graphics/ImageDecoder$Source;)Landroid/graphics/ImageDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) rt.throw_npe("data");
           rt::ArrayObject& arr = rt.array(a.h(0), "byte[]");
           int32_t offset = a.i32(1), length = a.i32(2);
           if (offset < 0 || length < 0 || size_t(offset + length) > arr.data.size()) {
             rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "nCreate byte[]");
           }
           return new_image_decoder(rt, arr.data.data() + offset, size_t(length), a.h(4));
         });

  r.bind(id, "nCreate", "(Ljava/nio/ByteBuffer;IIZLandroid/graphics/ImageDecoder$Source;)Landroid/graphics/ImageDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) rt.throw_npe("buffer");
           rt::Object& buf = rt.nonnull(a.h(0), "ByteBuffer");
           int32_t pos = a.i32(1), limit = a.i32(2);
           if (limit <= pos) rt.throw_new("Ljava/io/IOException;", "buffer vide");

           // If direct buffer, address is stored in fields
           rt::Field* addr_f = buf.klass->declared_field("address", "J");
           if (addr_f) {
             uint64_t addr = uint64_t(buf.fields.at(addr_f->slot)) |
                             (uint64_t(buf.fields.at(addr_f->slot + 1)) << 32);
             if (addr != 0) {
               auto span = native_span(rt, int64_t(addr) + pos, size_t(limit - pos));
               return new_image_decoder(rt, span.data(), span.size(), a.h(4));
             }
           }
           rt.throw_new("Ljava/io/IOException;", "ByteBuffer non supporté pour ImageDecoder");
         });

  r.bind(id, "nCreate", "(Ljava/io/FileDescriptor;JZLandroid/graphics/ImageDecoder$Source;)Landroid/graphics/ImageDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           int32_t fd = fd_of(rt, a.h(0));
           int64_t len = a.i64(1);
           if (len <= 0) len = int64_t(fstat_fd(fd).size);
           std::vector<uint8_t> data;
           data.resize(size_t(len));
           size_t read_bytes = read_fd(fd, std::span<uint8_t>(data));
           data.resize(read_bytes);
           return new_image_decoder(rt, data.data(), data.size(), a.h(4));
         });

  r.bind(id, "nCreate", "(Ljava/io/InputStream;[BZLandroid/graphics/ImageDecoder$Source;)Landroid/graphics/ImageDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) rt.throw_npe("is");
           rt::Object& is_obj = rt.nonnull(a.h(0), "InputStream");

           // Fast path: AssetInputStream has native asset handle in mAsset
           if (rt::Field* f_asset = is_obj.klass->declared_field("mAsset", "J")) {
             int64_t h_asset = int64_t(uint64_t(is_obj.fields.at(f_asset->slot)) |
                                       (uint64_t(is_obj.fields.at(f_asset->slot + 1)) << 32));
             if (h_asset != 0) {
               const auto* bytes = asset_data(h_asset);
               if (bytes) {
                 return new_image_decoder(rt, bytes->data(), bytes->size(), a.h(3));
               }
             }
           }

           // Fallback: read from InputStream using a temporary buffer
           std::vector<uint8_t> all_bytes;
           Handle temp_arr = rt.new_array("[B", 16384);
           while (true) {
             uint64_t res = rt.call_virtual(a.h(0), "read", "([B)I", {temp_arr});
             int32_t count = int32_t(res);
             if (count <= 0) break;
             auto& arr = rt.array(temp_arr, "byte[]");
             all_bytes.insert(all_bytes.end(), arr.data.data(), arr.data.data() + count);
           }
           return new_image_decoder(rt, all_bytes.data(), all_bytes.size(), a.h(3));
         });

  r.bind(id, "nDecodeBitmap",
         "(JLandroid/graphics/ImageDecoder;IILandroid/graphics/Rect;IIJJ)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           return image_decoder_bitmap(rt, decoder(rt, a.i64(0)), a.h(2), {a.i32(3), a.i32(4)}, a.h(5), a.i32(7),
                                       a.i64(10));
         });

  r.bind(id, "nGetSampledSize", "(JI)Landroid/util/Size;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto dec = decoder(rt, a.i64(0));
    int32_t sample = a.i32(2);
    const Size size = sampled_size(dec->decoded, sample);
    const bool swap = swaps_sides(dec->decoded.origin);
    return construct(rt, "Landroid/util/Size;", "(II)V",
                     {uint32_t(swap ? size.h : size.w), uint32_t(swap ? size.w : size.h)});
  });
}

// --- BitmapFactory (BitmapFactory.cpp, doDecode) --------------------------------------------
// PNG by our decoder, GIF and WebP by Skia's, JPEG, BMP, ICO and HEIF by the platform's
// (image_codecs.cpp); any other format decodes to null, as doDecode returns
// for an image no codec recognizes. Options: inJustDecodeBounds, inSampleSize, inScaled with
// inDensity, inTargetDensity and inScreenDensity, inMutable, inPremultiplied, inBitmap; out* fields
// as doDecode sets them. The pixels are always ARGB_8888 (inPreferredConfig is not honoured) and
// sRGB (inPreferredColorSpace neither).

int32_t opt_int(Runtime& rt, Handle options, const char* name) {
  if (options == kNull) return 0;
  rt::Object* o = rt.object(options);
  rt::Field* f = o->klass->declared_field(name, "I");
  return f ? int32_t(o->fields.at(f->slot)) : 0;
}

bool opt_bool(Runtime& rt, Handle options, const char* name) {
  if (options == kNull) return false;
  rt::Object* o = rt.object(options);
  rt::Field* f = o->klass->declared_field(name, "Z");
  return f && (o->fields.at(f->slot) & 0xFF) != 0;
}

void opt_set(Runtime& rt, Handle options, const char* name, const char* sig, uint32_t value) {
  if (options == kNull) return;
  rt::Object* o = rt.object(options);
  if (rt::Field* f = o->klass->declared_field(name, sig)) o->fields.at(f->slot) = value;
}

void set_rect(Runtime& rt, Handle rect, int32_t l, int32_t t, int32_t r, int32_t b) {
  if (rect == kNull) return;
  rt::Object* o = rt.object(rect);
  const std::pair<const char*, int32_t> sides[] = {{"left", l}, {"top", t}, {"right", r}, {"bottom", b}};
  for (const auto& [name, v] : sides) {
    if (rt::Field* f = o->klass->declared_field(name, "I")) o->fields.at(f->slot) = uint32_t(v);
  }
}

// NinePatchPeeker::scale (little-endian serialized chunk).
void scale_nine_patch(std::vector<uint8_t>& chunk, float scale, int32_t width, int32_t height) {
  if (chunk.size() < 32) return;
  auto rd = [&](size_t off) {
    return int32_t(uint32_t(chunk[off]) | (uint32_t(chunk[off + 1]) << 8) | (uint32_t(chunk[off + 2]) << 16) |
                   (uint32_t(chunk[off + 3]) << 24));
  };
  auto wr = [&](size_t off, int32_t v) {
    for (int i = 0; i < 4; ++i) chunk[off + size_t(i)] = uint8_t(uint32_t(v) >> (8 * i));
  };
  auto sc = [&](int32_t v) { return int32_t(float(v) * scale + 0.5f); };
  for (size_t off = 12; off < 28; off += 4) wr(off, sc(rd(off)));
  size_t nx = chunk[1], ny = chunk[2];
  if (chunk.size() < 32 + 4 * (nx + ny)) return;
  auto scale_divs = [&](size_t first, size_t count, int32_t max) {
    if (count == 0) return;
    for (size_t i = 0; i < count; ++i) {
      int32_t v = sc(rd(first + 4 * i));
      if (i > 0 && v == rd(first + 4 * (i - 1))) ++v;  // avoid collisions
      wr(first + 4 * i, v);
    }
    if (rd(first + 4 * (count - 1)) <= max) return;
    // Divisions put outside the bitmap slide inward.
    int32_t available = max;
    for (size_t i = count; i-- > 0;) {
      wr(first + 4 * i, available);
      if (i == 0 || available > rd(first + 4 * (i - 1))) break;
      available = available - 1;
    }
  };
  // One pixel less than the size: a last division of size 0 is not drawn.
  scale_divs(32, nx, width - 1);
  scale_divs(32 + 4 * nx, ny, height - 1);
}

Handle opt_object(Runtime& rt, Handle options, const char* name, const char* sig) {
  if (options == kNull) return kNull;
  rt::Object* o = rt.object(options);
  rt::Field* f = o->klass->declared_field(name, sig);
  return f ? Handle(o->fields.at(f->slot)) : kNull;
}

void reset_outputs(Runtime& rt, Handle options) {
  opt_set(rt, options, "outWidth", "I", uint32_t(-1));
  opt_set(rt, options, "outHeight", "I", uint32_t(-1));
  opt_set(rt, options, "outMimeType", "Ljava/lang/String;", kNull);
  opt_set(rt, options, "outConfig", "Landroid/graphics/Bitmap$Config;", kNull);
  opt_set(rt, options, "outColorSpace", "Landroid/graphics/ColorSpace;", kNull);
}

void set_outputs(Runtime& rt, Handle options, Size size, const std::string& mime) {
  if (options == kNull) return;
  opt_set(rt, options, "outWidth", "I", uint32_t(size.w));
  opt_set(rt, options, "outHeight", "I", uint32_t(size.h));
  opt_set(rt, options, "outMimeType", "Ljava/lang/String;", rt.new_string_utf8(mime));
  opt_set(rt, options, "outConfig", "Landroid/graphics/Bitmap$Config;",
          uint32_t(rt.call_static("Landroid/graphics/Bitmap$Config;", "nativeToConfig",
                                  "(I)Landroid/graphics/Bitmap$Config;", {5 /* ARGB_8888 */})));
  opt_set(rt, options, "outColorSpace", "Landroid/graphics/ColorSpace;", named_color_space(rt, "SRGB"));
}

// bitmap::reinitBitmap: the Java Bitmap takes the size and the premultiplication of its memory.
void reinit_bitmap(Runtime& rt, Handle java_bitmap, Size size, bool premultiplied) {
  rt.call_virtual(java_bitmap, "reinit", "(IIZ)V", {uint32_t(size.w), uint32_t(size.h), premultiplied ? 1u : 0u});
}

uint64_t decode_bitmap(Runtime& rt, const uint8_t* data, size_t size, Handle padding, Handle options,
                       int64_t in_bitmap) {
  reset_outputs(rt, options);
  const int32_t sample = std::max(1, opt_int(rt, options, "inSampleSize"));
  const bool bounds_only = opt_bool(rt, options, "inJustDecodeBounds");
  const bool is_mutable = opt_bool(rt, options, "inMutable");
  const bool premultiplied = options == kNull || opt_bool(rt, options, "inPremultiplied");
  float scale = 1.0f;
  if (opt_bool(rt, options, "inScaled")) {
    int32_t density = opt_int(rt, options, "inDensity"), target = opt_int(rt, options, "inTargetDensity"),
            screen = opt_int(rt, options, "inScreenDensity");
    if (density != 0 && target != 0 && density != screen) scale = float(target) / float(density);
  }
  PngDecoded dec;
  if (!decode_png(data, size, dec, bounds_only)) return kNull;
  const Size decoded = sampled_size(dec, sample);
  set_outputs(rt, options, decoded, dec.mime);  // before the density's scale, as doDecode
  if (bounds_only) return kNull;
  Size out = decoded;
  if (scale != 1.0f) out = {int32_t(float(out.w) * scale + 0.5f), int32_t(float(out.h) * scale + 0.5f)};
  if (out.w <= 0 || out.h <= 0 || !allocatable(decoded) || !allocatable(out)) return kNull;
  std::vector<uint8_t> chunk = dec.nptc_chunk;
  if (dec.has_nptc) {
    if (scale != 1.0f) scale_nine_patch(chunk, scale, out.w, out.h);
    int32_t l = dec.patch.padding_left, r = dec.patch.padding_right, t = dec.patch.padding_top,
            b = dec.patch.padding_bottom;
    if (scale != 1.0f) {
      auto sc = [&](int32_t v) { return int32_t(float(v) * scale + 0.5f); };
      l = sc(l), r = sc(r), t = sc(t), b = sc(b);
    }
    set_rect(rt, padding, l, t, r, b);
  } else {
    set_rect(rt, padding, -1, -1, -1, -1);
  }

  // inBitmap: its memory holds the result when it is mutable and large enough; an immutable one is
  // ignored, a smaller one refused (BitmapFactory then throws IllegalArgumentException).
  Handle reused = opt_object(rt, options, "inBitmap", "Landroid/graphics/Bitmap;");
  std::shared_ptr<BitmapState> bm;
  if (reused != kNull) {
    bm = bitmap(rt, in_bitmap);
    std::lock_guard<std::mutex> guard(bm->lock);
    if (!bm->is_mutable) reused = kNull;
    else if (bm->pixels->data.size() < size_t(out.w) * size_t(out.h)) return kNull;
  }
  if (reused == kNull) bm = std::make_shared<BitmapState>();
  {
    std::lock_guard<std::mutex> guard(bm->lock);
    bm->width = out.w, bm->height = out.h;
    bm->config = 5;  // ARGB_8888
    bm->has_alpha = !dec.opaque;
    bm->is_premultiplied = premultiplied;
    if (reused == kNull) {
      bm->allocate();
      bm->is_mutable = is_mutable;
      bm->nine_patch_chunk = chunk;
    }
    const CodecResult result =
        out == decoded ? decode_whole(dec, sample, decoded, *bm)
                       : decode_drawn(dec, sample, decoded, *bm,
                                      SkMatrix::Scale(float(out.w) / float(decoded.w), float(out.h) / float(decoded.h)));
    ++bm->generation_id;
    // "codec->getAndroidPixels() failed.": a cut file gives its beginning, a wrong one nothing.
    if (result != CodecResult::kSuccess && result != CodecResult::kIncompleteInput) return kNull;
  }
  if (reused != kNull) {
    reinit_bitmap(rt, reused, out, premultiplied);
    return reused;
  }
  int64_t handle = img_tables().bitmaps.add(std::move(bm));
  Handle chunk_arr = kNull, insets = kNull;
  rt::GlobalRef keep_chunk(rt, kNull);
  if (dec.has_nptc) {
    chunk_arr = build_byte_array(rt, chunk);
    keep_chunk = rt::GlobalRef(rt, chunk_arr);
  }
  if (dec.has_optical || dec.has_outline) {
    insets = create_nine_patch_insets(rt, dec.outline_left, dec.outline_top, dec.outline_right, dec.outline_bottom,
                                      dec.optical_left, dec.optical_top, dec.optical_right, dec.optical_bottom,
                                      dec.outline_radius, dec.outline_alpha, scale);
  }
  return create_bitmap_object(rt, handle, out.w, out.h, -1, premultiplied, chunk_arr, insets);
}

// CopyJavaInputStream: all the bytes of an InputStream, read through `storage`.
std::vector<uint8_t> read_stream(Runtime& rt, Handle stream, Handle storage) {
  if (stream == kNull) rt.throw_npe("is");
  if (storage == kNull) storage = rt.new_array("[B", 16384);
  rt::GlobalRef keep(rt, storage);
  const uint32_t capacity = rt.array(storage, "byte[]").length;
  std::vector<uint8_t> all;
  while (true) {
    const int32_t n = int32_t(rt.call_virtual(stream, "read", "([BII)I", {storage, 0, capacity}));
    if (n <= 0) break;
    auto& arr = rt.array(storage, "byte[]");
    all.insert(all.end(), arr.data.data(), arr.data.data() + n);
  }
  return all;
}

std::vector<uint8_t> copy_range(Runtime& rt, Handle array, int32_t offset, int32_t length) {
  if (array == kNull) rt.throw_npe("data");
  rt::ArrayObject& arr = rt.array(array, "byte[]");
  if (offset < 0 || length < 0 || size_t(offset) + size_t(length) > arr.data.size()) {
    rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
  }
  return {arr.data.data() + offset, arr.data.data() + offset + length};
}

// The bytes from the descriptor's offset, which is the same afterwards (AutoFDSeek): an application
// reads the bounds, then the pixels, from one open file.
std::vector<uint8_t> read_descriptor(Runtime& rt, Handle descriptor, bool from_start) {
  std::vector<uint8_t> all;
  try {
    const int32_t fd = fd_of(rt, descriptor);
    const uint64_t at = from_start ? 0 : uint64_t(libcore_vfs().lseek(fd, 0, 1 /* SEEK_CUR */));
    uint8_t buf[16384];
    while (size_t n = libcore_vfs().pread(fd, buf, at + all.size())) all.insert(all.end(), buf, buf + n);
  } catch (const vfs::VfsError&) {
    rt.throw_new("Ljava/io/IOException;", "broken file descriptor");
  }
  return all;
}

void register_bitmap_factory(rt::NativeRegistry& r) {
  const char* bf = "Landroid/graphics/BitmapFactory;";
  r.bind(bf, "nativeDecodeAsset", "(JLandroid/graphics/Rect;Landroid/graphics/BitmapFactory$Options;JJ)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const auto* bytes = asset_data(a.i64(0));
           if (!bytes) return kNull;
           return decode_bitmap(rt, bytes->data(), bytes->size(), a.h(2), a.h(3), a.i64(4));
         });
  r.bind(bf, "nativeDecodeByteArray", "([BIILandroid/graphics/BitmapFactory$Options;JJ)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const std::vector<uint8_t> all = copy_range(rt, a.h(0), a.i32(1), a.i32(2));
           return decode_bitmap(rt, all.data(), all.size(), kNull, a.h(3), a.i64(4));
         });
  r.bind(bf, "nativeDecodeStream",
         "(Ljava/io/InputStream;[BLandroid/graphics/Rect;Landroid/graphics/BitmapFactory$Options;JJ)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const std::vector<uint8_t> all = read_stream(rt, a.h(0), a.h(1));
           return decode_bitmap(rt, all.data(), all.size(), a.h(2), a.h(3), a.i64(4));
         });
  r.bind(bf, "nativeDecodeFileDescriptor",
         "(Ljava/io/FileDescriptor;Landroid/graphics/Rect;Landroid/graphics/BitmapFactory$Options;JJ)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const std::vector<uint8_t> all = read_descriptor(rt, a.h(0), false);
           return decode_bitmap(rt, all.data(), all.size(), a.h(1), a.h(2), a.i64(3));
         });
  // nativeIsSeekable: lseek(fd, 0, SEEK_CUR) succeeds; a pipe or a socket is read as a stream.
  r.bind(bf, "nativeIsSeekable", "(Ljava/io/FileDescriptor;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t fd = fd_of(rt, a.h(0));
    try {
      libcore_vfs().lseek(fd, 0, 1 /* SEEK_CUR */);
      return 1;
    } catch (...) {
      return 0;
    }
  });
}

// --- BitmapRegionDecoder (BitmapRegionDecoder.cpp of HWUI and of Skia's client_utils) --------
// The whole image is decoded once, at the creation, and its regions are taken from it; a WebP
// region is decoded alone, when it is asked for. Same options as BitmapFactory, whose inScaled does
// not apply here.

Handle new_region_decoder(Runtime& rt, const std::vector<uint8_t>& data) {
  auto state = std::make_shared<RegionDecoderState>();
  PngDecoded& d = state->decoded;
  static const char* const kFormats[] = {"image/jpeg", "image/png", "image/webp", "image/heif"};
  if (!decode_png(data.data(), data.size(), d) ||
      std::none_of(std::begin(kFormats), std::end(kFormats), [&](const char* m) { return d.mime == m; })) {
    rt.throw_new("Ljava/io/IOException;", "Image format not supported");
  }
  const int64_t handle = img_tables().regions.add(std::move(state));
  return construct(rt, "Landroid/graphics/BitmapRegionDecoder;", "(J)V", {lo(uint64_t(handle)), hi(uint64_t(handle))});
}

std::shared_ptr<RegionDecoderState> region_decoder(Runtime& rt, int64_t h) {
  auto d = img_tables().regions.get(h);
  if (!d) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] BitmapRegionDecoder invalide");
  return d;
}

uint64_t decode_region(Runtime& rt, const PngDecoded& d, int32_t x, int32_t y, Size desired, Handle options,
                       int64_t in_bitmap) {
  reset_outputs(rt, options);
  const int32_t sample = std::max(1, opt_int(rt, options, "inSampleSize"));
  const bool premultiplied = options == kNull || opt_bool(rt, options, "inPremultiplied");

  // adjust_subset_rect: the part of the region inside the image, and its place in the result.
  const int32_t left = std::max(0, x), top = std::max(0, y), out_x = left - x, out_y = top - y;
  const Size subset{std::min(int32_t(d.width) - left, desired.w - out_x),
                    std::min(int32_t(d.height) - top, desired.h - out_y)};
  if (subset.w <= 0 || subset.h <= 0) return kNull;
  std::vector<uint32_t> pixels;
  Size out;
  SkImageInfo info;
  if (d.codec) {
    // A WebP region starts on an even column and an even row: libwebp reads no other, and the
    // result is that much wider and higher.
    EncodedImage::Rect region{left, top, left + subset.w, top + subset.h};
    if (!d.codec->readable_region(region)) return kNull;
    const EncodedImage::Size scaled = d.codec->sampled_region_size(sample, region);
    out = {scaled.width + out_x / sample + std::max(0, desired.w - out_x - (region.right - region.left)) / sample,
           scaled.height + out_y / sample + std::max(0, desired.h - out_y - (region.bottom - region.top)) / sample};
    if (!allocatable(out)) return kNull;
    pixels.assign(size_t(out.w) * size_t(out.h), 0);
    const CodecResult result = d.codec->decode_region(
        region, scaled, premultiplied ? EncodedImage::Alpha::kPremultiplied : EncodedImage::Alpha::kUnpremultiplied,
        pixels.data() + size_t(out_y / sample) * size_t(out.w) + size_t(out_x / sample), size_t(out.w) * 4);
    if (!partly_decoded(result)) return kNull;
    info = SkImageInfo::Make(out.w, out.h, kN32_SkColorType,
                             d.opaque ? kOpaque_SkAlphaType : premultiplied ? kPremul_SkAlphaType : kUnpremul_SkAlphaType,
                             SkColorSpace::MakeSRGB());
  } else {
    const bool whole = subset == Size{int32_t(d.width), int32_t(d.height)};
    const Size scaled = whole ? sampled_size(d, sample)
                              : Size{sampled_dimension(subset.w, sample), sampled_dimension(subset.h, sample)};
    out = {scaled.w + out_x / sample + (desired.w - out_x - subset.w) / sample,
           scaled.h + out_y / sample + (desired.h - out_y - subset.h) / sample};
    if (!allocatable(out)) return kNull;
    const std::vector<uint32_t> inside = sampled_pixels(d, left, top, sample, scaled);
    pixels.assign(size_t(out.w) * size_t(out.h), 0);
    for (int32_t row = 0; row < scaled.h; ++row) {
      std::copy_n(inside.data() + size_t(row) * size_t(scaled.w), size_t(scaled.w),
                  pixels.data() + size_t(row + out_y / sample) * size_t(out.w) + size_t(out_x / sample));
    }
    info = color_info(out.w, out.h);
  }
  const SkPixmap result(info, pixels.data(), size_t(out.w) * 4);
  set_outputs(rt, options, out, d.mime);

  Handle reused = opt_object(rt, options, "inBitmap", "Landroid/graphics/Bitmap;");
  if (reused != kNull) {
    // RecyclingClippingPixelAllocator: the reused bitmap keeps its size and its configuration; the
    // result is clipped to it, and what the result does not cover is left as it was.
    auto bm = bitmap(rt, in_bitmap);
    Size kept;
    {
      std::lock_guard<std::mutex> guard(bm->lock);
      kept = {bm->width, bm->height};
      bm->has_alpha = !d.opaque;
      bm->is_premultiplied = premultiplied;
      const SkPixmap to = bm->pixmap();
      result.readPixels(to.info().makeWH(std::min(out.w, kept.w), std::min(out.h, kept.h)), to.writable_addr(),
                        to.rowBytes());
      ++bm->generation_id;
    }
    reinit_bitmap(rt, reused, kept, premultiplied);
    return reused;
  }
  auto bm = std::make_shared<BitmapState>();
  bm->width = out.w, bm->height = out.h;
  bm->has_alpha = !d.opaque;
  bm->is_premultiplied = premultiplied;
  bm->is_mutable = true;  // nativeDecodeRegion never calls setImmutable
  bm->allocate();
  result.readPixels(bm->pixmap());
  return create_bitmap_object(rt, img_tables().bitmaps.add(std::move(bm)), out.w, out.h, -1, premultiplied, kNull,
                              kNull);
}

void register_region_decoder(rt::NativeRegistry& r) {
  const char* rd = "Landroid/graphics/BitmapRegionDecoder;";
  r.bind(rd, "nativeNewInstance", "([BII)Landroid/graphics/BitmapRegionDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           return new_region_decoder(rt, copy_range(rt, a.h(0), a.i32(1), a.i32(2)));
         });
  r.bind(rd, "nativeNewInstance", "(Ljava/io/InputStream;[B)Landroid/graphics/BitmapRegionDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           return new_region_decoder(rt, read_stream(rt, a.h(0), a.h(1)));
         });
  r.bind(rd, "nativeNewInstance", "(Ljava/io/FileDescriptor;)Landroid/graphics/BitmapRegionDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) rt.throw_npe("fileDescriptor");
           return new_region_decoder(rt, read_descriptor(rt, a.h(0), true));  // SkData::MakeFromFD maps the file
         });
  r.bind(rd, "nativeNewInstance", "(J)Landroid/graphics/BitmapRegionDecoder;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const auto* bytes = asset_data(a.i64(0));
           if (!bytes) return kNull;
           return new_region_decoder(rt, *bytes);
         });
  r.bind(rd, "nativeDecodeRegion", "(JIIIILandroid/graphics/BitmapFactory$Options;JJ)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto d = region_decoder(rt, a.i64(0));
           return decode_region(rt, d->decoded, a.i32(2), a.i32(3), {a.i32(4), a.i32(5)}, a.h(6), a.i64(7));
         });
  r.bind(rd, "nativeGetWidth", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(region_decoder(rt, a.i64(0))->decoded.width));
  });
  r.bind(rd, "nativeGetHeight", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(region_decoder(rt, a.i64(0))->decoded.height));
  });
  r.bind(rd, "nativeClean", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    img_tables().regions.remove(a.i64(0));
    return 0;
  });
}

}  // namespace

bool decode_png_pixels(const uint8_t* data, size_t size, DecodedPng& out) {
  PngDecoded decoded;
  if (!decode_png(data, size, decoded)) return false;
  out.width = decoded.width;
  out.height = decoded.height;
  if (decoded.codec) {  // the first image of a GIF or of a WebP
    if (!allocatable({int32_t(out.width), int32_t(out.height)})) return false;
    decoded.pixels.resize(size_t(out.width) * size_t(out.height));
    if (decoded.codec->decode(0, decoded.codec->size(), EncodedImage::Alpha::kUnpremultiplied, decoded.pixels.data(),
                              size_t(out.width) * 4) != CodecResult::kSuccess) {
      return false;
    }
    for (uint32_t& c : decoded.pixels) c = (c & 0xFF00FF00u) | ((c & 0xFFu) << 16) | ((c >> 16) & 0xFFu);
  }
  out.pixels = std::move(decoded.pixels);
  return true;
}

NinePatchDivs nine_patch_divs(rt::Runtime& rt, int64_t chunk) {
  auto c = img_tables().nine_patch_chunks.get(chunk);
  if (!c) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] NinePatch invalide");
  return NinePatchDivs{c->patch.x_divs, c->patch.y_divs, c->patch.colors};
}

PixelTarget bitmap_pixels(rt::Runtime& rt, int64_t handle) {
  auto b = bitmap(rt, handle);
  std::lock_guard<std::mutex> guard(b->lock);
  PixelTarget t;
  t.pixels = b->pixels;
  t.width = b->width;
  t.height = b->height;
  // SkImageInfo::isOpaque: RGB_565 (3) always, ARGB_8888 and others without alpha.
  t.opaque = b->config == 3 || (b->config != 1 && !b->has_alpha);
  t.premultiplied = b->is_premultiplied;
  t.owner = b;
  return t;
}

// libjnigraphics (bionic::Process::bitmap): the Bitmap behind a JNI reference, read through the
// JNIEnv as native code would (its mNativePtr), then its pixels under the runtime's lock. Only
// ARGB_8888 is given out: the bridge keeps every Bitmap as 32-bit RGBA, which is
// ANDROID_BITMAP_FORMAT_RGBA_8888 for that configuration alone. A locked Bitmap's buffer is kept
// until unlockPixels, which counts as a change of its pixels (Bitmap.notifyPixelsChanged).
namespace {
struct LockedBitmaps {
  std::mutex lock;
  std::map<int64_t, std::pair<std::shared_ptr<PixelBuffer>, int>> held;  // handle -> buffer, locks
};
LockedBitmaps& locked_bitmaps() {
  static auto* l = new LockedBitmaps;
  return *l;
}
int64_t bitmap_handle(void* env, void* object) {
  auto* e = static_cast<JNIEnv*>(env);
  jclass cls = e->functions->FindClass(e, "android/graphics/Bitmap");
  if (!cls) {
    e->functions->ExceptionClear(e);
    return 0;
  }
  int64_t h = 0;
  if (e->functions->IsInstanceOf(e, static_cast<jobject>(object), cls)) {
    jfieldID f = e->functions->GetFieldID(e, cls, "mNativePtr", "J");
    if (f) h = e->functions->GetLongField(e, static_cast<jobject>(object), f);
  }
  e->functions->DeleteLocalRef(e, cls);
  return h;
}
}  // namespace

std::pair<std::function<bool(void*, void*, bool, bionic::BitmapPixels*)>, std::function<bool(void*, void*)>>
bitmap_hooks(rt::Runtime& rt) {
  auto get = [&rt](void* env, void* object, bool lock, bionic::BitmapPixels* out) {
    int64_t h = bitmap_handle(env, object);
    if (!h) return false;
    rt::NativeAccess access(rt);
    auto b = img_tables().bitmaps.get(h);
    if (!b) return false;
    std::lock_guard<std::mutex> guard(b->lock);
    constexpr int32_t kArgb8888 = 5, kFormatRgba8888 = 1;
    constexpr uint32_t kPremul = 0, kOpaque = 1, kUnpremul = 2;
    if (b->config != kArgb8888 || b->recycled) return false;
    out->width = uint32_t(b->width);
    out->height = uint32_t(b->height);
    out->stride = uint32_t(b->width) * 4;
    out->format = kFormatRgba8888;
    out->flags = !b->has_alpha ? kOpaque : b->is_premultiplied ? kPremul : kUnpremul;
    out->pixels = b->pixels->data.data();
    if (lock) {
      LockedBitmaps& l = locked_bitmaps();
      std::lock_guard<std::mutex> held(l.lock);
      auto& entry = l.held[h];
      entry.first = b->pixels;
      ++entry.second;
    }
    return true;
  };
  auto unlock = [&rt](void* env, void* object) {
    int64_t h = bitmap_handle(env, object);
    if (!h) return false;
    rt::NativeAccess access(rt);
    if (auto b = img_tables().bitmaps.get(h)) {
      std::lock_guard<std::mutex> guard(b->lock);
      ++b->generation_id;
    }
    LockedBitmaps& l = locked_bitmaps();
    std::lock_guard<std::mutex> held(l.lock);
    auto it = l.held.find(h);
    if (it != l.held.end() && --it->second.second <= 0) l.held.erase(it);
    return true;
  };
  return {get, unlock};
}

std::shared_ptr<EncodedImage> image_decoder_codec(rt::Runtime& rt, int64_t handle) {
  std::shared_ptr<EncodedImage> codec = decoder(rt, handle)->decoded.codec;
  return codec && codec->can_decode() ? codec : nullptr;
}

int32_t post_process_and_release(rt::Runtime& rt, Handle image_decoder, Handle canvas) {
  rt::Object* o = rt.object(image_decoder);
  rt::Method* method = o->klass->declared_method("postProcessAndRelease", "(Landroid/graphics/Canvas;)I");
  const uint32_t args[] = {image_decoder, canvas};
  return int32_t(rt.invoke(method, args, 2));
}

std::vector<uint8_t> read_input_stream(rt::Runtime& rt, Handle stream) { return read_stream(rt, stream, kNull); }

void register_framework_images(rt::NativeRegistry& r) {
  register_nine_patch(r);
  register_bitmap_factory(r);
  register_region_decoder(r);
  register_bitmap(r);
  register_image_decoder(r);
  register_framework_animated_images(r);
}

}  // namespace aa::bridge
