// GIF and WebP by Android's decoders (framework-bridge/image_animation.h), and their players,
// AnimatedImageDrawable and Movie (framework-bridge/animated_image.h).
//
// The expected values never come from the code under test: they are worked out by hand on the small
// files built here, whose drawing the test spells out letter by letter, or measured with FFmpeg
// 9.0.2 (and Pillow 12.2.0, which agrees on every lossless picture) on the samples of
// tests/e2e/data/media, made once with it:
//   ffmpeg -bitexact -f lavfi -i testsrc2=size=48x32:rate=10:duration=0.6 -filter_complex
//     "[0]split[a][b];[a]palettegen=max_colors=24:stats_mode=single[p];[b][p]paletteuse=new=1:dither=none"
//     -loop 3 image-48x32.gif
//   ffmpeg -bitexact -f lavfi -i testsrc2=size=48x32:rate=10:duration=0.6
//     -vf format=rgba,colorkey=0x000000:0.1:0.5 -c:v libwebp_anim -lossless 1 -loop 2 image-48x32.webp
//   ffmpeg -bitexact -f lavfi -i testsrc2=size=64x48:rate=1:duration=1 -frames:v 1 -c:v libwebp
//     -quality 80 image-64x48.webp
//   the same with -vf "format=rgba,geq=r='r(X,Y)':g='g(X,Y)':b='b(X,Y)':a='X*4'": image-64x48-alpha.webp
// The hashes are FNV-1a (64 bits) of `ffmpeg -i <file> -f rawvideo -pix_fmt rgba`, picture by
// picture, the colour of transparent pixels put to zero.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "framework-bridge/animated_image.h"
#include "framework-bridge/image_animation.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkRect.h"
#include "test.h"

using aa::bridge::AnimatedImage;
using aa::bridge::CodecResult;
using aa::bridge::EncodedImage;
using aa::bridge::GifMovie;

namespace {

using Bytes = std::vector<uint8_t>;

Bytes sample(const char* name) {
  std::ifstream in(std::string(AA_MEDIA_TEST_DIR) + "/" + name, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), {});
}

std::unique_ptr<EncodedImage> open(const Bytes& b, CodecResult* why = nullptr) {
  return EncodedImage::open(b.data(), b.size(), why);
}

void le16(Bytes& out, uint32_t v) { out.push_back(uint8_t(v)), out.push_back(uint8_t(v >> 8)); }
void le24(Bytes& out, uint32_t v) { le16(out, v), out.push_back(uint8_t(v >> 16)); }
void le32(Bytes& out, uint32_t v) { le16(out, v), le16(out, v >> 16); }
void text(Bytes& out, const char* s) { while (*s) out.push_back(uint8_t(*s++)); }

// --- GIF, from drawings ----------------------------------------------------------------------
// One letter per pixel: '.' transparent, R, G, B, W the colours below.
constexpr char kLetters[] = ".RGBW";
uint32_t rgba_of(char c) {
  switch (c) {
    case 'R': return 0xFF0000FF;  // bytes R, G, B, A
    case 'G': return 0xFF00FF00;
    case 'B': return 0xFFFF0000;
    case 'W': return 0xFFFFFFFF;
    default: return 0;
  }
}

struct GifFrame {
  int x = 0, y = 0, w = 0, h = 0;
  std::string drawing;       // w * h letters, in reading order
  int disposal = 1;          // of the Graphic Control Extension
  int centiseconds = 10;
  bool interlaced = false;
  bool local_palette = false;  // its own, where the colours are in the reverse order
};

void gif_palette(Bytes& out, bool reversed) {
  // Entry 0 is the transparent one; 8 entries.
  static const uint8_t kColors[8][3] = {{9, 9, 9}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}, {}, {}, {}};
  for (int i = 0; i < 8; ++i) {
    const uint8_t* c = kColors[reversed ? 7 - i : i];
    out.insert(out.end(), c, c + 3);
  }
}

// Codes of 4 bits, a clear code before every pair of pixels so that they never grow.
void gif_pixels(Bytes& out, const std::vector<uint8_t>& indices) {
  Bytes packed;
  uint32_t bits = 0;
  int count = 0;
  auto put = [&](uint32_t code) {
    bits |= code << count, count += 4;
    while (count >= 8) packed.push_back(uint8_t(bits)), bits >>= 8, count -= 8;
  };
  for (size_t i = 0; i < indices.size(); ++i) {
    if (i % 2 == 0) put(8);  // clear
    put(indices[i]);
  }
  put(9);  // end
  if (count > 0) packed.push_back(uint8_t(bits));
  out.push_back(3);  // minimum code size
  for (size_t at = 0; at < packed.size(); at += 255) {
    const size_t n = std::min<size_t>(255, packed.size() - at);
    out.push_back(uint8_t(n));
    out.insert(out.end(), packed.begin() + std::ptrdiff_t(at), packed.begin() + std::ptrdiff_t(at + n));
  }
  out.push_back(0);
}

Bytes gif(int width, int height, const std::vector<GifFrame>& frames, int loops = -1) {
  Bytes out;
  text(out, "GIF89a");
  le16(out, uint32_t(width)), le16(out, uint32_t(height));
  out.push_back(0x80 | 2), out.push_back(0), out.push_back(0);  // a global palette of 8 colours
  gif_palette(out, false);
  if (loops >= 0) {
    out.insert(out.end(), {0x21, 0xFF, 11});
    text(out, "NETSCAPE2.0");
    out.insert(out.end(), {3, 1});
    le16(out, uint32_t(loops));
    out.push_back(0);
  }
  for (const GifFrame& f : frames) {
    const bool clear = f.drawing.find('.') != std::string::npos;
    out.insert(out.end(), {0x21, 0xF9, 4, uint8_t(f.disposal << 2 | (clear ? 1 : 0))});
    le16(out, uint32_t(f.centiseconds));
    out.push_back(f.local_palette ? 7 : 0);  // the transparent entry
    out.push_back(0);
    out.push_back(0x2C);
    for (int v : {f.x, f.y, f.w, f.h}) le16(out, uint32_t(v));
    out.push_back(uint8_t((f.local_palette ? 0x82 : 0) | (f.interlaced ? 0x40 : 0)));
    if (f.local_palette) gif_palette(out, true);
    std::vector<int> rows;
    if (f.interlaced) {
      for (int y = 0; y < f.h; y += 8) rows.push_back(y);
      for (int y = 4; y < f.h; y += 8) rows.push_back(y);
      for (int y = 2; y < f.h; y += 4) rows.push_back(y);
      for (int y = 1; y < f.h; y += 2) rows.push_back(y);
    } else {
      for (int y = 0; y < f.h; ++y) rows.push_back(y);
    }
    std::vector<uint8_t> indices;
    for (int y : rows) {
      for (int x = 0; x < f.w; ++x) {
        const int i = int(std::string(kLetters).find(f.drawing[size_t(y * f.w + x)]));
        indices.push_back(uint8_t(f.local_palette ? 7 - i : i));
      }
    }
    gif_pixels(out, indices);
  }
  out.push_back(0x3B);
  return out;
}

