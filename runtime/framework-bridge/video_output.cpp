#include "framework-bridge/video_output.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

#include "common/clock.h"
#include "common/log.h"
#include "dex-engine/runtime.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

constexpr int32_t kBt709 = 1, kBt601Pal = 2, kBt601Ntsc = 4, kBt2020 = 6, kFullRange = 1, kLimitedRange = 2, kSdrVideo = 3;

// Y'CbCr to R'G'B' (ITU-R BT.601, BT.709, BT.2020), in fixed point: samples << 7 times factors
// of 13 bits, their high halves added with 4 bits of fraction.
struct Factors {
  int32_t luma_offset;
  int16_t y, rv, gu, gv, bu;
};

Factors factors_of(const VideoColors& colors) {
  double kr = 0.299, kb = 0.114;
  if (colors.standard == kBt709) kr = 0.2126, kb = 0.0722;
  if (colors.standard == kBt2020) kr = 0.2627, kb = 0.0593;
  const double kg = 1 - kr - kb;
  const bool full = colors.range == kFullRange;
  const double luma = full ? 1.0 : 255.0 / 219, chroma = full ? 1.0 : 255.0 / 224;
  auto fixed = [](double v) { return int16_t(v * 8192 + (v < 0 ? -0.5 : 0.5)); };
  return {full ? 0 : 16,
          fixed(luma),
          fixed(chroma * 2 * (1 - kr)),
          fixed(-chroma * 2 * (1 - kb) * kb / kg),
          fixed(-chroma * 2 * (1 - kr) * kr / kg),
          fixed(chroma * 2 * (1 - kb))};
}

int32_t high(int32_t sample, int16_t factor) { return (sample * factor) >> 16; }

uint32_t channel(int32_t v) { return uint32_t(std::clamp((v + 8) >> 4, 0, 255)); }

// One row; `u` and `v` hold a sample for two pixels.
void convert_row(const Factors& f, const uint8_t* y, const uint8_t* u, const uint8_t* v, int32_t width, uint32_t* out) {
  int32_t x = 0;
#if defined(__SSE2__)
  const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi16(8), middle = _mm_set1_epi16(128),
                offset = _mm_set1_epi16(int16_t(f.luma_offset)), opaque = _mm_set1_epi8(-1);
  const __m128i fy = _mm_set1_epi16(f.y), frv = _mm_set1_epi16(f.rv), fgu = _mm_set1_epi16(f.gu),
                fgv = _mm_set1_epi16(f.gv), fbu = _mm_set1_epi16(f.bu);
  auto eight = [&](const uint8_t* p) { return _mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)); };
  auto chroma = [&](const uint8_t* p) {
    int32_t four;
    std::memcpy(&four, p, 4);
    const __m128i c = _mm_cvtsi32_si128(four);
    return _mm_slli_epi16(_mm_sub_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(c, c), zero), middle), 7);
  };
  auto finish = [&](__m128i c) { return _mm_packus_epi16(_mm_srai_epi16(_mm_add_epi16(c, half), 4), zero); };
  for (; x + 8 <= width; x += 8) {
    const __m128i luma =
        _mm_mulhi_epi16(_mm_slli_epi16(_mm_sub_epi16(_mm_unpacklo_epi8(eight(y + x), zero), offset), 7), fy);
    const __m128i cu = chroma(u + x / 2), cv = chroma(v + x / 2);
    const __m128i r = finish(_mm_add_epi16(luma, _mm_mulhi_epi16(cv, frv)));
    const __m128i g = finish(_mm_add_epi16(luma, _mm_add_epi16(_mm_mulhi_epi16(cu, fgu), _mm_mulhi_epi16(cv, fgv))));
    const __m128i b = finish(_mm_add_epi16(luma, _mm_mulhi_epi16(cu, fbu)));
    const __m128i rg = _mm_unpacklo_epi8(r, g), ba = _mm_unpacklo_epi8(b, opaque);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x), _mm_unpacklo_epi16(rg, ba));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x + 4), _mm_unpackhi_epi16(rg, ba));
  }
#endif
  for (; x < width; ++x) {
    const int32_t luma = high((y[x] - f.luma_offset) * 128, f.y);
    const int32_t cu = (u[x / 2] - 128) * 128, cv = (v[x / 2] - 128) * 128;
    out[x] = 0xFF000000u | channel(luma + high(cu, f.bu)) << 16 | channel(luma + high(cu, f.gu) + high(cv, f.gv)) << 8 |
             channel(luma + high(cv, f.rv));
  }
}

