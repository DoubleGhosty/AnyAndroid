// The encoders of MediaCodec (framework-bridge/media_encoder.h): what they encode is decoded by the
// decoders of media_codec_mf.h and compared with what went in: a sound's pitch and level, the colours of
// known pictures, their number, their times, the key frames and the rate.
// An encoder this Windows does not have (the CI's Windows Server, an N edition, the HEVC extension absent)
// is said, and its tests check nothing else.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <numbers>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_encoder.h"
#include "test.h"

using namespace aa;
using bridge::media::CodecConfig;
using bridge::media::DecodedBuffer;
using bridge::media::Decoder;
using bridge::media::Encoder;
using bridge::media::EncoderConfig;
using bridge::media::kFlagCodecConfig;
using bridge::media::kFlagEndOfStream;
using bridge::media::kFlagKeyFrame;
using bridge::media::OutputFormat;

namespace {

bool skip_without_encoder(const char* mime) {
  std::string why;
  if (bridge::media::encoder_available(mime, &why)) return false;
  std::printf("  (%s : encodeur absent, test non exécuté : %s)\n", mime, why.c_str());
  return true;
}

struct Encoded {
  std::vector<OutputFormat> formats;
  std::vector<std::vector<uint8_t>> configs;
  std::vector<DecodedBuffer> units;
  size_t ends = 0;
  bool config_first = true;  // the format, then the configuration, then the units
};

Encoded collect(std::deque<DecodedBuffer>& out) {
  Encoded e;
  for (DecodedBuffer& b : out) {
    if (b.format_change) {
      if (!e.units.empty() || !e.configs.empty()) e.config_first = false;
      e.formats.push_back(b.format);
      continue;
    }
    if (b.flags & kFlagCodecConfig) {
      if (!e.units.empty() || e.formats.empty()) e.config_first = false;
      e.configs.push_back(b.data);
      continue;
    }
    if (b.eos) ++e.ends;
    if (!b.data.empty()) e.units.push_back(b);
  }
  return e;
}

size_t bytes_of(const std::vector<DecodedBuffer>& units, size_t from, size_t to) {
  size_t n = 0;
  for (size_t i = from; i < to && i < units.size(); ++i) n += units[i].data.size();
  return n;
}

// --- Sound ---

std::vector<uint8_t> sine(double hertz, int32_t rate, int32_t channels, size_t frames, double level) {
  std::vector<uint8_t> pcm;
  pcm.reserve(frames * size_t(channels) * 2);
  for (size_t i = 0; i < frames; ++i) {
    for (int32_t c = 0; c < channels; ++c) {
      // Each channel an octave above the one before.
      const double x = std::sin(2 * std::numbers::pi * hertz * double(1 << c) * double(i) / rate);
      const auto v = uint16_t(int16_t(std::lround(x * level * 32767)));
      pcm.push_back(uint8_t(v & 0xFF));
      pcm.push_back(uint8_t(v >> 8));
    }
  }
  return pcm;
}

std::vector<int16_t> decode_aac(const Encoded& e, int32_t rate, int32_t channels) {
  std::vector<int16_t> pcm;
  CodecConfig config;
  config.mime = "audio/mp4a-latm";
  config.sample_rate = rate;
  config.channels = channels;
  config.csd0 = e.formats.at(0).csd0;
  std::string error;
  auto decoder = Decoder::create(config, &error);
  CHECK(decoder != nullptr);
  if (!decoder) return pcm;
  std::deque<DecodedBuffer> out;
  for (const DecodedBuffer& u : e.units) CHECK(decoder->queue(u.data, u.pts_us, 0, out, &error));
  CHECK(decoder->queue({}, 0, kFlagEndOfStream, out, &error));
  for (const DecodedBuffer& b : out) {
    if (b.format_change) CHECK_EQ(b.format.channels, channels);
    if (b.format_change) CHECK_EQ(b.format.sample_rate, rate);
    for (size_t i = 0; i + 1 < b.data.size(); i += 2) pcm.push_back(int16_t(uint16_t(b.data[i]) | uint16_t(b.data[i + 1]) << 8));
  }
  return pcm;
}

// The level of `hertz` in a channel between two frames (Goertzel), as a fraction of full scale.
double level_of(const std::vector<int16_t>& pcm, int32_t rate, int32_t channels, int32_t channel, double hertz, size_t from, size_t to) {
  double re = 0, im = 0;
  size_t n = 0;
  for (size_t i = from; i < to && (i + 1) * size_t(channels) <= pcm.size(); ++i, ++n) {
    const double a = 2 * std::numbers::pi * hertz * double(i) / rate, x = pcm[i * size_t(channels) + size_t(channel)] / 32767.0;
    re += x * std::cos(a), im += x * std::sin(a);
  }
  return n ? 2 * std::sqrt(re * re + im * im) / double(n) : 0;
}

EncoderConfig aac(int32_t rate, int32_t channels, int32_t bitrate) {
  EncoderConfig c;
  c.mime = "audio/mp4a-latm";
  c.sample_rate = rate, c.channels = channels, c.bitrate = bitrate;
  return c;
}

// --- Pictures ---

struct Yuv {
  uint8_t y, u, v;
};

// Four flat quarters whose colours move on with each picture.
Yuv quarter(int quarter_index, int picture) {
  static constexpr Yuv kColors[] = {{81, 90, 240}, {145, 54, 34}, {41, 240, 110}, {210, 16, 146}, {128, 128, 128}};
  return kColors[(quarter_index + picture / 5) % 5];
}

// With `noise`, the luma is that of a noise of its own, over the first picture's colours.
std::vector<uint8_t> picture(int32_t w, int32_t h, int index, bool nv12, int noise = 0) {
  std::vector<uint8_t> p(size_t(w) * size_t(h) * 3 / 2);
  uint32_t seed = uint32_t(index) * 7919u + 1;
  if (noise) index = 0;
  for (int32_t y = 0; y < h; ++y) {
    for (int32_t x = 0; x < w; ++x) {
      seed = seed * 1664525u + 1013904223u;
      const int n = noise ? int(seed >> 16) % noise : 0;
      p[size_t(y) * size_t(w) + size_t(x)] = uint8_t(quarter((x * 2 >= w ? 1 : 0) + (y * 2 >= h ? 2 : 0), index).y + n);
    }
  }
  const size_t luma = size_t(w) * size_t(h);
  const int32_t cw = w / 2, ch = h / 2;
  for (int32_t y = 0; y < ch; ++y) {
    for (int32_t x = 0; x < cw; ++x) {
      const Yuv c = quarter((x * 2 >= cw ? 1 : 0) + (y * 2 >= ch ? 2 : 0), index);
      const size_t at = size_t(y) * size_t(cw) + size_t(x);
      p[nv12 ? luma + 2 * at : luma + at] = c.u;
      p[nv12 ? luma + 2 * at + 1 : luma + luma / 4 + at] = c.v;
    }
  }
  return p;
}

EncoderConfig video(const char* mime, int32_t w, int32_t h, int32_t bitrate, float rate, float interval) {
  EncoderConfig c;
  c.mime = mime;
  c.width = w, c.height = h, c.bitrate = bitrate, c.frame_rate = rate, c.key_interval_s = interval;
  c.bitrate_mode = bridge::media::kBitrateModeCbr;
  return c;
}

// Decodes, and compares the middle of each quarter of each picture with what went in (`first`: its index).
void check_pictures(const Encoded& e, const char* mime, int32_t w, int32_t h, int first = 0) {
  CodecConfig config;
  config.mime = mime;
  config.width = w, config.height = h;
  config.csd0 = e.formats.at(0).csd0, config.csd1 = e.formats.at(0).csd1;
  std::string error;
  auto decoder = Decoder::create(config, &error);
  CHECK(decoder != nullptr);
  if (!decoder) return;
  std::deque<DecodedBuffer> out;
  for (const DecodedBuffer& u : e.units) CHECK(decoder->queue(u.data, u.pts_us, 0, out, &error));
  CHECK(decoder->queue({}, 0, kFlagEndOfStream, out, &error));
  int worst = 0;
  size_t count = 0;
  for (const DecodedBuffer& b : out) {
    if (b.format_change) {
      CHECK_EQ(b.format.width, w);
      CHECK_EQ(b.format.height, h);
    }
    if (b.data.size() != size_t(w) * size_t(h) * 3 / 2) continue;
    CHECK_EQ(b.pts_us, e.units.at(count).pts_us);
    for (int q = 0; q < 4; ++q) {
      const size_t x = size_t(w) * (q & 1 ? 3 : 1) / 4, y = size_t(h) * (q & 2 ? 3 : 1) / 4;
      const size_t luma = size_t(w) * size_t(h), chroma = y / 2 * size_t(w / 2) + x / 2;
      const Yuv want = quarter(q, first + int(count));
      worst = std::max({worst, std::abs(int(b.data[y * size_t(w) + x]) - want.y), std::abs(int(b.data[luma + chroma]) - want.u),
                        std::abs(int(b.data[luma + luma / 4 + chroma]) - want.v)});
    }
    ++count;
  }
  CHECK_EQ(count, e.units.size());
  if (worst > 6) std::printf("  %s : écart de couleur %d\n", mime, worst);
  CHECK(worst <= 6);
}

std::vector<size_t> key_frames(const Encoded& e) {
  std::vector<size_t> keys;
  for (size_t i = 0; i < e.units.size(); ++i) {
    if (e.units[i].flags & kFlagKeyFrame) keys.push_back(i);
  }
  return keys;
}

void check_video(const char* mime) {
  constexpr int32_t kWidth = 176, kHeight = 144;
  for (const bool nv12 : {false, true}) {
    EncoderConfig config = video(mime, kWidth, kHeight, 500000, 10, 1);
    config.color_format = nv12 ? bridge::media::kColorYUV420SemiPlanar : bridge::media::kColorYUV420Planar;
    std::string error;
    auto encoder = Encoder::create(config, &error);
    CHECK(encoder != nullptr);
    if (!encoder) {
      std::printf("  %s\n", error.c_str());
      return;
    }
    std::deque<DecodedBuffer> out;
    // Uneven times, and a key frame asked for in between.
    std::vector<int64_t> times;
    for (int i = 0; i < 25; ++i) {
      times.push_back(5000 + int64_t(i) * 100000 + i % 3 * 777);
      if (i == 13) encoder->request_key_frame();
      CHECK(encoder->queue(picture(kWidth, kHeight, i, nv12), times.back(), i == 24 ? kFlagEndOfStream : 0, out, &error));
    }
    const Encoded e = collect(out);
    CHECK(e.config_first);
    CHECK_EQ(e.formats.size(), size_t(1));
    CHECK_EQ(e.configs.size(), size_t(1));
    CHECK_EQ(e.units.size(), size_t(25));
    CHECK_EQ(e.ends, size_t(1));
    if (e.formats.empty() || e.units.size() != 25) return;
    CHECK(e.units.back().eos);
    std::vector<int64_t> got;
    for (const DecodedBuffer& u : e.units) got.push_back(u.pts_us);
    CHECK_EQ(got, times);
    const std::vector<size_t> keys = key_frames(e);
    // One a second at ten pictures a second, and the one asked for (from which the interval may start again).
    for (size_t wanted : {size_t(0), size_t(10), size_t(13)}) CHECK(std::find(keys.begin(), keys.end(), wanted) != keys.end());
    CHECK(keys.size() <= 5);
    const OutputFormat& f = e.formats[0];
    CHECK(!f.audio);
    CHECK_EQ(f.encoded_mime, std::string(mime));
    CHECK_EQ(f.width, kWidth);
    CHECK_EQ(f.height, kHeight);
    CHECK(f.profile != 0);
    CHECK(f.level != 0);
    std::vector<uint8_t> sets = f.csd0;
    sets.insert(sets.end(), f.csd1.begin(), f.csd1.end());
    CHECK_EQ(sets, e.configs[0]);
    check_pictures(e, mime, kWidth, kHeight);
  }
}

// Noise at a rate, then at another: each within its margin.
void check_rate(const char* mime, int noise) {
  EncoderConfig config = video(mime, 320, 240, 400000, 30, 1);
  std::string error;
  auto encoder = Encoder::create(config, &error);
  CHECK(encoder != nullptr);
  if (!encoder) return;
  std::deque<DecodedBuffer> out;
  for (int i = 0; i < 180; ++i) {
    if (i == 90) encoder->set_bitrate(800000);
    CHECK(encoder->queue(picture(320, 240, i, true, noise), int64_t(i) * 33333, 0, out, &error));
  }
  const Encoded e = collect(out);
  CHECK_EQ(e.units.size(), size_t(180));
  const double before = double(bytes_of(e.units, 30, 90)) * 8 / 2 / 1000, after = double(bytes_of(e.units, 120, 180)) * 8 / 2 / 1000;
  if (std::abs(before - 400) > 120 || std::abs(after - 800) > 240) std::printf("  %s : %.0f puis %.0f kbit/s\n", mime, before, after);
  CHECK(std::abs(before - 400) <= 120);
  CHECK(std::abs(after - 800) <= 240);
}

}  // namespace