// --- WebP, of plain rectangles ---------------------------------------------------------------

void chunk(Bytes& out, const char* type, const Bytes& data) {
  text(out, type);
  le32(out, uint32_t(data.size()));
  out.insert(out.end(), data.begin(), data.end());
  if (data.size() % 2) out.push_back(0);
}

// A VP8L picture of one straight colour 0xAARRGGBB: five prefix codes of a single symbol, then no
// bit at all per pixel.
Bytes vp8l(int w, int h, uint32_t argb) {
  Bytes out{0x2F};
  uint64_t bits = 0;
  int count = 0;
  auto put = [&](uint32_t v, int n) {
    bits |= uint64_t(v) << count, count += n;
    while (count >= 8) out.push_back(uint8_t(bits)), bits >>= 8, count -= 8;
  };
  put(uint32_t(w - 1), 14), put(uint32_t(h - 1), 14);
  put((argb >> 24) != 0xFF ? 1 : 0, 1);  // alpha is used
  put(0, 3);                             // version
  put(0, 3);                             // no transform, no colour cache, no entropy image
  for (uint32_t symbol : {(argb >> 8) & 0xFF, (argb >> 16) & 0xFF, argb & 0xFF, argb >> 24, 0u}) put(5 | symbol << 3, 11);
  if (count > 0) out.push_back(uint8_t(bits));
  return out;
}

struct WebpFrame {
  int x = 0, y = 0, w = 0, h = 0;  // x and y even
  uint32_t argb = 0;
  int milliseconds = 100;
  bool replace = false;     // not blended with what is under it
  bool clear_after = false;  // disposed to the background
};

Bytes riff(const Bytes& chunks) {
  Bytes body;
  text(body, "WEBP");
  body.insert(body.end(), chunks.begin(), chunks.end());
  Bytes out;
  chunk(out, "RIFF", body);
  return out;
}

Bytes webp(int width, int height, const std::vector<WebpFrame>& frames, int loops) {
  Bytes chunks, header, anim;
  header.push_back(0x02 | 0x10), le24(header, 0);  // animated, with alpha
  le24(header, uint32_t(width - 1)), le24(header, uint32_t(height - 1));
  chunk(chunks, "VP8X", header);
  le32(anim, 0), le16(anim, uint32_t(loops));
  chunk(chunks, "ANIM", anim);
  for (const WebpFrame& f : frames) {
    Bytes data;
    le24(data, uint32_t(f.x / 2)), le24(data, uint32_t(f.y / 2));
    le24(data, uint32_t(f.w - 1)), le24(data, uint32_t(f.h - 1));
    le24(data, uint32_t(f.milliseconds));
    data.push_back(uint8_t((f.replace ? 2 : 0) | (f.clear_after ? 1 : 0)));
    chunk(data, "VP8L", vp8l(f.w, f.h, f.argb));
    chunk(chunks, "ANMF", data);
  }
  return riff(chunks);
}

// --- Reading -----------------------------------------------------------------------------------

using Pixels = std::vector<uint32_t>;

Pixels canvas(EncodedImage& image, int32_t index, CodecResult* result = nullptr,
              EncodedImage::Alpha alpha = EncodedImage::Alpha::kUnpremultiplied) {
  const auto size = image.size();
  Pixels pixels(size_t(size.width) * size_t(size.height), 0xDEADBEEF);
  const CodecResult r = image.decode(index, size, alpha, pixels.data(), size_t(size.width) * 4);
  if (result) *result = r;
  else CHECK(r == CodecResult::kSuccess);
  return pixels;
}

std::string letters(const Pixels& pixels) {
  std::string out;
  for (uint32_t p : pixels) {
    char found = '?';
    for (char c : std::string(kLetters)) if (rgba_of(c) == p) found = c;
    out += found;
  }
  return out;
}

uint64_t fnv(const Pixels& pixels) {
  uint64_t h = 0xcbf29ce484222325u;
  for (uint32_t p : pixels) {
    if (p >> 24 == 0) p = 0;
    for (int i = 0; i < 4; ++i) h = (h ^ ((p >> 8 * i) & 0xFF)) * 0x100000001b3u;
  }
  return h;
}

// Every image of a file, whatever is in it: none may fail in another way than by its result.
// Small canvases only, as many images as asked.
void read_everything(const Bytes& data, int32_t most_frames = 6) {
  auto image = open(data);
  if (!image) return;
  const auto size = image->size();
  if (int64_t(size.width) * size.height > 1 << 20) return;
  const int32_t count = image->frame_count();
  image->repetition_count();
  EncodedImage::Frame f;
  for (int32_t i = 0; i < std::min(count, most_frames); ++i) {
    CHECK(image->frame(i, f));
    CHECK(f.required < i);
    CodecResult r;
    canvas(*image, i, &r);
  }
  Pixels half(size_t(size.width) * size_t(size.height));
  image->decode(0, image->sampled_size(2), EncodedImage::Alpha::kPremultiplied, half.data(), size_t(size.width) * 4);
}