// Where a row or column of the result is taken: `first` and `second`, `weight` / 256 of the latter.
struct Sample {
  int32_t first, second;
  int16_t weight;
};

// GL_LINEAR over the `length` pixels from `start` of a line of `count`, stretched to `wanted`: the
// centres of the pixels are matched, and nothing is read past half a pixel of the ends.
std::vector<Sample> samples(double start, double length, int32_t count, int32_t wanted) {
  std::vector<Sample> out(static_cast<size_t>(wanted));
  const double low = start + 0.5, high = std::max(low, start + length - 0.5);
  for (int32_t i = 0; i < wanted; ++i) {
    const double at = std::clamp(start + (i + 0.5) * length / wanted, low, high) - 0.5;
    const auto fixed = int64_t(at * 256 + 0.5);
    Sample& s = out[size_t(i)];
    s.first = std::min(int32_t(fixed >> 8), count - 1);
    s.second = std::min(s.first + 1, count - 1);
    s.weight = int16_t(fixed & 255);
  }
  return out;
}

uint32_t mixed(uint32_t a, uint32_t b, uint32_t weight) {
  uint32_t out = 0;
  for (int shift = 0; shift < 32; shift += 8) {
    const uint32_t c = ((a >> shift) & 255) * (256 - weight) + ((b >> shift) & 255) * weight + 128;
    out |= (c >> 8) << shift;
  }
  return out;
}

#if defined(__SSE2__)
// Eight channels: a + (b - a) * weight / 256, the weights as 16-bit numbers.
__m128i mixed(__m128i a, __m128i b, __m128i weight) {
  const __m128i whole = _mm_set1_epi16(256), half = _mm_set1_epi16(128);
  const __m128i sum = _mm_add_epi16(_mm_mullo_epi16(a, _mm_sub_epi16(whole, weight)), _mm_mullo_epi16(b, weight));
  return _mm_srli_epi16(_mm_add_epi16(sum, half), 8);
}
#endif

// One row in another width; `weights`: those of `columns`, four times each.
void scale_row(const uint32_t* in, const std::vector<Sample>& columns, const int16_t* weights, uint32_t* out) {
  size_t x = 0;
#if defined(__SSE2__)
  const __m128i zero = _mm_setzero_si128();
  auto two = [&](uint32_t a, uint32_t b) {
    return _mm_unpacklo_epi8(_mm_unpacklo_epi32(_mm_cvtsi32_si128(int32_t(a)), _mm_cvtsi32_si128(int32_t(b))), zero);
  };
  for (; x + 2 <= columns.size(); x += 2) {
    const Sample &s = columns[x], &t = columns[x + 1];
    const __m128i weight = _mm_loadu_si128(reinterpret_cast<const __m128i*>(weights + x * 4));
    const __m128i pair = mixed(two(in[s.first], in[t.first]), two(in[s.second], in[t.second]), weight);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(out + x), _mm_packus_epi16(pair, zero));
  }
#endif
  for (; x < columns.size(); ++x) {
    out[x] = mixed(in[columns[x].first], in[columns[x].second], uint32_t(weights[x * 4]));
  }
}

void mix_rows(const uint32_t* a, const uint32_t* b, int16_t weight, int32_t width, uint32_t* out) {
  int32_t x = 0;
#if defined(__SSE2__)
  const __m128i zero = _mm_setzero_si128(), all = _mm_set1_epi16(weight);
  for (; x + 4 <= width; x += 4) {
    const __m128i p = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + x));
    const __m128i q = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + x));
    const __m128i low = mixed(_mm_unpacklo_epi8(p, zero), _mm_unpacklo_epi8(q, zero), all);
    const __m128i high_half = mixed(_mm_unpackhi_epi8(p, zero), _mm_unpackhi_epi8(q, zero), all);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x), _mm_packus_epi16(low, high_half));
  }
#endif
  for (; x < width; ++x) out[x] = mixed(a[x], b[x], uint32_t(weight));
}

