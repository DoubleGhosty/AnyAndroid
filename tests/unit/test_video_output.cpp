// The pictures of a video decoder on their way to a Surface (framework-bridge/video_output.h), and
// the colours an H.264 stream gives (parse_h264_colors).
//
// quadrants-96x64.h264 (tests/e2e/data/media, also held by aa.host.VideoClip): three pictures, black,
// then grey, yellow, cyan and magenta, then red, green, blue and white, made once with FFmpeg 9.0.2
// (libx264 -profile:v baseline -qp 4 -bf 0, aud=1:colorprim=bt709:transfer=bt709:colormatrix=bt709).
// The colours expected are those of FFmpeg's own conversion, to 2/255: it rounds otherwise.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/video_output.h"
#include "test.h"

using namespace aa;
using bridge::VideoColors;
using bridge::media::OutputFormat;

namespace {

std::vector<uint8_t> read_sample(const char* name) {
  std::ifstream in(std::string(AA_MEDIA_TEST_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// One colour, as a 2x2 planar picture.
uint32_t convert(uint8_t y, uint8_t u, uint8_t v, const VideoColors& colors) {
  const uint8_t yuv[] = {y, y, y, y, u, v};
  uint32_t out[4] = {};
  bridge::yuv_to_rgba(yuv, 2, 2, false, colors, out);
  return out[3];
}

bool near(uint32_t pixel, int r, int g, int b) {
  auto close = [](uint32_t have, int want) { return std::abs(int(have & 0xFF) - want) <= 2; };
  return close(pixel, r) && close(pixel >> 8, g) && close(pixel >> 16, b) && pixel >> 24 == 0xFF;
}

// Bits of a parameter set, most significant first.
struct Bits {
  std::vector<uint8_t> bytes;
  unsigned used = 0;
  void put(uint32_t value, unsigned n) {
    for (; n > 0; --n) {
      if (used % 8 == 0) bytes.push_back(0);
      if (value >> (n - 1) & 1) bytes.back() |= uint8_t(0x80 >> used % 8);
      ++used;
    }
  }
  void ue(uint32_t value) {
    unsigned length = 0;
    while ((value + 1) >> (length + 1)) ++length;
    put(0, length);
    put(value + 1, length + 1);
  }
};

// An access unit of a delimiter and a sequence parameter set of the high profile, with scaling
// lists, whose VUI gives these codes; -1: no colour description.
std::vector<uint8_t> unit_with(bool full, int primaries, int transfer, int matrix) {
  Bits b;
  b.put(100, 8), b.put(0, 8), b.put(30, 8);
  b.ue(0);                       // seq_parameter_set_id
  b.ue(1), b.ue(0), b.ue(0);     // 4:2:0, 8 bits
  b.put(0, 1), b.put(1, 1);      // scaling matrix present
  b.put(1, 1);                   // the first list, whose second delta ends it (next = 0)
  b.ue(1), b.ue(18);             // +1: 9; -9: 0
  b.put(0, 7);                   // the seven others: absent
  b.ue(0), b.ue(2), b.ue(1);     // frame numbers, picture order 2, one reference
  b.put(0, 1), b.ue(5), b.ue(3), b.put(1, 1), b.put(1, 1);  // 96x64, frames only
  b.put(0, 1);                   // no cropping
  b.put(1, 1);                   // VUI
  b.put(1, 1), b.put(255, 8), b.put(1, 16), b.put(1, 16);   // Extended_SAR 1:1 (and so emulation bytes)
  b.put(0, 1);                   // no overscan
  b.put(1, 1), b.put(5, 3), b.put(full, 1);
  b.put(primaries >= 0, 1);
  if (primaries >= 0) b.put(uint32_t(primaries), 8), b.put(uint32_t(transfer), 8), b.put(uint32_t(matrix), 8);
  b.put(0, 4), b.put(1, 1);
  std::vector<uint8_t> out = {0, 0, 0, 1, 0x09, 0x10, 0, 0, 0, 1, 0x67};
  int zeros = 0;
  for (uint8_t byte : b.bytes) {
    if (zeros >= 2 && byte <= 3) out.push_back(3), zeros = 0;
    out.push_back(byte);
    zeros = byte == 0 ? zeros + 1 : 0;
  }
  return out;
}

struct Colors {
  int32_t standard, range, transfer;
  bool operator==(const Colors&) const = default;
};
Colors colors_of(const std::vector<uint8_t>& unit) {
  OutputFormat f;
  if (!bridge::media::parse_h264_colors(unit, f)) return {-1, -1, -1};
  return {f.color_standard, f.color_range, f.color_transfer};
}

}  // namespace

TEST(video_output_yuv_to_rgba) {
  const VideoColors bt709{1, 2, 3}, bt601{4, 2, 3}, full601{4, 1, 3}, bt2020{6, 2, 3};
  for (const VideoColors& c : {bt709, bt601, bt2020}) {
    CHECK(near(convert(16, 128, 128, c), 0, 0, 0));
    CHECK(near(convert(235, 128, 128, c), 255, 255, 255));
    CHECK(near(convert(126, 128, 128, c), 128, 128, 128));
    CHECK(near(convert(0, 128, 128, c), 0, 0, 0));        // below black and above white: cut
    CHECK(near(convert(255, 128, 128, c), 255, 255, 255));
  }
  // The samples of quadrants-96x64.h264, and those of the same colours in BT.601.
  CHECK(near(convert(63, 102, 240, bt709), 254, 0, 0));
  CHECK(near(convert(173, 42, 26, bt709), 0, 254, 0));
  CHECK(near(convert(32, 240, 118, bt709), 0, 0, 254));
  CHECK(near(convert(219, 16, 138, bt709), 253, 253, 0));
  CHECK(near(convert(188, 154, 16, bt709), 0, 253, 254));
  CHECK(near(convert(78, 214, 229, bt709), 253, 0, 253));
  CHECK(near(convert(81, 90, 240, bt601), 254, 0, 0));
  CHECK(near(convert(145, 53, 34, bt601), 0, 255, 0));
  CHECK(near(convert(41, 240, 110, bt601), 0, 0, 254));
  // The matrix matters: BT.709's red read as BT.601.
  CHECK(!near(convert(63, 102, 240, bt601), 254, 0, 0));
  // JPEG's full range (ISO 10918-5): red is 76, 85, 255.
  CHECK(near(convert(76, 85, 255, full601), 254, 0, 0));
  CHECK(near(convert(255, 128, 128, full601), 255, 255, 255));
  CHECK(near(convert(0, 128, 128, full601), 0, 0, 0));
}

// Eight pixels at a time or one: the same result; planar or interleaved chroma too, odd sizes included.
TEST(video_output_rows) {
  uint32_t seed = 1;
  auto next = [&] { return uint8_t((seed = seed * 1103515245 + 12345) >> 16); };
  const VideoColors colors{1, 2, 3};
  for (int32_t width = 1; width <= 35; ++width) {
    const int32_t height = 3, cw = (width + 1) / 2, ch = 2;
    std::vector<uint8_t> planar(size_t(width * height + 2 * cw * ch));
    for (uint8_t& b : planar) b = next();
    std::vector<uint8_t> interleaved = planar;
    for (int32_t i = 0; i < cw * ch; ++i) {
      interleaved[size_t(width * height + 2 * i)] = planar[size_t(width * height + i)];
      interleaved[size_t(width * height + 2 * i + 1)] = planar[size_t(width * height + cw * ch + i)];
    }
    std::vector<uint32_t> a(size_t(width * height)), b(a.size());
    bridge::yuv_to_rgba(planar.data(), width, height, false, colors, a.data());
    bridge::yuv_to_rgba(interleaved.data(), width, height, true, colors, b.data());
    CHECK(a == b);
    bool same = true;
    for (int32_t y = 0; y < height; ++y) {
      for (int32_t x = 0; x < width; ++x) {
        const size_t chroma = size_t(width * height + y / 2 * cw + x / 2);
        same &= a[size_t(y * width + x)] == convert(planar[size_t(y * width + x)], planar[chroma], planar[chroma + size_t(cw * ch)], colors);
      }
    }
    CHECK(same);
  }
}

TEST(video_output_default_colors) {
  auto standard = [](int32_t w, int32_t h) { return bridge::with_default_colors({}, w, h).standard; };
  CHECK_EQ(standard(80, 60), 4);
  CHECK_EQ(standard(720, 480), 4);
  CHECK_EQ(standard(720, 576), 2);
  CHECK_EQ(standard(576, 720), 2);
  CHECK_EQ(standard(1280, 720), 1);
  CHECK_EQ(standard(1920, 1080), 1);
  CHECK_EQ(standard(3840, 2160), 6);
  const VideoColors given = bridge::with_default_colors({6, 1, 7}, 80, 60);
  CHECK(given.standard == 6 && given.range == 1 && given.transfer == 7);
  const VideoColors none = bridge::with_default_colors({}, 80, 60);
  CHECK(none.range == 2 && none.transfer == 3);
  // The stream first, then the application; COLOR_FormatSurface unless another format was asked.
  OutputFormat f;
  f.width = 1920, f.height = 1080, f.color_range = 1;
  const OutputFormat shown = bridge::surface_format(f, 0, {2, 2, 0});
  CHECK(shown.color_standard == 2 && shown.color_range == 1 && shown.color_transfer == 3);
  CHECK_EQ(shown.color_format, 0x7F000789);
  CHECK_EQ(bridge::surface_format(f, 0x7F420888, {}).color_format, 0x7F420888);
}

// Four columns and two rows of colours, turned, stretched and cropped.
TEST(video_output_fit) {
  constexpr uint32_t A = 0xFF000001, B = 0xFF000002, C = 0xFF000003, D = 0xFF000004, E = 0xFF000005, F = 0xFF000006,
                     G = 0xFF000007, H = 0xFF000008;
  const uint32_t in[] = {A, B, C, D, E, F, G, H};
  auto fit = [&](int32_t rotation, bool crop, int32_t w, int32_t h) {
    std::vector<uint32_t> out(size_t(w) * size_t(h));
    bridge::fit_picture(in, 4, 2, rotation, crop, out.data(), w, h);
    return out;
  };
  using Pixels = std::vector<uint32_t>;
  CHECK(fit(0, false, 4, 2) == (Pixels{A, B, C, D, E, F, G, H}));
  CHECK(fit(90, false, 2, 4) == (Pixels{E, A, F, B, G, C, H, D}));  // clockwise
  CHECK(fit(180, false, 4, 2) == (Pixels{H, G, F, E, D, C, B, A}));
  CHECK(fit(270, false, 2, 4) == (Pixels{D, H, C, G, B, F, A, E}));
  CHECK(fit(0, true, 2, 2) == (Pixels{B, C, F, G}));    // the middle, whole
  CHECK(fit(90, true, 2, 2) == (Pixels{F, B, G, C}));
  // Stretched: the corners keep their colours.
  const Pixels big = fit(0, false, 40, 20);
  CHECK(big[0] == A && big[39] == D && big[19 * 40] == E && big[19 * 40 + 39] == H);
}

// Against the definition of a bilinear filter, for odd and even sizes, both ways and each rotation.
TEST(video_output_scales_as_gl_linear) {
  constexpr int32_t kWidth = 53, kHeight = 31;
  std::vector<uint32_t> in(size_t(kWidth) * kHeight);
  uint32_t seed = 12345;
  for (uint32_t& p : in) p = 0xFF000000u | ((seed = seed * 1664525u + 1013904223u) >> 8);
  struct Case {
    int32_t rotation, width, height;
    bool crop;
  };
  for (const Case& c : {Case{0, 97, 64, false}, Case{0, 20, 17, false}, Case{90, 41, 90, false}, Case{180, 53, 31, false},
                        Case{270, 33, 21, false}, Case{0, 60, 60, true}, Case{90, 80, 35, true}}) {
    std::vector<uint32_t> out(size_t(c.width) * size_t(c.height));
    bridge::fit_picture(in.data(), kWidth, kHeight, c.rotation, c.crop, out.data(), c.width, c.height);
    const bool sideways = c.rotation == 90 || c.rotation == 270;
    const double w = sideways ? c.height : c.width, h = sideways ? c.width : c.height;
    double fw = kWidth, fh = kHeight;
    if (c.crop && fw > fh * w / h) fw = fh * w / h;
    else if (c.crop) fh = fw * h / w;
    int worst = 0;
    for (int32_t y = 0; y < c.height; ++y) {
      for (int32_t x = 0; x < c.width; ++x) {
        double u = x + 0.5, v = y + 0.5;  // in the window, then in the picture's own directions
        if (c.rotation == 90) u = y + 0.5, v = c.width - x - 0.5;
        if (c.rotation == 180) u = c.width - x - 0.5, v = c.height - y - 0.5;
        if (c.rotation == 270) u = c.height - y - 0.5, v = x + 0.5;
        const double left = (kWidth - fw) / 2, top = (kHeight - fh) / 2;
        u = std::clamp(left + u * fw / w, left + 0.5, left + fw - 0.5) - 0.5;
        v = std::clamp(top + v * fh / h, top + 0.5, top + fh - 0.5) - 0.5;
        const auto iu = int32_t(u), iv = int32_t(v);
        for (int shift = 0; shift < 32; shift += 8) {
          auto at = [&](int32_t px, int32_t py) {
            return double((in[size_t(std::min(py, kHeight - 1) * kWidth + std::min(px, kWidth - 1))] >> shift) & 255);
          };
          const double upper = at(iu, iv) + (at(iu + 1, iv) - at(iu, iv)) * (u - iu);
          const double lower = at(iu, iv + 1) + (at(iu + 1, iv + 1) - at(iu, iv + 1)) * (u - iu);
          const double want = upper + (lower - upper) * (v - iv);
          const double got = (out[size_t(y * c.width + x)] >> shift) & 255;
          worst = std::max(worst, int(std::abs(got - want) + 0.5));
        }
      }
    }
    CHECK(worst <= 2);
  }
}

TEST(video_output_h264_colors) {
  CHECK(colors_of(read_sample("quadrants-96x64.h264")) == (Colors{1, 2, 3}));
  CHECK(colors_of(unit_with(false, 1, 1, 1)) == (Colors{1, 2, 3}));
  CHECK(colors_of(unit_with(true, 5, 6, 6)) == (Colors{2, 1, 3}));     // BT.601, 625 lines
  CHECK(colors_of(unit_with(false, 6, 6, 6)) == (Colors{4, 2, 3}));    // 525 lines
  CHECK(colors_of(unit_with(false, 9, 16, 9)) == (Colors{6, 2, 6}));   // BT.2020, ST 2084
  CHECK(colors_of(unit_with(false, 9, 18, 9)) == (Colors{6, 2, 7}));   // HLG
  CHECK(colors_of(unit_with(false, 2, 2, 5)) == (Colors{2, 2, 0}));    // the matrix alone
  CHECK(colors_of(unit_with(false, 1, 2, 2)) == (Colors{1, 2, 0}));    // the primaries alone
  CHECK(colors_of(unit_with(true, -1, 0, 0)) == (Colors{0, 1, 0}));    // the range alone
  std::vector<uint8_t> cut = unit_with(false, 1, 1, 1);
  cut.resize(cut.size() - 4);
  CHECK(colors_of(cut) == (Colors{0, 0, 0}));  // cut short: nothing read
  CHECK(colors_of({0, 0, 1, 0x65, 1, 2, 3}) == (Colors{-1, -1, -1}));
  CHECK(colors_of({}) == (Colors{-1, -1, -1}));
}