TEST(media_encoder_list) {
  CHECK_EQ(bridge::media::encoder_descriptions().size(), size_t(3));
  std::string error;
  EncoderConfig config;
  config.mime = "video/x-vnd.on2.vp8";
  CHECK(Encoder::create(config, &error) == nullptr);
  CHECK(!error.empty());
}

TEST(media_encoder_aac) {
  if (skip_without_encoder("audio/mp4a-latm")) return;
  const bridge::media::EncoderLimits limits = bridge::media::encoder_limits("audio/mp4a-latm");
  for (int32_t rate : {16000, 44100, 48000}) {
    CHECK(std::find(limits.sample_rates.begin(), limits.sample_rates.end(), rate) != limits.sample_rates.end());
  }
  for (const auto& [rate, channels, bitrate] : {std::tuple{44100, 1, 96000}, std::tuple{48000, 2, 128000}, std::tuple{16000, 1, 32000}}) {
    std::string error;
    auto encoder = Encoder::create(aac(rate, channels, bitrate), &error);
    CHECK(encoder != nullptr);
    if (!encoder) return;
    // 1.5 s of sound up to its last sample: what is at the end must come out.
    const size_t frames = size_t(rate) * 3 / 2;
    const std::vector<uint8_t> pcm = sine(500, rate, channels, frames, 0.5);
    std::deque<DecodedBuffer> out;
    // Pieces that are not whole access units.
    constexpr int64_t kStart = 1000000;
    for (size_t at = 0; at < pcm.size();) {
      const size_t n = std::min<size_t>(3000, pcm.size() - at);
      const int64_t time = kStart + int64_t(at / 2 / size_t(channels)) * 1000000 / rate;
      CHECK(encoder->queue({pcm.data() + at, n}, time, 0, out, &error));
      at += n;
    }
    CHECK(encoder->queue({}, kStart + 1500000, kFlagEndOfStream, out, &error));
    const Encoded e = collect(out);
    CHECK(e.config_first);
    CHECK_EQ(e.formats.size(), size_t(1));
    CHECK_EQ(e.configs.size(), size_t(1));
    CHECK_EQ(e.ends, size_t(1));
    if (e.formats.empty() || e.units.empty()) return;
    CHECK(e.units.back().eos);
    CHECK_EQ(e.formats[0].csd0, e.configs[0]);
    int32_t csd_rate = 0, csd_channels = 0;
    CHECK(bridge::media::parse_audio_specific_config(e.configs[0], csd_rate, csd_channels));
    CHECK_EQ(csd_rate, rate);
    CHECK_EQ(csd_channels, channels);
    CHECK_EQ(int(e.configs[0][0] >> 3), 2);  // AAC LC
    // 1024 samples a unit, from the first input's time.
    for (size_t i = 0; i < e.units.size(); ++i) CHECK(std::llabs(e.units[i].pts_us - (kStart + int64_t(i) * 1024 * 1000000 / rate)) <= 5);
    const double kbps = double(bytes_of(e.units, 0, e.units.size())) * 8 / (double(e.units.size()) * 1024 / rate) / 1000;
    if (std::abs(kbps * 1000 - bitrate) > bitrate * 0.25) std::printf("  aac %d Hz : %.0f kbit/s pour %d\n", rate, kbps, bitrate);
    CHECK(std::abs(kbps * 1000 - bitrate) <= bitrate * 0.25);
    const std::vector<int16_t> decoded = decode_aac(e, rate, channels);
    const size_t got = decoded.size() / size_t(channels);
    CHECK_EQ(e.units.size(), (frames + 1600 + 1023) / 1024);
    CHECK_EQ(got, e.units.size() * 1024);
    for (int32_t c = 0; c < channels; ++c) {
      const double hertz = 500.0 * (1 << c);
      const double level = level_of(decoded, rate, channels, c, hertz, 4096, frames);
      const double other = level_of(decoded, rate, channels, c, hertz * 1.37, 4096, frames);
      if (std::abs(level - 0.5) > 0.03) std::printf("  aac %d Hz, canal %d : niveau %.3f\n", rate, c, level);
      CHECK(std::abs(level - 0.5) <= 0.03);
      CHECK(other < 0.01);
    }
    // Where the sound starts and stops in what is decoded: C2SoftAacEnc's delay, and nothing lost at either end.
    const auto loud = [](int16_t s) { return std::abs(int(s)) > 6000; };
    const auto start = size_t(std::find_if(decoded.begin(), decoded.end(), loud) - decoded.begin()) / size_t(channels);
    const auto stop = got - size_t(std::find_if(decoded.rbegin(), decoded.rend(), loud) - decoded.rbegin()) / size_t(channels);
    if (start < 1600 - 64 || start > 1600 + 64 || stop < 1600 + frames - 64 || stop > 1600 + frames + 64) {
      std::printf("  aac %d Hz : son de %zu à %zu, sur %zu\n", rate, start, stop, frames);
    }
    CHECK(start >= 1600 - 64 && start <= 1600 + 64);
    CHECK(stop >= 1600 + frames - 64 && stop <= 1600 + frames + 64);
  }
}