// A picture of width x height turned clockwise, by squares that stay in the processor's cache.
void turn(const uint32_t* in, int32_t width, int32_t height, int32_t rotation, uint32_t* out) {
  if (rotation == 180) {
    std::reverse_copy(in, in + size_t(width) * size_t(height), out);
    return;
  }
  constexpr int32_t kSquare = 32;
  for (int32_t top = 0; top < height; top += kSquare) {
    for (int32_t left = 0; left < width; left += kSquare) {
      for (int32_t y = top; y < std::min(top + kSquare, height); ++y) {
        const uint32_t* row = in + size_t(y) * size_t(width);
        for (int32_t x = left; x < std::min(left + kSquare, width); ++x) {
          const int32_t to_x = rotation == 90 ? height - 1 - y : y, to_y = rotation == 90 ? x : width - 1 - x;
          out[size_t(to_y) * size_t(height) + size_t(to_x)] = row[x];
        }
      }
    }
  }
}

// A Surface, with the reference held of its native object.
struct Target {
  rt::Runtime& rt;
  int64_t surface;
  Target(rt::Runtime& r, int64_t s) : rt(r), surface(s) {}
  Target(const Target&) = delete;
  Target& operator=(const Target&) = delete;
  ~Target() {
    try {
      rt::Runtime::Scope scope(rt, "VideoOutput");  // it may be the last one: Java listeners go with it
      release_native_surface(surface);
    } catch (...) {  // the end of the runtime
    }
  }
};

std::shared_ptr<Target> target_of(rt::Runtime& rt, int64_t surface) {
  if (!surface || !retain_native_surface(surface)) return nullptr;
  return std::make_shared<Target>(rt, surface);
}

}  // namespace

VideoColors with_default_colors(VideoColors c, int32_t width, int32_t height) {
  int32_t standard = kBt709;
  if (width >= 3840 || height >= 3840 || int64_t(width) * height >= 3840 * 1634) {
    standard = kBt2020;
  } else if ((width <= 720 && height > 480 && height <= 576) || (height <= 720 && width > 480 && width <= 576)) {
    standard = kBt601Pal;
  } else if ((width <= 720 && height <= 480) || (height <= 720 && width <= 480)) {
    standard = kBt601Ntsc;
  }
  if (!c.range) c.range = kLimitedRange;
  if (!c.standard) c.standard = standard;
  if (!c.transfer) c.transfer = kSdrVideo;
  return c;
}

VideoColors picture_colors(const media::OutputFormat& format, const VideoColors& wanted) {
  return with_default_colors({format.color_standard ? format.color_standard : wanted.standard,
                              format.color_range ? format.color_range : wanted.range,
                              format.color_transfer ? format.color_transfer : wanted.transfer},
                             format.width, format.height);
}

media::OutputFormat surface_format(media::OutputFormat format, int32_t color_format, const VideoColors& wanted) {
  constexpr int32_t kColorFormatSurface = 0x7F000789;
  const VideoColors colors = picture_colors(format, wanted);
  format.color_format = color_format ? color_format : kColorFormatSurface;
  format.color_standard = colors.standard, format.color_range = colors.range, format.color_transfer = colors.transfer;
  return format;
}

media::OutputFormat buffer_format(media::OutputFormat format, const VideoColors& wanted) {
  if (!format.color_standard) format.color_standard = wanted.standard;
  if (!format.color_range) format.color_range = wanted.range;
  if (!format.color_transfer) format.color_transfer = wanted.transfer;
  return format;
}

void yuv_to_rgba(const uint8_t* yuv, int32_t width, int32_t height, bool semi_planar, const VideoColors& colors,
                 uint32_t* out) {
  const Factors f = factors_of(colors);
  const size_t w = size_t(width), cw = (w + 1) / 2, ch = (size_t(height) + 1) / 2;
  const uint8_t* chroma = yuv + w * size_t(height);
  std::vector<uint8_t> apart(semi_planar ? cw * 2 : 0);
  for (size_t row = 0; row < size_t(height); ++row) {
    const uint8_t* u = chroma + row / 2 * cw;
    const uint8_t* v = u + cw * ch;
    if (semi_planar) {
      if (row % 2 == 0) {
        const uint8_t* uv = chroma + row / 2 * cw * 2;
        for (size_t i = 0; i < cw; ++i) apart[i] = uv[2 * i], apart[cw + i] = uv[2 * i + 1];
      }
      u = apart.data(), v = u + cw;
    }
    convert_row(f, yuv + row * w, u, v, width, out + row * w);
  }
}