double seconds_of(const auto& work) {
  const auto start = std::chrono::steady_clock::now();
  work();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

// The four ways of leaving an image, on a canvas of 4 x 3. The canvases expected are drawn by hand
// from the GIF89a specification, "Disposal Method"; the background is transparent, as in browsers.
TEST(image_animation_gif_disposals) {
  const Bytes file = gif(4, 3,
                         {{0, 0, 4, 3, "RRRRRRRRRRRR", 1, 5},
                          {1, 1, 2, 2, "G..G", 3, 6},         // shown, then what was there before
                          {0, 0, 2, 2, "BBBB", 2, 7},         // shown, then its rectangle cleared
                          {3, 2, 1, 1, "W", 1, 0},
                          {0, 0, 1, 3, "G.G", 0, 200, false, true}},
                         0);
  auto image = open(file);
  CHECK(image != nullptr);
  CHECK(image->format() == EncodedImage::Format::kGif);
  CHECK_EQ(std::string(image->mime()), std::string("image/gif"));
  CHECK((image->size() == EncodedImage::Size{4, 3}));
  CHECK(image->opaque());
  CHECK_EQ(image->origin(), 1);
  CHECK_EQ(image->frame_count(), 5);
  CHECK(image->animated());
  CHECK_EQ(image->repetition_count(), EncodedImage::kRepeatForever);
  const char* const expected[] = {"RRRRRRRRRRRR", "RRRRRGRRRRGR", "BBRRBBRRRRRR", "..RR..RRRRRW", "G.RR..RRGRRW"};
  for (int i = 0; i < 5; ++i) CHECK_EQ(letters(canvas(*image, i)), std::string(expected[i]));
  // Backwards, then twice the same: the reader does not depend on what was read before.
  for (int i : {4, 2, 2, 0, 3}) CHECK_EQ(letters(canvas(*image, i)), std::string(expected[i]));

  struct Row { int duration, required; EncodedImage::Rect rect; int disposal; bool alpha, alpha_within; };
  const Row rows[] = {{50, -1, {0, 0, 4, 3}, 1, false, false},
                      {60, 0, {1, 1, 3, 3}, 3, false, true},
                      {70, 0, {0, 0, 2, 2}, 2, false, false},
                      {0, 2, {3, 2, 4, 3}, 1, true, false},
                      {2000, 3, {0, 0, 1, 3}, 1, true, true}};
  for (int i = 0; i < 5; ++i) {
    EncodedImage::Frame f;
    CHECK(image->frame(i, f));
    CHECK_EQ(f.duration_ms, rows[i].duration);
    CHECK_EQ(f.required, rows[i].required);
    CHECK(f.rect == rows[i].rect);
    CHECK_EQ(int(f.disposal), rows[i].disposal);
    CHECK(f.blend == EncodedImage::Blend::kSourceOver);
    CHECK_EQ(f.has_alpha, rows[i].alpha);
    CHECK_EQ(f.alpha_within_rect, rows[i].alpha_within);
    CHECK(f.complete);
  }
  EncodedImage::Frame none;
  CHECK(!image->frame(5, none));
  CHECK(!image->frame(-1, none));
}

// Played in order, each image drawn on the one before, as AnimatedImageDrawable and AImageDecoder do.
TEST(image_animation_gif_played_on_the_prior_image) {
  auto image = open(gif(4, 1, {{0, 0, 4, 1, "RRRR"}, {1, 0, 1, 1, "G", 2}, {2, 0, 1, 1, "B", 3}, {3, 0, 1, 1, "W"}}, 2));
  CHECK_EQ(image->repetition_count(), 2);
  Pixels p(4);
  auto next = [&](int32_t i, int32_t prior) {
    return image->decode(i, {4, 1}, EncodedImage::Alpha::kPremultiplied, p.data(), 16, prior);
  };
  CHECK(next(0, -1) == CodecResult::kSuccess);
  CHECK(next(1, 0) == CodecResult::kSuccess);
  CHECK_EQ(letters(p), std::string("RGRR"));
  const Pixels before = p;
  CHECK(next(2, 1) == CodecResult::kSuccess);  // the image 1 is cleared first
  CHECK_EQ(letters(p), std::string("R.BR"));
  CHECK(next(3, 2) == CodecResult::kInvalidParameters);  // 2 restores what was before it
  p = before;
  CHECK(next(3, 1) == CodecResult::kSuccess);
  CHECK_EQ(letters(p), std::string("R.RW"));
  CHECK(next(3, 0) == CodecResult::kInvalidParameters);  // before the required one
  CHECK(next(4, 3) == CodecResult::kInvalidParameters);
  CHECK(next(-1, -1) == CodecResult::kInvalidParameters);
}

TEST(image_animation_gif_interlaced_small_and_local) {
  // Interlaced on 10 rows, one colour per row.
  auto rows = open(gif(1, 10, {{0, 0, 1, 10, "RGBWRGBWRG", 1, 10, true}}));
  CHECK_EQ(letters(canvas(*rows, 0)), std::string("RGBWRGBWRG"));
  CHECK_EQ(rows->frame_count(), 1);
  CHECK(!rows->animated());
  CHECK_EQ(rows->repetition_count(), 0);
  // A first image smaller than the canvas leaves the rest transparent.
  auto small = open(gif(3, 2, {{1, 1, 2, 1, "GB", 1, 10, false, true}}));
  CHECK_EQ(letters(canvas(*small, 0)), std::string("....GB"));
  // One larger than the canvas makes it larger, as Wuffs reads it.
  auto large = open(gif(1, 1, {{1, 0, 2, 1, "GB"}}));
  CHECK((large->size() == EncodedImage::Size{3, 1}));
}

TEST(image_animation_gif_sample_as_ffmpeg) {
  auto image = open(sample("image-48x32.gif"));
  CHECK(image != nullptr);
  CHECK((image->size() == EncodedImage::Size{48, 32}));
  CHECK_EQ(image->frame_count(), 6);
  CHECK_EQ(image->repetition_count(), 3);
  const uint64_t expected[] = {0xae23e8894a5f1e98, 0xae23e8894a5f1e98, 0x1ab3af9ade4e24b1,
                               0x1ab3af9ade4e24b1, 0x3abbe95f0242042e, 0x3abbe95f0242042e};
  for (int i = 0; i < 6; ++i) {
    EncodedImage::Frame f;
    CHECK(image->frame(i, f));
    CHECK_EQ(f.duration_ms, 100);  // ffprobe
    CHECK_EQ(fnv(canvas(*image, i)), expected[i]);
  }
}

// Blending and disposal of an animated WebP, by hand on a canvas of 4 x 2.
TEST(image_animation_webp_blend_and_dispose) {
  const uint32_t red = 0xFFFF0000, half_blue = 0x800000FF, green = 0xFF00FF00;
  auto image = open(webp(4, 2,
                         {{0, 0, 4, 2, red, 40},
                          {2, 0, 2, 2, half_blue, 50},                     // over the red
                          {0, 0, 2, 1, half_blue, 60, true, true},         // in place of it, then cleared
                          {2, 0, 1, 1, green, 70}},
                         3));
  CHECK(image != nullptr);
  CHECK(image->format() == EncodedImage::Format::kWebp);
  CHECK_EQ(std::string(image->mime()), std::string("image/webp"));
  CHECK_EQ(image->frame_count(), 4);
  CHECK_EQ(image->repetition_count(), 2);  // three times in all
  const uint32_t r = 0xFF0000FF, g = 0xFF00FF00;
  // Half blue on red: 128 of blue, 255 * 127 / 255 = 127 of red.
  const uint32_t mixed = 0xFF80007F, clear = 0, blue = 0x80FF0000;
  const Pixels expected[] = {{r, r, r, r, r, r, r, r},
                             {r, r, mixed, mixed, r, r, mixed, mixed},
                             {blue, blue, mixed, mixed, r, r, mixed, mixed},
                             {clear, clear, g, mixed, r, r, mixed, mixed}};
  for (int i = 0; i < 4; ++i) CHECK(canvas(*image, i) == expected[i]);
  struct Row { int duration, required, disposal; bool replace, alpha; };
  const Row rows[] = {{40, -1, 1, false, false}, {50, 0, 1, false, false}, {60, 1, 2, true, true}, {70, 2, 1, false, true}};
  for (int i = 0; i < 4; ++i) {
    EncodedImage::Frame f;
    CHECK(image->frame(i, f));
    CHECK_EQ(f.duration_ms, rows[i].duration);
    CHECK_EQ(f.required, rows[i].required);
    CHECK_EQ(int(f.disposal), rows[i].disposal);
    CHECK_EQ(f.blend == EncodedImage::Blend::kSource, rows[i].replace);
    CHECK_EQ(f.has_alpha, rows[i].alpha);
  }
  // Premultiplied: 0x80 of blue instead of 0xFF.
  CodecResult result;
  CHECK_EQ(canvas(*image, 2, &result, EncodedImage::Alpha::kPremultiplied)[0], 0x80800000u);
}

TEST(image_animation_webp_samples_as_ffmpeg) {
  auto image = open(sample("image-48x32.webp"));
  CHECK(image != nullptr);
  CHECK_EQ(image->frame_count(), 3);
  CHECK_EQ(image->repetition_count(), 1);  // "loop 2" plays it twice
  const uint64_t expected[] = {0x4e95b0123b2cc16c, 0xf81363d7ba0ff7ad, 0x4a2c6175151b5e82};
  for (int i = 0; i < 3; ++i) {
    EncodedImage::Frame f;
    CHECK(image->frame(i, f));
    CHECK_EQ(f.duration_ms, 200);  // ffprobe
    CHECK_EQ(fnv(canvas(*image, i)), expected[i]);
  }
  // Lossy: the pixels of libwebp itself, as built in Pillow 12.2.0.
  auto lossy = open(sample("image-64x48.webp"));
  CHECK(lossy->opaque());
  CHECK_EQ(lossy->frame_count(), 1);
  CHECK_EQ(lossy->repetition_count(), 0);
  EncodedImage::Frame only;  // a still image is one image of the whole canvas
  CHECK(lossy->frame(0, only));
  CHECK((only.rect == EncodedImage::Rect{0, 0, 64, 48}));
  CHECK_EQ(only.required, EncodedImage::kNoFrame);
  CHECK(!only.has_alpha);
  CHECK(!lossy->frame(1, only));
  CHECK_EQ(fnv(canvas(*lossy, 0)), uint64_t(0xc252c71cda8e8ee8));
  auto alpha = open(sample("image-64x48-alpha.webp"));
  CHECK(!alpha->opaque());
  CHECK_EQ(fnv(canvas(*alpha, 0)), uint64_t(0xf2117c850fca1e59));
}

// SkAndroidCodec's sizes: both formats scale, and round.
TEST(image_animation_reduced_sizes) {
  auto big = open(gif(5, 3, {{0, 0, 5, 3, "RRRRRRRRRRRRRRR"}}));
  using Size = EncodedImage::Size;
  CHECK((big->sampled_size(1) == Size{5, 3}));
  CHECK((big->sampled_size(2) == Size{3, 2}));   // 2.5 and 1.5, rounded up
  CHECK((big->sampled_size(3) == Size{2, 1}));   // 1.67 and 1
  CHECK((big->sampled_size(100) == Size{1, 1}));
  // 5 / 3 = 1: no sample size comes near without being too small, the image is read whole.
  CHECK((big->size_to_decode({3, 2}) == Size{5, 3}));
  // 48x32 to 20x10: by 2, 24x16; by 3, 16x11 would be too narrow. To 16x11: by 3 exactly.
  auto larger = open(sample("image-48x32.gif"));
  CHECK((larger->size_to_decode({20, 10}) == Size{24, 16}));
  CHECK((larger->size_to_decode({16, 11}) == Size{16, 11}));
  CHECK((big->size_to_decode({50, 30}) == Size{5, 3}));  // drawn larger afterwards
  Pixels p(6);
  CHECK(big->decode(0, {3, 2}, EncodedImage::Alpha::kPremultiplied, p.data(), 12) == CodecResult::kSuccess);
  CHECK_EQ(letters(p), std::string("RRRRRR"));
  CHECK(big->decode(0, {6, 3}, EncodedImage::Alpha::kPremultiplied, p.data(), 24) == CodecResult::kInvalidScale);
  CHECK(big->decode(0, {0, 1}, EncodedImage::Alpha::kPremultiplied, p.data(), 24) == CodecResult::kInvalidScale);
  CHECK(big->decode(0, {3, 2}, EncodedImage::Alpha::kPremultiplied, p.data(), 8) == CodecResult::kInvalidParameters);
  // libwebp scales a still image to any size; an animated one is only given whole.
  CHECK((open(sample("image-64x48.webp"))->size_to_decode({10, 7}) == Size{10, 7}));
  CHECK((open(sample("image-48x32.webp"))->size_to_decode({10, 7}) == Size{48, 32}));
}

TEST(image_animation_webp_regions) {
  auto image = open(sample("image-64x48.webp"));
  const Pixels whole = canvas(*image, 0);
  EncodedImage::Rect region{11, 7, 31, 27};
  CHECK(image->readable_region(region));
  CHECK((region == EncodedImage::Rect{10, 6, 31, 27}));
  CHECK((image->sampled_region_size(1, region) == EncodedImage::Size{21, 21}));
  CHECK((image->sampled_region_size(2, region) == EncodedImage::Size{10, 10}));
  Pixels part(21 * 21);
  CHECK(image->decode_region(region, {21, 21}, EncodedImage::Alpha::kPremultiplied, part.data(), 84) == CodecResult::kSuccess);
  // Inside the region the chroma is interpolated as in the whole picture; its edge has no neighbour.
  int differences = 0;
  for (int y = 1; y < 20; ++y) {
    for (int x = 1; x < 20; ++x) differences += part[size_t(y * 21 + x)] != whole[size_t((y + 6) * 64 + x + 10)];
  }
  CHECK_EQ(differences, 0);
  EncodedImage::Rect outside{60, 40, 70, 50};
  CHECK(!image->readable_region(outside));
  EncodedImage::Rect any{0, 0, 2, 2};
  CHECK(!open(sample("image-48x32.gif"))->readable_region(any));
}

// Cut at every length: refused, or the beginning of the picture and transparent pixels.
TEST(image_animation_cut_files) {
  for (const char* name : {"image-48x32.gif", "image-48x32.webp", "image-64x48.webp", "image-64x48-alpha.webp"}) {
    const Bytes file = sample(name);
    CHECK(file.size() > 700);
    for (size_t n = 0; n < file.size(); ++n) read_everything(Bytes(file.begin(), file.begin() + std::ptrdiff_t(n)), 2);
  }
  // The lossy picture cut in its middle: its first rows are those of the whole one, the last are clear.
  const Bytes file = sample("image-64x48.webp");
  const Pixels whole = canvas(*open(file), 0);
  CodecResult result;
  auto cut = open(Bytes(file.begin(), file.begin() + std::ptrdiff_t(file.size() * 3 / 4)));
  CHECK(cut != nullptr);
  const Pixels begun = canvas(*cut, 0, &result);
  CHECK(result == CodecResult::kIncompleteInput);
  // One row of macroblocks was read: 16 rows, less the 8 the loop filter of the next one can still
  // change (kFilterExtraRows) and the last, whose chroma is interpolated with the row below.
  size_t rows = 0;
  while (rows < 48 && begun[rows * 64] != 0) ++rows;
  CHECK_EQ(rows, size_t(7));
  CHECK(std::equal(whole.begin(), whole.begin() + std::ptrdiff_t(rows * 64), begun.begin()));
  CHECK(std::all_of(begun.begin() + std::ptrdiff_t(rows * 64), begun.end(), [](uint32_t p) { return p == 0; }));
  // A GIF cut in its second image has two, of which the last is not complete.
  const Bytes two = gif(4, 1, {{0, 0, 4, 1, "RRRR"}, {0, 0, 4, 1, "GGGG"}});
  auto incomplete = open(Bytes(two.begin(), two.end() - 5));
  CHECK_EQ(incomplete->frame_count(), 2);
  EncodedImage::Frame f;
  CHECK(incomplete->frame(1, f));
  CHECK(!f.complete);
  CHECK(incomplete->frame(0, f));
  CHECK(f.complete);
  CHECK(open(Bytes(two.begin(), two.begin() + 8), &result) == nullptr);
  CHECK(result == CodecResult::kIncompleteInput);
  CHECK(open(Bytes(64, 0), &result) == nullptr);
  CHECK(result == CodecResult::kUnimplemented);
}

TEST(image_animation_random_bytes) {
  std::mt19937 random(20261227);
  for (const char* name : {"image-48x32.gif", "image-48x32.webp", "image-64x48.webp", "image-64x48-alpha.webp"}) {
    const Bytes file = sample(name);
    for (int round = 0; round < 1500; ++round) {
      Bytes b = file;
      for (int k = 1 + int(random() % 6); k > 0; --k) b[random() % b.size()] = uint8_t(random());
      read_everything(b, 3);
      if (round % 3) continue;
      // Noise behind a valid beginning.
      b = file;
      for (size_t i = 12 + random() % 60; i < b.size(); ++i) b[i] = uint8_t(random());
      read_everything(b, 3);
    }
  }
}

// Files that claim much more than they hold: nothing is allocated for the canvas before its size
// is checked, and a chain of dependent images costs neither the stack nor a quadratic time.
TEST(image_animation_hostile_sizes) {
  // 65535 x 65535 would take 17 GB.
  auto huge = open(gif(65535, 65535, {{0, 0, 1, 1, "R"}, {0, 0, 1, 1, "G"}}));
  CHECK(huge != nullptr);
  CHECK((huge->size() == EncodedImage::Size{65535, 65535}));
  CHECK_EQ(huge->frame_count(), 2);
  uint32_t one = 0;
  CHECK(huge->decode(0, {1, 1}, EncodedImage::Alpha::kPremultiplied, &one, 4) == CodecResult::kOutOfMemory);
  CHECK(huge->decode(1, {1, 1}, EncodedImage::Alpha::kPremultiplied, &one, 4) == CodecResult::kOutOfMemory);
  // The largest WebP picture, but only its header; then a canvas of 2^24 a side.
  Bytes chunks;
  Bytes header = vp8l(16383, 16383, 0xFF102030);
  header.resize(6);
  chunk(chunks, "VP8L", header);
  auto wide = open(riff(chunks));
  if (wide) CHECK(wide->decode(0, {1, 1}, EncodedImage::Alpha::kPremultiplied, &one, 4) != CodecResult::kSuccess);
  CHECK(open(webp(1 << 24, 1 << 24, {{0, 0, 1, 1, 0xFF000000}}, 0)) == nullptr);

  // 20000 images, each drawn on the one before.
  std::vector<GifFrame> gif_chain{{0, 0, 2, 1, "RR"}};
  std::vector<WebpFrame> webp_chain{{0, 0, 4, 1, 0xFFFF0000}};
  for (int i = 1; i < 20000; ++i) {
    gif_chain.push_back({i % 2, 0, 1, 1, i % 4 < 2 ? "G" : "B"});
    webp_chain.push_back({i % 2 * 2, 0, 1, 1, i % 4 < 2 ? 0xFF00FF00 : 0xFF0000FF});
  }
  const Bytes files[] = {gif(2, 1, gif_chain), webp(4, 1, webp_chain, 0)};
  for (const Bytes& file : files) {
    std::unique_ptr<EncodedImage> image;
    std::string last;
    const double count_time = seconds_of([&] {
      image = open(file);
      CHECK_EQ(image->frame_count(), 20000);
    });
    const double decode_time = seconds_of([&] { last = letters(canvas(*image, 19999)); });
    // 19999 % 4 = 3: blue on the right, green or blue on the left from 19998 (% 4 = 2: blue).
    CHECK_EQ(last, std::string(image->format() == EncodedImage::Format::kGif ? "BB" : "BRBR"));
    CHECK(count_time < 20 && decode_time < 20);
  }
}

// The worst order for SkFrameHolder: every image restores the one before it, so that the search for
// the required one goes back to the start.
TEST(image_animation_long_restore_chain) {
  std::vector<GifFrame> frames{{0, 0, 2, 1, "RR"}};
  for (int i = 1; i < 20000; ++i) frames.push_back({0, 0, 1, 1, "G", 3});
  const Bytes file = gif(2, 1, frames);
  const double time = seconds_of([&] {
    auto image = open(file);
    CHECK_EQ(image->frame_count(), 20000);
    EncodedImage::Frame f;
    CHECK(image->frame(19999, f));
    CHECK_EQ(f.required, 0);
    CHECK_EQ(letters(canvas(*image, 19999)), std::string("GR"));
  });
  CHECK(time < 20);
}

// --- AnimatedImageDrawable and Movie (framework-bridge/animated_image.h) ---------------------------

namespace {

constexpr int64_t kMs = 1000000;

std::unique_ptr<AnimatedImage> animated(const Bytes& file, int width, int height, SkIRect crop) {
  auto image = open(file);
  return AnimatedImage::make(*image, width, height, crop, nullptr, nullptr, false);
}

// What it draws at `now` on a clear canvas, and the delay it gives.
std::string drawn(AnimatedImage& image, int width, int height, int64_t now, int64_t& next) {
  Pixels pixels(size_t(width) * size_t(height), 0);
  auto canvas = SkCanvas::MakeRasterDirect(SkImageInfo::Make(width, height, kRGBA_8888_SkColorType, kPremul_SkAlphaType),
                                           pixels.data(), size_t(width) * 4);
  next = image.draw(canvas.get(), now);
  return letters(pixels);
}

std::string movie_at(GifMovie& movie, uint32_t ms) {
  movie.set_time(ms);
  const SkBitmap& b = movie.bitmap();
  CHECK(b.readyToDraw());
  Pixels p;
  for (int y = 0; y < b.height(); ++y) for (int x = 0; x < b.width(); ++x) p.push_back(*b.getAddr32(x, y));
  return letters(p);
}

}  // namespace

// AnimatedImageDrawable::drawStaging, the times worked out from its source.
TEST(animated_image_plays_in_time) {
  // Shown 50 ms, 100 ms (0 in the file: at most 10 ms counts as 100 for a GIF) and 2 s, twice.
  auto image = animated(gif(4, 1, {{0, 0, 4, 1, "RRRR", 1, 5}, {0, 0, 4, 1, "GGGG", 1, 0}, {0, 0, 4, 1, "BBBB", 1, 200}}, 1), 4,
                        1, SkIRect::MakeWH(4, 1));
  CHECK(image != nullptr);
  std::vector<float> rates;
  image->set_frame_rate_listener([&](float fps) { rates.push_back(fps); });
  CHECK_EQ(image->repetition_count(), 1);
  CHECK(!image->running());
  struct Step { int64_t ms; const char* shown; int64_t next; };
  int64_t next = 0;
  auto play = [&](int64_t start, const std::vector<Step>& steps) {
    for (const Step& s : steps) {
      CHECK_EQ(drawn(*image, 4, 1, start + s.ms * kMs, next), std::string(s.shown));
      CHECK_EQ(next, s.next);
    }
  };
  const int64_t start = 5000 * kMs;
  play(start - 1000 * kMs, {{0, "RRRR", 0}, {500, "RRRR", 0}});  // not started: no next drawing
  CHECK(image->start());
  CHECK(!image->start());
  play(start, {{0, "RRRR", 50}, {49, "RRRR", 1}, {50, "GGGG", 100}, {60, "GGGG", 90}, {150, "BBBB", 2000},
               {2150, "RRRR", 50}, {2200, "GGGG", 100}, {2300, "BBBB", -1}, {2301, "BBBB", 0}});
  CHECK(!image->running());
  CHECK(!image->stop());
  // Again, from the first image. Hidden for ten seconds, it does not skip: the next image is shown
  // for its whole duration.
  CHECK(image->start());
  play(start + 60000 * kMs, {{0, "RRRR", 50}, {10000, "GGGG", 100}, {10100, "BBBB", 2000}});
  CHECK(image->stop());
  play(start + 80000 * kMs, {{0, "BBBB", 0}});
  // start tells the rate before going back to the first image: after the end, the duration is
  // SkAnimatedImage::kFinished (-1), which HWUI divides by all the same.
  CHECK((rates == std::vector<float>{20.0f, 0.0f, -1000.0f, 0.0f}));
  // Without end, then once.
  image->set_repetition_count(-1);
  CHECK(image->start());
  play(start + 90000 * kMs, {{0, "RRRR", 50}, {50, "GGGG", 100}, {150, "BBBB", 2000}, {2150, "RRRR", 50}, {2200, "GGGG", 100},
                             {2300, "BBBB", 2000}, {4300, "RRRR", 50}});
  CHECK(image->stop());
  image->set_repetition_count(0);
  CHECK(image->start());
  play(start + 99000 * kMs, {{0, "RRRR", 50}, {50, "GGGG", 100}, {150, "BBBB", -1}});
  // Drawn less than a millisecond before the next image, it still asks for a drawing (0: stopped).
  CHECK(image->start());
  play(start + 110000 * kMs, {{0, "RRRR", 50}});
  CHECK_EQ(drawn(*image, 4, 1, start + 110050 * kMs - 1, next), std::string("RRRR"));
  CHECK_EQ(next, int64_t(1));
}

TEST(animated_image_properties) {
  const Bytes file = gif(4, 1, {{0, 0, 4, 1, "RGBW"}, {0, 0, 4, 1, "WWWW"}});
  int64_t next = 0;
  auto image = animated(file, 4, 1, SkIRect::MakeWH(4, 1));
  image->set_mirrored(true);
  CHECK_EQ(drawn(*image, 4, 1, 0, next), std::string("WBGR"));
  image->set_mirrored(false);
  image->set_bounds(SkRect::MakeXYWH(1, 1, 8, 2));  // twice as large, elsewhere
  CHECK(image->filter_bitmap());  // SkAnimatedImage's default
  CHECK(image->set_filter_bitmap(false));
  CHECK(!image->set_filter_bitmap(false));
  CHECK(!image->filter_bitmap());
  CHECK_EQ(drawn(*image, 10, 4, 0, next), std::string("...........RRGGBBWW..RRGGBBWW..........."));
  CHECK(image->set_filter_bitmap(true));
  CHECK(image->filter_bitmap());
  auto cropped = animated(file, 4, 1, SkIRect::MakeXYWH(1, 0, 2, 1));
  CHECK_EQ(drawn(*cropped, 3, 1, 0, next), std::string("GB."));
  cropped->set_color_filter(SkColorFilters::Blend(SK_ColorRED, SkBlendMode::kSrcIn));
  CHECK_EQ(drawn(*cropped, 3, 1, 0, next), std::string("RR."));
  cropped->set_alpha(128);
  Pixels p(1);
  auto canvas = SkCanvas::MakeRasterDirect(SkImageInfo::Make(1, 1, kRGBA_8888_SkColorType, kPremul_SkAlphaType), p.data(), 4);
  cropped->draw(canvas.get(), 0);
  CHECK_EQ(p[0], 0x80000080u);
  CHECK_EQ(cropped->alpha(), 128);
  // Three bitmaps of 4 x 1, four when an image restores the one before; more than the pixels alone.
  const size_t keep = animated(file, 4, 1, SkIRect::MakeWH(4, 1))->byte_size();
  const size_t restore = animated(gif(4, 1, {{0, 0, 4, 1, "RGBW"}, {0, 0, 4, 1, "WWWW", 3}}), 4, 1, SkIRect::MakeWH(4, 1))->byte_size();
  CHECK_EQ(restore - keep, size_t(16));
  CHECK(animated(file, 4, 1, SkIRect::MakeWH(5, 1)) == nullptr);
  CHECK(animated(gif(65535, 65535, {{0, 0, 1, 1, "R"}, {0, 0, 1, 1, "G"}}), 1, 1, SkIRect::MakeWH(1, 1)) == nullptr);
}

// GIFMovie.cpp's composition, which is not that of the other test on the same images: the canvas
// starts in the background colour of the palette (9, 9, 9) when the first image has no transparent
// entry, and a cleared rectangle takes the low byte of that colour everywhere, alpha included.
TEST(animated_image_movie) {
  const std::vector<GifFrame> frames = {{0, 0, 4, 3, "RRRRRRRRRRRR", 1, 5}, {1, 1, 2, 2, "G..G", 3, 6}, {0, 0, 2, 2, "BBBB", 2, 7},
                                        {3, 2, 1, 1, "W", 1, 0}, {0, 0, 1, 3, "G.G", 0, 200, false, true}};
  const Bytes file = gif(4, 3, frames, 0);
  auto movie = GifMovie::open(file);
  CHECK(movie != nullptr);
  CHECK_EQ(movie->width(), 4);
  CHECK_EQ(movie->height(), 3);
  CHECK_EQ(movie->duration(), 2180u);
  CHECK_EQ(movie_at(*movie, 0), std::string("RRRRRRRRRRRR"));
  CHECK(!movie->set_time(50));  // the last instant of the first image
  CHECK(movie->set_time(51));
  CHECK(!movie->set_time(51));
  CHECK_EQ(movie_at(*movie, 51), std::string("RRRRRGRRRRGR"));
  CHECK_EQ(movie_at(*movie, 111), std::string("BBRRBBRRRRRR"));
  CHECK_EQ(movie_at(*movie, 181), std::string("G?RR??RRGRRW"));
  CHECK_EQ(*movie->bitmap().getAddr32(1, 0), 0x09090909u);
  CHECK_EQ(movie_at(*movie, 0), std::string("RRRRRRRRRRRR"));  // backwards: from the start
  CHECK_EQ(movie_at(*movie, uint32_t(-5)), std::string("G?RR??RRGRRW"));  // no later than the duration
  // The first image leaves the background visible, or nothing when it has a transparent entry.
  auto small = GifMovie::open(gif(3, 1, {{1, 0, 1, 1, "R"}}));
  CHECK_EQ(movie_at(*small, 0), std::string("?R?"));
  CHECK_EQ(*small->bitmap().getAddr32(0, 0), 0xFF090909u);
  CHECK_EQ(movie_at(*GifMovie::open(gif(3, 1, {{1, 0, 2, 1, ".R"}})), 0), std::string("..R"));
  // An image that sticks out is cut, where Wuffs makes the canvas larger.
  auto out = GifMovie::open(gif(2, 1, {{0, 0, 2, 1, "RR"}, {1, 0, 2, 2, "GBWW"}, {5, 0, 1, 1, "W"}}));
  CHECK_EQ(out->width(), 2);
  CHECK_EQ(movie_at(*out, 200), std::string("RG"));
  CHECK_EQ(movie_at(*out, 300), std::string("RG"));
  // giflib reads the file to its trailer or not at all.
  for (size_t n = 6; n < file.size(); ++n) {
    auto cut = GifMovie::open(Bytes(file.begin(), file.begin() + std::ptrdiff_t(n)));
    CHECK(cut != nullptr);
    CHECK_EQ(cut->width(), 0);
    CHECK_EQ(cut->duration(), 0u);
    CHECK(!cut->bitmap().readyToDraw());
  }
  CHECK(GifMovie::open(Bytes(file.begin(), file.begin() + 5)) == nullptr);
  CHECK(GifMovie::open(sample("image-48x32.webp")) == nullptr);
  // The sample of FFmpeg: every image as FFmpeg gives it.
  auto real = GifMovie::open(sample("image-48x32.gif"));
  CHECK_EQ(real->duration(), 600u);
  const uint64_t expected[] = {0xae23e8894a5f1e98, 0xae23e8894a5f1e98, 0x1ab3af9ade4e24b1,
                               0x1ab3af9ade4e24b1, 0x3abbe95f0242042e, 0x3abbe95f0242042e};
  for (int i = 0; i < 6; ++i) {
    real->set_time(uint32_t(i * 100 + 50));
    const auto* p = static_cast<const uint32_t*>(real->bitmap().getPixels());
    CHECK_EQ(fnv(Pixels(p, p + 48 * 32)), expected[i]);
  }
}

TEST(animated_image_hostile_files) {
  // An image of 65535 x 65535 in a few bytes, then a screen as large around a small one.
  Bytes huge = gif(4, 4, {{0, 0, 1, 1, "R"}});
  const size_t descriptor = 13 + 24 + 8;
  CHECK_EQ(int(huge[descriptor]), 0x2C);
  for (size_t i = 5; i < 9; ++i) huge[descriptor + i] = 0xFF;
  CHECK_EQ(GifMovie::open(huge)->width(), 0);
  auto screen = GifMovie::open(gif(65535, 65535, {{0, 0, 1, 1, "R"}}));
  CHECK_EQ(screen->width(), 65535);
  CHECK(!screen->bitmap().readyToDraw());
  std::mt19937 random(1227);
  const Bytes file = sample("image-48x32.gif");
  for (int round = 0; round < 800; ++round) {
    Bytes b = file;
    for (int k = 1 + int(random() % 3); k > 0; --k) b[random() % b.size()] = uint8_t(random());
    if (auto movie = GifMovie::open(b); movie && int64_t(movie->width()) * movie->height() < 1 << 20) {
      for (uint32_t ms : {0u, 250u, 600u, 100u}) {
        movie->set_time(ms);
        movie->bitmap();
      }
    }
    auto image = open(b);
    if (!image || int64_t(image->size().width) * image->size().height > 1 << 20) continue;
    const auto size = image->size();
    auto drawable = AnimatedImage::make(*image, size.width, size.height, SkIRect::MakeWH(size.width, size.height), nullptr,
                                        nullptr, false);
    if (!drawable) continue;
    drawable->start();
    Pixels p(16);
    auto canvas = SkCanvas::MakeRasterDirect(SkImageInfo::Make(4, 4, kRGBA_8888_SkColorType, kPremul_SkAlphaType), p.data(), 16);
    for (int64_t t = 1; t < 12; ++t) drawable->draw(canvas.get(), t * 100000 * kMs);
  }
}

// --- Bitmap.compress to WebP -------------------------------------------------------------------------

namespace {

// The names of the chunks of a WebP file, checked against its size; "?" when they do not fit.
std::string chunks(const Bytes& f) {
  auto word = [&](size_t at) { return uint32_t(f[at]) | uint32_t(f[at + 1]) << 8 | uint32_t(f[at + 2]) << 16 | uint32_t(f[at + 3]) << 24; };
  if (f.size() < 12 || std::string(f.begin(), f.begin() + 4) != "RIFF" || word(4) + 8 != f.size()) return "?";
  std::string names;
  size_t at = 12;
  while (at + 8 <= f.size()) {
    names += std::string(f.begin() + std::ptrdiff_t(at), f.begin() + std::ptrdiff_t(at + 4)) + ",";
    at += 8 + word(at + 4) + (word(at + 4) & 1);
  }
  return at == f.size() ? names : "?";
}

}  // namespace

// FFmpeg 9.0.2 and Pillow 12.2.0 read the lossless file of `straight` as the same pixels too.
TEST(image_animation_encode_webp) {
  using aa::bridge::encode_webp;
  using aa::bridge::WebpCompression;
  const EncodedImage::Size size{61, 43};
  std::mt19937 random(27);
  // Smooth colours, with an alpha that goes from 0 to 255; then the same premultiplied and opaque.
  Pixels straight, premultiplied, opaque;
  for (int y = 0; y < size.height; ++y) {
    for (int x = 0; x < size.width; ++x) {
      const uint32_t c[3] = {uint32_t(x * 4), uint32_t(y * 5), uint32_t(x + y) + random() % 8};
      const uint32_t a = std::min(255u, uint32_t(x * 6));
      opaque.push_back(c[0] | c[1] << 8 | c[2] << 16 | 0xFF000000u);
      straight.push_back(a == 0 ? 0 : (opaque.back() & 0xFFFFFF) | a << 24);
      auto times = [&](uint32_t v) { return (v * a + 127) / 255; };
      premultiplied.push_back(times(c[0]) | times(c[1]) << 8 | times(c[2]) << 16 | a << 24);
    }
  }
  auto encode = [&](const Pixels& p, EncodedImage::Alpha alpha, WebpCompression c, int quality) {
    return encode_webp(p.data(), size, size_t(size.width) * 4, alpha, c, quality);
  };
  auto decoded = [&](const Bytes& file, EncodedImage::Alpha alpha) {
    Pixels p(size_t(size.width) * size_t(size.height));
    auto image = open(file);
    CHECK(image != nullptr);
    CHECK((image->size() == size));
    CHECK(image->decode(0, size, alpha, p.data(), size_t(size.width) * 4) == CodecResult::kSuccess);
    return p;
  };
  constexpr auto kStraight = EncodedImage::Alpha::kUnpremultiplied;
  constexpr auto kPremultiplied = EncodedImage::Alpha::kPremultiplied;
  for (int quality : {0, 75, 100}) {
    const Bytes file = encode(straight, kStraight, WebpCompression::kLossless, quality);
    CHECK_EQ(chunks(file), std::string("VP8X,ICCP,VP8L,"));  // the sRGB profile of the bitmap
    CHECK(decoded(file, kStraight) == straight);
    // Premultiplied colours are divided by their alpha first, to the nearest (either one of a tie).
    const Pixels divided = decoded(encode(premultiplied, kPremultiplied, WebpCompression::kLossless, quality), kStraight);
    for (size_t i = 0; i < divided.size(); ++i) {
      const int a = int(premultiplied[i] >> 24);
      CHECK_EQ(int(divided[i] >> 24), a);
      for (int shift = 0; shift < 24; shift += 8) {
        CHECK(std::abs(int(divided[i] >> shift & 0xFF) * a - int(premultiplied[i] >> shift & 0xFF) * 255) * 2 <= a);
      }
    }
  }
  size_t before = 0;
  int64_t worst = INT64_MAX;
  for (int quality : {0, 30, 60, 90, 100}) {
    const Bytes file = encode(opaque, kStraight, WebpCompression::kLossy, quality);
    CHECK_EQ(chunks(file), std::string("VP8X,ICCP,VP8 ,"));
    const Pixels p = decoded(file, kStraight);
    int64_t error = 0;
    for (size_t i = 0; i < p.size(); ++i) {
      for (int shift = 0; shift < 32; shift += 8) {
        const int d = int(p[i] >> shift & 0xFF) - int(opaque[i] >> shift & 0xFF);
        error += d * d;
      }
    }
    CHECK(file.size() > before);
    CHECK(error < worst);
    before = file.size(), worst = error;
  }
  CHECK(worst < int64_t(opaque.size()) * 3 * 16);  // 36 dB at least at the best quality
  // The alpha of a lossy picture has its own chunk, without loss.
  const Bytes lossy = encode(straight, kStraight, WebpCompression::kLossy, 50);
  CHECK_EQ(chunks(lossy), std::string("VP8X,ICCP,ALPH,VP8 ,"));
  const Pixels back = decoded(lossy, kStraight);
  for (size_t i = 0; i < back.size(); ++i) CHECK_EQ(back[i] >> 24, straight[i] >> 24);
  // The largest side, and what is refused.
  const Pixels line(16384, 0xFF00FF00u);
  CHECK_EQ(open(encode_webp(line.data(), {16383, 1}, 16383 * 4, kStraight, WebpCompression::kLossless, 0))->size().width, 16383);
  CHECK(encode_webp(line.data(), {16384, 1}, 16384 * 4, kStraight, WebpCompression::kLossless, 0).empty());
  CHECK(encode_webp(line.data(), {1, 16384}, 4, kStraight, WebpCompression::kLossy, 0).empty());
  CHECK(encode_webp(line.data(), {0, 1}, 4, kStraight, WebpCompression::kLossy, 50).empty());
  CHECK(encode_webp(line.data(), {4, 1}, 15, kStraight, WebpCompression::kLossy, 50).empty());
}