TEST(media_encoder_aac_gap) {
  if (skip_without_encoder("audio/mp4a-latm")) return;
  std::string error;
  auto encoder = Encoder::create(aac(48000, 1, 64000), &error);
  CHECK(encoder != nullptr);
  if (!encoder) return;
  const std::vector<uint8_t> pcm = sine(500, 48000, 1, 1024, 0.5);
  std::deque<DecodedBuffer> out;
  // Ten access units, a hole of a second, ten more: the times follow the input's (C2SoftAacEnc's anchor).
  for (int i = 0; i < 10; ++i) CHECK(encoder->queue(pcm, int64_t(i) * 1024 * 1000000 / 48000, 0, out, &error));
  for (int i = 0; i < 10; ++i) CHECK(encoder->queue(pcm, 1213333 + int64_t(i) * 1024 * 1000000 / 48000, 0, out, &error));
  const Encoded e = collect(out);
  bool after = false;
  for (size_t i = 1; i < e.units.size(); ++i) {
    CHECK(e.units[i].pts_us > e.units[i - 1].pts_us);
    after = after || e.units[i].pts_us == 1213333;
  }
  CHECK(after);
  // Flushed: the configuration again, then a stream of its own.
  encoder->flush();
  out.clear();
  CHECK(encoder->queue(pcm, 7000000, kFlagEndOfStream, out, &error));
  const Encoded again = collect(out);
  CHECK_EQ(again.configs.size(), size_t(1));
  CHECK_EQ(again.ends, size_t(1));
  CHECK(!again.units.empty());
  if (!again.units.empty()) CHECK_EQ(again.units[0].pts_us, int64_t(7000000));
  // A rate and a channel count it does not have.
  CHECK(Encoder::create(aac(8001, 1, 64000), &error) == nullptr);
  CHECK(Encoder::create(aac(48000, 17, 64000), &error) == nullptr);
  CHECK(Encoder::create(aac(0, 0, 0), &error) == nullptr);
}