void fit_picture(const uint32_t* in, int32_t in_width, int32_t in_height, int32_t rotation, bool crop, uint32_t* out,
                 int32_t width, int32_t height) {
  if (in_width <= 0 || in_height <= 0 || width <= 0 || height <= 0) return;
  // The window in the picture's own directions, and the part of the picture shown in it.
  const bool sideways = rotation == 90 || rotation == 270;
  const int32_t to_width = sideways ? height : width, to_height = sideways ? width : height;
  double left = 0, top = 0, from_width = in_width, from_height = in_height;
  if (crop) {
    const double shape = double(to_width) / to_height;
    if (from_width > from_height * shape) {
      left = (from_width - from_height * shape) / 2;
      from_width = from_height * shape;
    } else {
      top = (from_height - from_width / shape) / 2;
      from_height = from_width / shape;
    }
  }
  const std::vector<Sample> columns = samples(left, from_width, in_width, to_width);
  const std::vector<Sample> rows = samples(top, from_height, in_height, to_height);
  std::vector<int16_t> weights(size_t(to_width) * 4);
  for (size_t x = 0; x < columns.size(); ++x) std::fill_n(weights.data() + x * 4, 4, columns[x].weight);

  static thread_local std::vector<uint32_t> upright;  // the picture scaled, before it is turned
  if (rotation) upright.resize(size_t(width) * size_t(height));
  uint32_t* scaled = rotation ? upright.data() : out;
  // The two rows of the picture around the one wanted, scaled in width.
  std::vector<uint32_t> above(columns.size()), below(columns.size());
  int32_t above_row = -1, below_row = -1;
  auto widen = [&](int32_t row, std::vector<uint32_t>& to) {
    scale_row(in + size_t(row) * size_t(in_width), columns, weights.data(), to.data());
  };
  for (size_t y = 0; y < rows.size(); ++y) {
    const Sample& r = rows[y];
    if (above_row != r.first) {
      if (below_row == r.first) {
        above.swap(below);
        std::swap(above_row, below_row);
      } else {
        widen(above_row = r.first, above);
      }
    }
    if (r.weight != 0 && below_row != r.second) widen(below_row = r.second, below);
    uint32_t* line = scaled + y * size_t(to_width);
    if (r.weight == 0) {
      std::copy(above.begin(), above.end(), line);
    } else {
      mix_rows(above.data(), below.data(), r.weight, to_width, line);
    }
  }
  if (rotation) turn(scaled, to_width, to_height, rotation, out);
}

struct VideoOutput::State {
  struct Picture {
    std::vector<uint8_t> yuv;
    media::OutputFormat format;
    int64_t when = 0;
    Done done;
  };

  explicit State(rt::Runtime& r) : rt(r) {}

  rt::Runtime& rt;
  std::mutex lock;
  std::condition_variable changed;
  std::deque<Picture> pictures;
  std::shared_ptr<Target> target;             // null: detached
  std::vector<std::shared_ptr<Target>> past;  // let go by the thread: that takes the runtime's lock
  Options options;
  bool closed = false;

  // The thread's own.
  PixelBufferPool converted, fitted;

  void run() {
    for (;;) {
      Picture picture;
      std::shared_ptr<Target> to;
      std::vector<std::shared_ptr<Target>> gone;
      Options how;
      {
        std::unique_lock<std::mutex> guard(lock);
        changed.wait(guard, [&] { return closed || !pictures.empty() || !past.empty(); });
        gone.swap(past);
        if (pictures.empty()) {
          if (closed) break;
          continue;
        }
        picture = std::move(pictures.front());
        pictures.pop_front();
        to = target;
        how = options;
      }
      int64_t shown_at = -1;
      try {
        if (to) {
          const auto consumer = native_surface_consumer(to->surface);
          shown_at = consumer ? queue(*consumer, picture, how) : present(*to, picture, how);
        }
      } catch (...) {  // a Java listener's exception, or the end of the runtime: no caller to give it to
      }
      try {
        if (picture.done) picture.done(shown_at);
      } catch (...) {
      }
    }
    target.reset();
  }

  std::shared_ptr<PixelBuffer> convert(const Picture& p, const Options& how, VideoColors& colors) {
    const int32_t w = p.format.width, h = p.format.height;
    colors = picture_colors(p.format, how.colors);
    const size_t chroma = size_t((w + 1) / 2) * size_t((h + 1) / 2) * 2;
    if (w <= 0 || h <= 0 || p.yuv.size() < size_t(w) * size_t(h) + chroma) return nullptr;
    auto out = converted.take(size_t(w) * size_t(h));
    yuv_to_rgba(p.yuv.data(), w, h, p.format.color_format == media::kColorYUV420SemiPlanar, colors, out->data.data());
    return out;
  }