TEST(media_encoder_avc) {
  if (skip_without_encoder("video/avc")) return;
  check_video("video/avc");
}

TEST(media_encoder_hevc) {
  if (skip_without_encoder("video/hevc")) return;
  check_video("video/hevc");
  // The thread's x87 registers are usable after it (media_encoder.cpp, GiveBackMmx).
  volatile long double third = 1.0L;
  third = third / 3;
  CHECK(std::abs(double(third) - 1.0 / 3) < 1e-9);
}

TEST(media_encoder_rate) {
  if (!skip_without_encoder("video/avc")) check_rate("video/avc", 24);
  if (!skip_without_encoder("video/hevc")) check_rate("video/hevc", 40);
}

TEST(media_encoder_key_interval) {
  if (skip_without_encoder("video/avc")) return;
  for (const auto& [interval, keys] : {std::pair{0.0f, size_t(40)}, std::pair{-1.0f, size_t(1)}, std::pair{0.5f, size_t(4)}}) {
    std::string error;
    auto encoder = Encoder::create(video("video/avc", 96, 64, 300000, 20, interval), &error);
    CHECK(encoder != nullptr);
    if (!encoder) return;
    std::deque<DecodedBuffer> out;
    for (int i = 0; i < 40; ++i) CHECK(encoder->queue(picture(96, 64, i, false), int64_t(i) * 50000, 0, out, &error));
    CHECK_EQ(key_frames(collect(out)).size(), keys);
  }
}