  // To a SurfaceTexture: at once, with its time. Waits for room when none may be dropped.
  int64_t queue(ImageConsumer& consumer, const Picture& p, const Options& how) {
    VideoColors colors;
    QueuedImage image;
    image.pixels = convert(p, how, colors);
    if (!image.pixels) return -1;
    image.width = p.format.width, image.height = p.format.height;
    image.timestamp = p.when;
    // HAL_TRANSFORM_ROT_90, _180, _270.
    image.transform = how.rotation == 90 ? 4 : how.rotation == 180 ? 3 : how.rotation == 270 ? 7 : 0;
    image.data_space = colors.standard << 16 | colors.transfer << 22 | colors.range << 27;  // android_dataspace
    image.droppable = how.may_drop;
    while ((!how.may_drop || consumer.paces_producers()) && !consumer.has_room(50'000'000)) {
      std::lock_guard<std::mutex> guard(lock);
      if (closed) break;
    }
    if (auto listener = consumer.queue_image(std::move(image))) {
      rt::Runtime::Scope scope(rt, "VideoOutput");
      listener(rt);
    }
    return p.when;
  }

  // Whether the next picture is due as well: a window then only shows that one.
  bool overtaken(int64_t when) {
    std::lock_guard<std::mutex> guard(lock);
    const int64_t now = clock::monotonic_nanos();
    return when <= now && !pictures.empty() && pictures.front().when <= now;
  }

  int64_t present(const Target& to, const Picture& p, const Options& how) {
    int32_t w = 0, h = 0;
    if (overtaken(p.when) || !native_surface_size(to.surface, w, h)) return -1;
    VideoColors colors;
    std::shared_ptr<PixelBuffer> pixels = convert(p, how, colors);
    if (!pixels) return -1;
    if (how.rotation != 0 || w != p.format.width || h != p.format.height) {
      auto out = fitted.take(size_t(w) * size_t(h));
      fit_picture(pixels->data.data(), p.format.width, p.format.height, how.rotation, how.crop, out->data.data(), w, h);
      pixels = std::move(out);
    }
    constexpr int64_t kSecond = 1'000'000'000;
    if (const int64_t ahead = p.when - clock::monotonic_nanos(); ahead > 0 && ahead < kSecond) {
      if (!clock::precise_sleep(ahead)) std::this_thread::sleep_for(std::chrono::nanoseconds(ahead));
    }
    // Ready, it is shown even when the next one is due by now: that one is still to be converted.
    if (auto listeners = post_native_surface_frame(to.surface, std::move(pixels), w, h)) {
      rt::Runtime::Scope scope(rt, "VideoOutput");
      listeners(rt);
    }
    return clock::monotonic_nanos();
  }
};

std::shared_ptr<VideoOutput> VideoOutput::open(rt::Runtime& rt, int64_t surface, const Options& options) {
  auto state = std::make_shared<State>(rt);
  state->target = target_of(rt, surface);
  if (surface && !state->target) return nullptr;
  state->options = options;
  state->options.rotation = ((options.rotation % 360) + 360) % 360;
  std::thread([state] { state->run(); }).detach();
  return std::shared_ptr<VideoOutput>(new VideoOutput(std::move(state)));
}

VideoOutput::~VideoOutput() {
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    state_->closed = true;
  }
  state_->changed.notify_all();
}

bool VideoOutput::set_surface(int64_t surface) {
  auto target = target_of(state_->rt, surface);
  if (surface && !target) return false;
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    if (state_->target) state_->past.push_back(std::move(state_->target));
    state_->target = std::move(target);
  }
  state_->changed.notify_all();
  return true;
}

void VideoOutput::set_crop(bool crop) {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->options.crop = crop;
}

void VideoOutput::show(std::vector<uint8_t> picture, const media::OutputFormat& format, int64_t when, Done done) {
  {
    std::lock_guard<std::mutex> guard(state_->lock);
    state_->pictures.push_back({std::move(picture), format, when, std::move(done)});
  }
  state_->changed.notify_all();
}

}  // namespace aa::bridge