TEST(media_encoder_video_limits) {
  if (skip_without_encoder("video/avc")) return;
  std::string error;
  for (const auto& [w, h] : {std::pair{0, 0}, std::pair{32, 32}, std::pair{101, 100}, std::pair{100, 101}, std::pair{4096, 64}, std::pair{-64, 64}}) {
    error.clear();
    CHECK(Encoder::create(video("video/avc", w, h, 100000, 30, 1), &error) == nullptr);
    CHECK(!error.empty());
  }
  // Sizes that are not multiples of a block, the largest side, an input shorter than a picture, and a
  // time that goes back: a picture for each, its own time kept.
  for (const auto& [w, h] : {std::pair{34, 34}, std::pair{98, 66}, std::pair{1920, 1080}, std::pair{2048, 64}}) {
    auto encoder = Encoder::create(video("video/avc", w, h, 2000000, 30, 1), &error);
    CHECK(encoder != nullptr);
    if (!encoder) continue;
    std::deque<DecodedBuffer> out;
    CHECK(encoder->queue(picture(w, h, 0, false), 1000, 0, out, &error));
    CHECK(encoder->queue(picture(w, h, 1, false), 500, 0, out, &error));
    const Encoded e = collect(out);
    CHECK_EQ(e.units.size(), size_t(2));
    if (e.units.size() != 2) continue;
    CHECK_EQ(e.units[1].pts_us, int64_t(500));
    check_pictures(e, "video/avc", w, h);
    CHECK(encoder->queue(std::vector<uint8_t>(10, 1), 2000, 0, out, &error));
    // Flushed: the next picture is a key frame; the end alone is an empty buffer.
    encoder->flush();
    out.clear();
    CHECK(encoder->queue(picture(w, h, 2, false), 9000, 0, out, &error));
    CHECK(encoder->queue({}, 9500, kFlagEndOfStream, out, &error));
    const Encoded f = collect(out);
    CHECK_EQ(f.units.size(), size_t(1));
    CHECK_EQ(f.ends, size_t(1));
    if (!f.units.empty()) CHECK(f.units[0].flags & kFlagKeyFrame);
    CHECK(out.back().eos && out.back().data.empty());
  }
}

TEST(media_encoder_colors) {
  if (skip_without_encoder("video/avc")) return;
  EncoderConfig config = video("video/avc", 96, 64, 300000, 20, 1);
  config.color_standard = 4, config.color_range = 2, config.color_transfer = 3;
  std::string error;
  auto encoder = Encoder::create(config, &error);
  CHECK(encoder != nullptr);
  if (!encoder) return;
  std::deque<DecodedBuffer> out;
  CHECK(encoder->queue(picture(96, 64, 0, false), 0, kFlagEndOfStream, out, &error));
  const Encoded e = collect(out);
  CHECK_EQ(e.formats.size(), size_t(1));
  if (e.formats.empty()) return;
  CHECK_EQ(e.formats[0].color_standard, 4);
  CHECK_EQ(e.formats[0].color_range, 2);
  CHECK_EQ(e.formats[0].color_transfer, 3);
}
