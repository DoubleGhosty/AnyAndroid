// FLAC (framework-bridge/media_flac.h): the decoder written from RFC 9639, by MediaExtractor,
// MediaCodec, MediaPlayer's decoder and libmediandk.
//
// Samples (tests/e2e/data/media), made once with FFmpeg 9.0.2:
//   ffmpeg -f lavfi -i "aevalsrc=0.125*sin(880*PI*t)|0.0625*sin(880*PI*t):s=44100:d=0.34" -c:a flac
//          -sample_fmt s16 -compression_level 8 -frame_size 4096 -metadata title=Sinus
//          -metadata_header_padding 0 -bitexact sine440-s16.flac
//   ffmpeg -f lavfi -i "aevalsrc=0.125*sin(880*PI*t):s=48000:d=0.1" -c:a flac -sample_fmt s32
//          -compression_level 8 -frame_size 1152 -metadata_header_padding 0 -bitexact sine440-s24.flac
// Their packets are ffprobe's (-show_entries packet=pts,duration,size,pos), and the sums of their
// sound FFmpeg's own decoder's (ffmpeg -i <file> -c:a pcm_s16le|pcm_f32le [-af atrim=start_sample=N]
// -f md5 -). The other files are made here, bit by bit, by a writer that shares nothing with the
// decoder: known samples in, the same out.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "common/hash.h"
#include "framework-bridge/media_decoder.h"
#include "framework-bridge/media_flac.h"
#include "media_test.h"

using namespace media_test;
using bridge::media::DecodedAudio;
using bridge::media::flac_md5_matches;
using bridge::media::kFlagCodecConfig;
using bridge::media::kFlagEndOfStream;

namespace {

const char* const kS16 = "sine440-s16.flac";
const char* const kS24 = "sine440-s24.flac";
constexpr size_t kHead16 = 75, kHead24 = 60;  // where the first frame is

std::string md5(const Bytes& b) { return hash::to_hex(hash::digest(hash::Algorithm::kMd5, b)); }

using Samples = std::vector<int64_t>;

struct Writer {
  Bytes out;
  int left = 0;  // bits free in the last byte
  void put(uint64_t v, int bits) {
    for (int i = bits - 1; i >= 0; --i) {
      if (left == 0) out.push_back(0), left = 8;
      --left;
      if (v >> i & 1) out.back() = uint8_t(out.back() | 1 << left);
    }
  }
};

uint32_t crc(const Bytes& b, uint32_t polynomial, int bits) {
  uint32_t c = 0;
  for (uint8_t x : b) {
    for (int i = 7; i >= 0; --i) {
      const bool top = (c >> (bits - 1) & 1) != (x >> i & 1u);
      c = (c << 1 & ((1u << bits) - 1)) ^ (top ? polynomial : 0);
    }
  }
  return c;
}

// The residual's partitions: a Rice parameter each, or an escape and its width (negative).
struct Rice {
  int method = 0, order = 0;
  std::vector<int> parameters{4};
};
void residual(Writer& w, const Samples& r, size_t block, size_t warm, const Rice& rice) {
  w.put(uint64_t(rice.method), 2);
  w.put(uint64_t(rice.order), 4);
  const int width = rice.method ? 5 : 4;
  const size_t size = block >> rice.order;
  size_t i = warm;
  for (size_t p = 0; p < size_t(1) << rice.order; ++p) {
    const int k = rice.parameters[p % rice.parameters.size()];
    w.put(uint64_t(k < 0 ? (1 << width) - 1 : k), width);
    if (k < 0) w.put(uint64_t(-k == 32 ? 0 : -k), 5);  // -32: a width of zero
    for (; i < (p + 1) * size; ++i) {
      if (k == -32) continue;
      if (k < 0) {
        w.put(uint64_t(r[i]), -k);
        continue;
      }
      const uint64_t folded = r[i] >= 0 ? uint64_t(r[i]) * 2 : uint64_t(-r[i]) * 2 - 1;
      for (uint64_t q = 0; q < folded >> k; ++q) w.put(0, 1);
      w.put(1, 1);
      w.put(folded, k);
    }
  }
}

void subframe_head(Writer& w, int type, int wasted) {
  w.put(uint64_t(type), 7);
  w.put(wasted != 0, 1);
  if (wasted) w.put(1, wasted);  // wasted - 1 zeros and a one
}
void constant(Writer& w, int64_t v, int bits) {
  subframe_head(w, 0, 0);
  w.put(uint64_t(v), bits);
}
void verbatim(Writer& w, const Samples& s, int bits, int wasted = 0) {
  subframe_head(w, 1, wasted);
  for (int64_t v : s) w.put(uint64_t(v >> wasted), bits - wasted);
}
void fixed(Writer& w, const Samples& s, int order, int bits, const Rice& rice) {
  static constexpr int kCoefficients[5][4] = {{}, {1}, {2, -1}, {3, -3, 1}, {4, -6, 4, -1}};
  subframe_head(w, 8 + order, 0);
  Samples r = s;
  for (size_t i = 0; i < s.size(); ++i) {
    if (i < size_t(order)) w.put(uint64_t(s[i]), bits);
    else for (size_t j = 0; j < size_t(order); ++j) r[i] -= kCoefficients[order][j] * s[i - 1 - j];
  }
  residual(w, r, s.size(), size_t(order), rice);
}
void lpc(Writer& w, const Samples& s, const std::vector<int>& coefficients, int precision, int shift, int bits, const Rice& rice, int wasted = 0) {
  subframe_head(w, 31 + int(coefficients.size()), wasted);
  Samples u;
  for (int64_t v : s) u.push_back(v >> wasted);
  Samples r = u;
  for (size_t i = 0; i < u.size(); ++i) {
    if (i < coefficients.size()) {
      w.put(uint64_t(u[i]), bits - wasted);
      continue;
    }
    int64_t sum = 0;
    for (size_t j = 0; j < coefficients.size(); ++j) sum += coefficients[j] * u[i - 1 - j];
    r[i] -= sum >> shift;
  }
  w.put(uint64_t(precision - 1), 4);
  w.put(uint64_t(shift), 5);
  for (int c : coefficients) w.put(uint64_t(c), precision);
  residual(w, r, s.size(), coefficients.size(), rice);
}

struct Header {
  uint32_t block = 0;
  uint64_t number = 0;
  bool variable = false;
  int channels = 0;  // the four bits: 8 left/side, 9 side/right, 10 mid/side
  int bits = 0;      // the three bits; 0: STREAMINFO's
  int rate = 0;      // the four bits
  Bytes rate_bytes;
};
Bytes coded(uint64_t v) {
  if (v < 0x80) return {uint8_t(v)};
  int more = 1;
  while (more < 6 && v >> (6 * more + 6 - more)) ++more;
  Bytes b{uint8_t(0xFF << (7 - more) | v >> (6 * more))};
  for (int i = more - 1; i >= 0; --i) b.push_back(uint8_t(0x80 | (v >> (6 * i) & 0x3F)));
  return b;
}
Bytes frame(const Header& h, const std::function<void(Writer&)>& subframes) {
  Bytes b{0xFF, uint8_t(0xF8 | h.variable), uint8_t(0x70 | h.rate), uint8_t(h.channels << 4 | h.bits << 1)};
  b = b + coded(h.number) + be(h.block - 1, 2) + h.rate_bytes;
  b.push_back(uint8_t(crc(b, 0x07, 8)));
  Writer w;
  subframes(w);
  b = b + w.out;
  return b + be(crc(b, 0x8005, 16), 2);
}

struct Info {
  uint32_t min_block = 16, max_block = 16, rate = 44100, channels = 1, bits = 16;
  uint64_t total = 0;
  Bytes sum = Bytes(16);
};
Bytes stream_info(const Info& i, bool last = true) {
  Writer w;
  w.out = ascii("fLaC") + Bytes{uint8_t(last ? 0x80 : 0), 0, 0, 34} + be(i.min_block, 2) + be(i.max_block, 2) + Bytes(6);
  w.put(i.rate, 20), w.put(i.channels - 1, 3), w.put(i.bits - 1, 5), w.put(i.total, 36);
  return w.out + i.sum;
}

// The 16-bit samples of a file's track, and how many buffers they came in.
struct Read {
  bool opened = false;
  size_t frames = 0;
  std::vector<int64_t> times;
  Bytes bytes;
};
Read read(const Bytes& file) {
  Read r;
  auto x = open(file);
  if (!x || !x->select_track(0)) return r;
  r.opened = true;
  for (const Got& g : drain(*x)) {
    r.frames++;
    r.times.push_back(g.time_us);
    r.bytes = r.bytes + g.bytes;
  }
  return r;
}
Bytes s16(const std::vector<Samples>& channels, int bits = 16) {
  Bytes b;
  for (size_t i = 0; i < channels[0].size(); ++i) {
    for (const Samples& c : channels) {
      const int64_t v = bits > 16 ? c[i] >> (bits - 16) : c[i] * (int64_t(1) << (16 - bits));
      b.push_back(uint8_t(v)), b.push_back(uint8_t(v >> 8));
    }
  }
  return b;
}

// A tone and some noise, within `bits`.
Samples wave(size_t n, int bits, uint32_t seed, double step = 0.05) {
  std::mt19937 random(seed);
  Samples s;
  const double top = double((int64_t(1) << (bits - 1)) - 1);
  for (size_t i = 0; i < n; ++i) s.push_back(int64_t(top * (0.8 * std::sin(step * double(i)) + 0.01 * (double(random() % 1000) / 1000))));
  return s;
}

std::unique_ptr<Decoder> flac_decoder(const Bytes& csd, int32_t encoding = 0) {
  CodecConfig c;
  c.mime = "audio/flac";
  c.sample_rate = 48000, c.channels = 2;
  if (encoding) c.pcm_encoding = encoding;
  c.csd0 = csd;
  return Decoder::create(c, nullptr);
}

}  // namespace

TEST(media_flac_extractor) {
  auto x = open(read_file(kS16));
  CHECK(x != nullptr);
  CHECK_EQ(x->container().extractor, std::string("FLACExtractor"));
  CHECK_EQ(text(x->container().format, "mime"), std::string("audio/flac"));
  CHECK_EQ(text(x->container().metadata, "title"), std::string("Sinus"));
  CHECK_EQ(x->track_count(), size_t(1));
  const Format& f = x->container().tracks[0].format;
  std::string keys;
  for (const auto& e : f.entries()) keys += e.key + " ";
  CHECK_EQ(keys, std::string("mime channel-count sample-rate bits-per-sample durationUs max-input-size pcm-encoding "));
  CHECK_EQ(text(f, "mime"), std::string("audio/raw"));
  CHECK_EQ(number(f, "channel-count"), 2);
  CHECK_EQ(number(f, "sample-rate"), 44100);
  CHECK_EQ(number(f, "bits-per-sample"), 16);
  CHECK_EQ(number(f, "durationUs"), 340000);  // 14994 samples
  CHECK_EQ(number(f, "max-input-size"), 4096 * 2 * 2);
  CHECK_EQ(number(f, "pcm-encoding"), 2);
  const Read r = read(read_file(kS16));
  CHECK(r.times == (std::vector<int64_t>{0, 92879, 185759, 278639}));  // 4096, 8192, 12288 / 44100
  CHECK_EQ(r.bytes.size(), size_t(14994 * 4));
  CHECK_EQ(md5(r.bytes), std::string("ae57c24fa0bb9f68d2df2b0a383914b2"));
  CHECK(flac_md5_matches(x->source(), x->container().tracks[0]) == std::optional<bool>(true));

  // 24 bits come out as 16, the low ones cut.
  x = open(read_file(kS24));
  CHECK(x != nullptr);
  const Format& g = x->container().tracks[0].format;
  CHECK_EQ(number(g, "bits-per-sample"), 24);
  CHECK_EQ(number(g, "sample-rate"), 48000);
  CHECK_EQ(number(g, "durationUs"), 100000);
  CHECK_EQ(number(g, "max-input-size"), 1152 * 2);
  CHECK_EQ(number(g, "pcm-encoding"), 2);
  const Read s = read(read_file(kS24));
  CHECK(s.times == (std::vector<int64_t>{0, 24000, 48000, 72000, 96000}));
  CHECK_EQ(md5(s.bytes), std::string("b1f5410ddc7ab5576ac00217772368bf"));
  CHECK(flac_md5_matches(x->source(), x->container().tracks[0]) == std::optional<bool>(true));

  // A sum that is another file's, and none at all.
  Bytes b = read_file(kS24);
  b[26] ^= 1;
  x = open(b);
  CHECK(flac_md5_matches(x->source(), x->container().tracks[0]) == std::optional<bool>(false));
  std::fill(b.begin() + 26, b.begin() + 42, 0);
  x = open(b);
  CHECK(!flac_md5_matches(x->source(), x->container().tracks[0]));
}

// A seek leads to the very sample, whatever the mode.
TEST(media_flac_seek) {
  auto x = open(read_file(kS16));
  CHECK(x->select_track(0));
  const Bytes whole = read(read_file(kS16)).bytes;
  for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
    struct Case {
      int64_t us, sample;
    };
    for (const Case& c : {Case{250000, 11025}, {0, 0}, {92879, 4095}, {92880, 4096}, {339999, 14993}, {22, 0}, {23, 1}}) {
      x->seek_to(c.us, mode);
      const auto got = current(*x);
      CHECK(got.has_value());
      CHECK_EQ(got->time_us, c.sample * 1000000 / 44100);
      CHECK(got->sync);
      // To the end of its frame, then on.
      CHECK_EQ(int64_t(got->bytes.size()), (std::min<int64_t>(c.sample / 4096 * 4096 + 4096, 14994) - c.sample) * 4);
      Bytes rest;
      for (const Got& g : drain(*x)) rest = rest + g.bytes;
      CHECK(rest == Bytes(whole.begin() + c.sample * 4, whole.end()));
    }
    for (int64_t us : {int64_t(340000), int64_t(5000000), INT64_MAX}) CHECK_EQ(seek(*x, us, mode), kNone);
    CHECK_EQ(seek(*x, 250000, mode), 250000);  // the end is not for good
  }

  // By halves in a longer file: 3000 frames of 256 samples, whose value is their number.
  Bytes file = stream_info({256, 256, 48000, 1, 16, 3000 * 256});
  for (uint32_t i = 0; i < 3000; ++i) {
    file = file + frame({256, i}, [&](Writer& w) { verbatim(w, Samples(256, i), 16); });
  }
  x = open(file);
  CHECK(x->select_track(0));
  for (int64_t frame_number : {0, 1, 2, 1499, 1500, 2047, 2998, 2999}) {
    const int64_t sample = frame_number * 256 + 48;
    x->seek_to(sample * 125 / 6 + 1, SeekMode::kClosestSync);
    const auto got = current(*x);
    CHECK(got.has_value());
    CHECK_EQ(got->time_us, sample * 125 / 6);
    CHECK_EQ(got->bytes.size(), size_t(208 * 2));
    CHECK_EQ(int64_t(got->bytes[0] | got->bytes[1] << 8), frame_number);
  }
  // A length that is not known: every seek goes back to the start.
  file = stream_info({256, 256, 48000, 1, 16, 0}) + Bytes(file.begin() + 42, file.end());
  x = open(file);
  CHECK(x->select_track(0));
  CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), 0);
  x->advance();
  CHECK_EQ(current(*x)->time_us, 5333);
  CHECK_EQ(seek(*x, 5000000, SeekMode::kClosestSync), 0);
}

// Every kind of subframe and of residual.
TEST(media_flac_subframes) {
  const uint32_t n = 64;
  const Samples s = wave(n, 16, 1);
  Samples small, even = s;
  for (int i = 0; i < int(n); ++i) small.push_back(i % 7 - 3);
  for (int64_t& v : even) v &= ~int64_t(7);
  std::vector<int> long_predictor(32);
  for (int i = 0; i < 32; ++i) long_predictor[size_t(i)] = i % 2 ? -37 : 41;
  struct Case {
    const char* name;
    Samples samples;
    std::function<void(Writer&)> write;
  };
  std::vector<Case> cases{
      {"constant", Samples(n, -12345), [&](Writer& w) { constant(w, -12345, 16); }},
      {"verbatim", s, [&](Writer& w) { verbatim(w, s, 16); }},
      {"verbatim, 3 bits perdus", even, [&](Writer& w) { verbatim(w, even, 16, 3); }},
      {"lpc 1", s, [&](Writer& w) { lpc(w, s, {15}, 5, 4, 16, {0, 0, {9}}); }},
      {"lpc 2, 15 bits", s, [&](Writer& w) { lpc(w, s, {16000, -8000}, 15, 13, 16, {0, 3, {8, 9, 10, 11}}); }},
      {"lpc 32", s, [&](Writer& w) { lpc(w, s, long_predictor, 7, 5, 16, {1, 1, {12, 17}}); }},
      {"lpc, 3 bits perdus", even, [&](Writer& w) { lpc(w, even, {15}, 5, 4, 16, {0, 0, {6}}, 3); }},
      {"lpc, décalage nul", small, [&](Writer& w) { lpc(w, small, {1, -1}, 2, 0, 16, {0, 0, {1}}); }},
      {"résidu échappé", small, [&](Writer& w) { fixed(w, small, 0, 16, {0, 2, {-3, 2, -4, 0}}); }},
      {"résidu échappé, cinq bits", s, [&](Writer& w) { fixed(w, s, 1, 16, {1, 2, {-17, 9, -20, 30}}); }},
      {"résidu sans bits", Samples(n, 0), [&](Writer& w) { fixed(w, Samples(n, 0), 0, 16, {0, 1, {-32, 0}}); }},
      {"autant de partitions que d'échantillons", small, [&](Writer& w) { fixed(w, small, 0, 16, {0, 6, {0, 1, 2, -3}}); }},
      {"première partition vide", small, [&](Writer& w) { fixed(w, small, 4, 16, {0, 4, {3}}); }},
  };
  for (int order = 0; order <= 4; ++order) {
    cases.push_back({"fixe", s, [&s, order](Writer& w) { fixed(w, s, order, 16, {order % 2, 1, {10, 7}}); }});
  }
  for (const Case& c : cases) {
    const Bytes file = stream_info({n, n, 44100, 1, 16, n, hash::digest(hash::Algorithm::kMd5, s16({c.samples}))}) + frame({n}, c.write);
    if (read(file).bytes != s16({c.samples})) throw test::Failure(std::string("sous-trame : ") + c.name);
    auto x = open(file);
    CHECK(flac_md5_matches(x->source(), x->container().tracks[0]) == std::optional<bool>(true));
  }
}

TEST(media_flac_channels_and_bits) {
  // Left/side, side/right, mid/side, of odd sums too; at 32 bits the difference has 33.
  for (int bits : {8, 16, 24, 32}) {
    Samples left = wave(48, bits, 2), right = wave(48, bits, 3, 0.31), side, mid;
    left[5] = (int64_t(1) << (bits - 1)) - 1, right[5] = -(int64_t(1) << (bits - 1));  // the widest difference
    left[6] = right[5], right[6] = left[5];
    for (size_t i = 0; i < left.size(); ++i) side.push_back(left[i] - right[i]), mid.push_back((left[i] + right[i]) >> 1);
    const Info info{48, 48, 96000, 2, uint32_t(bits), 48 * 4};
    const Bytes file = stream_info(info) + frame({48, 0, false, 1}, [&](Writer& w) { verbatim(w, left, bits), verbatim(w, right, bits); }) +
                       frame({48, 1, false, 8}, [&](Writer& w) { verbatim(w, left, bits), verbatim(w, side, bits + 1); }) +
                       frame({48, 2, false, 9}, [&](Writer& w) { verbatim(w, side, bits + 1), verbatim(w, right, bits); }) +
                       frame({48, 3, false, 10}, [&](Writer& w) { verbatim(w, mid, bits), verbatim(w, side, bits + 1); });
    const Bytes once = s16({left, right}, bits);
    CHECK(read(file).bytes == once + once + once + once);
  }

  // Eight channels, and what a header says itself: the bits, each rate, a block's own size.
  std::vector<Samples> eight;
  for (uint32_t c = 0; c < 8; ++c) eight.push_back(wave(20, 24, c));
  const auto write_eight = [&](Writer& w) {
    for (const Samples& c : eight) verbatim(w, c, 24);
  };
  CHECK(read(stream_info({20, 20, 48000, 8, 24, 20}) + frame({20, 0, false, 7, 6, 10}, write_eight)).bytes == s16(eight, 24));
  struct Rate {
    uint32_t hertz;
    int code;
    Bytes bytes;
  };
  for (const Rate& r : {Rate{88200, 1, {}}, {176400, 2, {}}, {192000, 3, {}}, {8000, 4, {}}, {16000, 5, {}}, {22050, 6, {}}, {24000, 7, {}}, {32000, 8, {}},
                        {44100, 9, {}}, {48000, 10, {}}, {96000, 11, {}}, {37000, 12, {37}}, {12345, 13, be(12345, 2)}, {123450, 14, be(12345, 2)}}) {
    const Bytes f = frame({16, 0, false, 0, 4, r.code, r.bytes}, [](Writer& w) { constant(w, 77, 16); });
    CHECK_EQ(read(stream_info({16, 16, r.hertz, 1, 16, 16}) + f).frames, size_t(1));
    CHECK_EQ(read(stream_info({16, 16, r.hertz + 1, 1, 16, 16}) + f).frames, size_t(0));  // not STREAMINFO's: the end
  }

  // Blocks of varied sizes, numbered by their first sample, on up to 36 bits; of less than 16 samples,
  // or what is missing between them would end the track.
  const auto silent = [](Writer& w) { constant(w, 1, 16); };
  Bytes file = stream_info({16, 4000, 8000, 1, 16, 0});
  std::vector<int64_t> times;
  for (uint64_t first : {uint64_t(0), uint64_t(100), uint64_t(2000), uint64_t(60000), uint64_t(1) << 20, uint64_t(1) << 25, uint64_t(1) << 30,
                         (uint64_t(1) << 36) - 1}) {
    file = file + frame({uint32_t(1 + first % 15), first, true}, silent);
    times.push_back(int64_t(first * 125));
  }
  CHECK(read(file).times == times);
  // The number of a frame has 31 bits at most: seven bytes start none.
  const Bytes far = frame({16, uint64_t(1) << 31}, silent), near = frame({16, (uint64_t(1) << 31) - 1}, silent);
  CHECK_EQ(read(stream_info({}) + far).frames, size_t(0));
  CHECK_EQ(read(stream_info({}) + near).frames, size_t(1));
  // A STREAMINFO of varied sizes: every number is a sample's, whatever the frame says.
  CHECK(read(stream_info({15, 16, 8000}) + frame({16, 3, false}, silent)).times == std::vector<int64_t>{3 * 125});
}

// What STREAMINFO and the other metadata may say.
TEST(media_flac_refusals) {
  const auto f = frame({16}, [](Writer& w) { constant(w, 5, 16); });
  CHECK(open(stream_info({}) + f) != nullptr);
  for (uint32_t bits : {4u, 12u, 20u, 31u}) CHECK(open(stream_info({16, 16, 44100, 1, bits}) + f) == nullptr);
  for (uint32_t rate : {0u, 7999u, 192001u, 655350u}) CHECK(open(stream_info({16, 16, rate}) + f) == nullptr);
  for (uint32_t rate : {8000u, 192000u}) CHECK(open(stream_info({16, 16, rate}) + f) != nullptr);
  Bytes b = stream_info({}) + f;
  b[7] = 35;  // STREAMINFO's length
  CHECK(open(b) == nullptr);
  // No last block; one longer than the file; a file of blocks alone.
  CHECK(open(stream_info({}, false)) == nullptr);
  CHECK(open(stream_info({}, false) + Bytes{0x81, 0xFF, 0xFF, 0xFF} + f) == nullptr);
  CHECK(open(stream_info({}, false) + Bytes(4 * 1000000)) == nullptr);
  CHECK_EQ(read(stream_info({}, false) + Bytes{0x81, 0, 0, 2, 9, 9} + f).frames, size_t(1));

  // Comments and a picture; broken ones are left out.
  const auto le = [](uint32_t v) { return Bytes{uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; };
  const Bytes comments = le(1) + ascii("v") + le(2) + le(8) + ascii("ARTIST=A") + le(7) + ascii("ALBUM=B");
  const Bytes picture = be(3, 4) + be(9, 4) + ascii("image/png") + be(1, 4) + ascii("d") + Bytes(16) + be(3, 4) + Bytes{1, 2, 3};
  const auto with = [&](const Bytes& c, const Bytes& p) {
    return open(stream_info({}, false) + Bytes{4} + be(c.size(), 3) + c + Bytes{0x86} + be(p.size(), 3) + p + f);
  };
  auto x = with(comments, picture);
  CHECK(x != nullptr);
  CHECK_EQ(text(x->container().metadata, "artist"), std::string("A"));
  CHECK_EQ(text(x->container().metadata, "album"), std::string("B"));
  CHECK(buffer(x->container().metadata, "albumart") == (Bytes{1, 2, 3}));
  for (size_t at : {size_t(4), size_t(17), size_t(38)}) {
    Bytes p = picture;
    set_be32(p, at, 0xFFFFFFF0);
    x = with(le(0xFFFFFFFF) + comments, p);
    CHECK(x != nullptr);
    CHECK(x->container().metadata.find("albumart") == nullptr);
  }
  for (size_t size = 0; size < picture.size(); ++size) CHECK(with({}, Bytes(picture.begin(), picture.begin() + long(size))) != nullptr);
}

// Frames that announce what they do not hold: none is decoded, and the next one is found.
TEST(media_flac_hostile_frames) {
  const auto good = frame({16, 1}, [](Writer& w) { constant(w, 5, 16); });
  const Samples s(16, 3);
  const auto start = std::chrono::steady_clock::now();
  struct Case {
    const char* name;
    std::function<void(Writer&)> write;
  };
  const auto predictor = [](int order, int precision, int shift) {
    return [=](Writer& w) {
      subframe_head(w, 31 + order, 0);
      for (int i = 0; i < order; ++i) w.put(1, 16);
      w.put(uint64_t(precision), 4), w.put(uint64_t(shift), 5);
      w.put(0, 32), w.put(0, 32);
    };
  };
  for (const Case& c : {Case{"prédicteur plus long que le bloc", predictor(17, 4, 0)},
                        {"précision interdite", predictor(1, 15, 0)},
                        {"décalage négatif", predictor(1, 4, 16)},
                        {"partitions plus nombreuses que les échantillons", [](Writer& w) { w.put(8, 7), w.put(0, 3), w.put(15, 4), w.put(0, 64); }},
                        {"bloc non divisible", [](Writer& w) { w.put(8, 7), w.put(0, 3), w.put(5, 4), w.put(0, 64); }},
                        {"partition plus courte que le prédicteur", [](Writer& w) { w.put(12, 7), w.put(0, 1), w.put(0, 64), w.put(0, 2), w.put(3, 4), w.put(0, 64); }},
                        {"méthode réservée", [](Writer& w) { w.put(8, 7), w.put(0, 1), w.put(2, 2), w.put(0, 64); }},
                        {"résidu de plus de 32 bits", [](Writer& w) { w.put(8, 7), w.put(0, 1), w.put(1, 2), w.put(0, 4), w.put(30, 5), w.put(0, 16), w.put(1, 1), w.put(0, 64); }},
                        {"type réservé", [](Writer& w) { w.put(2, 7), w.put(0, 64); }},
                        {"type réservé 13", [](Writer& w) { w.put(13, 7), w.put(0, 64); }},
                        {"bit de remplissage", [](Writer& w) { w.put(64, 7), w.put(0, 64); }},
                        {"tous les bits perdus", [](Writer& w) { subframe_head(w, 1, 16), w.put(0, 64); }}}) {
    const Read r = read(stream_info({16, 16, 44100, 1, 16, 32}) + frame({16, 0}, c.write) + good);
    if (r.times != std::vector<int64_t>{362} || r.bytes != s16({Samples(16, 5)})) throw test::Failure(std::string("trame acceptée : ") + c.name);
  }
  // A block longer than STREAMINFO's longest, or other channels or bits: the end of the track.
  const Info info{16, 16, 44100, 1, 16, 0};
  CHECK_EQ(read(stream_info(info) + frame({17}, [](Writer& w) { constant(w, 5, 16); }) + good).frames, size_t(0));
  CHECK_EQ(read(stream_info(info) + frame({65535}, [](Writer& w) { constant(w, 5, 16); }) + good).frames, size_t(0));
  CHECK_EQ(read(stream_info(info) + frame({65536}, [](Writer& w) { constant(w, 5, 16); }) + good).frames, size_t(1));  // no such block
  CHECK_EQ(read(stream_info(info) + frame({16, 0, false, 1}, [](Writer& w) { constant(w, 5, 16), constant(w, 5, 16); }) + good).frames, size_t(0));
  CHECK_EQ(read(stream_info(info) + frame({16, 0, false, 0, 6}, [](Writer& w) { constant(w, 5, 24); }) + good).frames, size_t(0));
  // A block of none at all: no frame may fit.
  CHECK_EQ(read(stream_info({0, 0, 44100, 1, 16, 0}) + good).frames, size_t(0));
  // Bits that are not zero behind the last subframe, under a right CRC (read_zero_padding_).
  for (int padding : {0, 1}) {
    CHECK_EQ(read(stream_info(info) + frame({16}, [&](Writer& w) { subframe_head(w, 1, 1), w.put(0, 15 * 16), w.put(uint64_t(padding), 1); })).frames,
             size_t(padding == 0));
  }
  CHECK_EQ(read(stream_info(info) + frame({16, 0, false, 0, 2}, [](Writer& w) { constant(w, 5, 12), w.put(1, 4); })).frames, size_t(0));
  // Samples that do not fit their bits: no frame (FLAC__STREAM_DECODER_ERROR_STATUS_OUT_OF_BOUNDS).
  Samples loud(16, 32767);
  const Bytes grown = frame({16}, [&](Writer& w) {
    subframe_head(w, 32, 0);
    w.put(32767, 16), w.put(14, 4), w.put(0, 5), w.put(16383, 15);
    residual(w, Samples(16), 16, 1, {});
  });
  CHECK_EQ(read(stream_info(info) + grown).frames, size_t(0));
  const Info two{16, 16, 44100, 2, 16, 0};
  const auto apart = [](int64_t side) {
    return frame({16, 0, false, 8}, [=](Writer& w) { constant(w, 32767, 16), constant(w, side, 17); });
  };
  CHECK_EQ(read(stream_info(two) + apart(65535)).frames, size_t(1));  // right: -32768
  CHECK_EQ(read(stream_info(two) + apart(-1)).frames, size_t(0));     // 32768
  // Nothing but heads of frames of eight channels that end nowhere.
  Bytes heads = stream_info({65535, 65535, 44100, 8, 32, 0});
  const Bytes one = frame({65535, 0, false, 7}, [](Writer& w) {
    for (int i = 0; i < 7; ++i) constant(w, 0, 32);
    w.put(2, 7);
  });
  for (int i = 0; i < 40000; ++i) heads.insert(heads.end(), one.begin(), one.end());
  auto x = open(heads);
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), size_t(0));
  CHECK_EQ(seek(*x, 0, SeekMode::kClosestSync), kNone);
  // Frames of half a million samples in a few bytes, all with the same number: a seek gives up.
  heads = stream_info({65535, 65535, 44100, 8, 16, uint64_t(1) << 35});
  const Bytes same = frame({65535, 0, false, 7}, [](Writer& w) {
    for (int i = 0; i < 8; ++i) constant(w, 0, 16);
  });
  for (int i = 0; i < 20000; ++i) heads.insert(heads.end(), same.begin(), same.end());
  x = open(heads);
  CHECK(x->select_track(0));
  CHECK_EQ(seek(*x, 5000000, SeekMode::kClosestSync), kNone);
  std::printf("  %lld ms\n", static_cast<long long>(ms_since(start)));
  CHECK(ms_since(start) < 10000);
}

// A damaged file, as libFLAC's stream_decoder.c and FLACExtractor.cpp take it.
TEST(media_flac_damage) {
  const Bytes file = read_file(kS24), whole = read(file).bytes;
  constexpr size_t kPositions[] = {60, 1332, 2338, 3422, 4696, 4973};
  constexpr size_t kBlock = 1152 * 2;  // bytes of 16-bit sound
  const std::vector<int64_t> all{0, 24000, 48000, 72000, 96000};
  const auto from = [&](size_t frame) { return std::vector<int64_t>(all.begin() + long(frame), all.end()); };
  // The CRC-16 of the second frame, then its head: when the third one shows that samples are
  // missing, writeCallback is called twice, and the track ends with the first.
  for (const auto& [at, bit] : {std::pair<size_t, int>{2337, 1}, {1334, 0x10}, {1800, 0x40}}) {
    Bytes b = file;
    b[at] = uint8_t(b[at] ^ bit);
    const Read r = read(b);
    CHECK(r.times == std::vector<int64_t>{0});
    CHECK(r.bytes == Bytes(whole.begin(), whole.begin() + kBlock));
    // The decoder is ABORTED: no seek leads anywhere, until the track is selected again.
    auto x = open(b);
    CHECK(x->select_track(0));
    CHECK_EQ(drain(*x).size(), size_t(1));
    CHECK_EQ(seek(*x, 0, SeekMode::kClosestSync), kNone);
    CHECK_EQ(seek(*x, 60000, SeekMode::kClosestSync), kNone);
    CHECK(x->unselect_track(0) && x->select_track(0));
    CHECK_EQ(seek(*x, 60000, SeekMode::kClosestSync), 60000);
    CHECK_EQ(drain(*x).size(), size_t(3));
    // To a sample of the damaged frame: SEEK_ERROR, for good as well.
    CHECK_EQ(seek(*x, 30000, SeekMode::kClosestSync), kNone);
    CHECK_EQ(seek(*x, 0, SeekMode::kClosestSync), kNone);
    CHECK(flac_md5_matches(x->source(), x->container().tracks[0]) == std::optional<bool>(false));

    // From the last samples of the first frame: less than 16, and nothing fills the hole.
    for (int64_t left : {1, 15, 16, 17}) {
      x = open(b);
      CHECK(x->select_track(0));
      const int64_t sample = 1152 - left, us = sample * 125 / 6;
      x->seek_to(us + 1, SeekMode::kClosestSync);
      std::vector<int64_t> times;
      for (const Got& g : drain(*x)) times.push_back(g.time_us);
      std::vector<int64_t> expected{us};
      if (left < 16) expected.insert(expected.end(), {48000, 72000, 96000});
      CHECK(times == expected);
    }
  }
  // The first frame: it is only skipped; but the start cannot be sought.
  Bytes b = file;
  b[1331] ^= 1;
  CHECK(read(b).times == from(1));
  CHECK(read(b).bytes == Bytes(whole.begin() + kBlock, whole.end()));
  auto x = open(b);
  CHECK(x->select_track(0));
  CHECK_EQ(seek(*x, 0, SeekMode::kClosestSync), kNone);
  CHECK_EQ(seek(*x, 60000, SeekMode::kClosestSync), kNone);
  // The last one: the end, which is not for good.
  b = file;
  b.back() ^= 1;
  x = open(b);
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), size_t(4));
  CHECK_EQ(seek(*x, 60000, SeekMode::kClosestSync), 60000);
  // Blocks of 15 samples: one may be missing. Of 16, none.
  for (uint32_t block : {15u, 16u}) {
    const auto one = [&](uint64_t i) { return frame({block, i}, [&](Writer& w) { constant(w, int64_t(i), 16); }); };
    const Read r = read(stream_info({block, block, 8000}) + one(0) + one(1) + one(3) + one(4));
    CHECK_EQ(r.frames, block == 15 ? size_t(4) : size_t(2));
  }
  // Bytes between two frames, sync codes among them.
  b = file;
  Bytes junk;
  for (int i = 0; i < 3000; ++i) junk = junk + Bytes{0xFF, 0xF8, uint8_t(i), 0xFF, 0};
  b.insert(b.begin() + 2338, junk.begin(), junk.end());
  CHECK(read(b).bytes == whole);
  // A header is read whole, its CRC-8 with it, before the search goes on: here that byte is the
  // first one of a frame, which is lost.
  junk = Bytes{0xFF, 0xF8, 0xC9, 0x08, 0};
  b = file;
  b.insert(b.begin() + kHead24, junk.begin(), junk.end());
  CHECK(read(b).times == from(1));
  // libFLAC does not count: what is behind the last sample is played too.
  CHECK(read(file + Bytes(file.begin() + 60, file.end())).bytes == whole + whole);

  // A SEEKTABLE that leads astray: past the end, and to a frame that is not the one it says.
  const auto with_table = [&](uint64_t sample, uint64_t offset) {
    Bytes f(file.begin(), file.begin() + 42);
    f[4] &= 0x7F;
    return f + Bytes{0x83, 0, 0, 18} + be(sample, 8) + be(offset, 8) + be(1152, 2) + Bytes(file.begin() + long(kHead24), file.end());
  };
  for (const auto& [sample, offset, time] : {std::tuple<uint64_t, uint64_t, int64_t>{2304, 2278, 60000},  // right
                                             {2304, uint64_t(1) << 40, 60000},  // above the upper bound: not looked at either
                                             {2304, UINT64_MAX, kNone},
                                             {2880, 0, kNone},
                                             {4000, 0, kNone},
                                             {5000, 0, 60000}}) {  // behind the last sample: not looked at
    x = open(with_table(sample, offset));
    CHECK(x != nullptr);
    CHECK(x->select_track(0));
    CHECK_EQ(seek(*x, 60000, SeekMode::kClosestSync), time);
  }

  for (size_t size = 0; size < file.size(); size += 7) {
    const Read r = read(Bytes(file.begin(), file.begin() + long(size)));
    CHECK_EQ(r.opened, size >= kHead24);
    size_t frames = 0;
    while (frames < 5 && kPositions[frames + 1] <= size) ++frames;
    CHECK_EQ(r.frames, frames);
    CHECK(std::equal(r.bytes.begin(), r.bytes.end(), whole.begin()));
  }
}

TEST(media_flac_noise) {
  const auto start = std::chrono::steady_clock::now();
  const Bytes s16_file = read_file(kS16), s24_file = read_file(kS24);
  std::mt19937 random(440);
  Bytes noise(1000000);
  for (uint8_t& b : noise) b = uint8_t(random());
  CHECK(open(noise) == nullptr);
  CHECK_EQ(read(stream_info({4096, 4096, 44100, 2, 16, 0}) + noise).frames, size_t(0));
  CHECK_EQ(read(stream_info({4096, 4096, 44100, 2, 16, 0}) + Bytes(4000000)).frames, size_t(0));
  CHECK_EQ(read(stream_info({4096, 4096, 44100, 2, 16, 0}) + Bytes(4000000, 0xFF)).frames, size_t(0));
  int opened = 0;
  size_t samples = 0;
  for (int round = 0; round < 6000; ++round) {
    Bytes b = round % 2 ? s16_file : s24_file;
    const size_t head = round % 2 ? kHead16 : kHead24;
    for (int i = 0; i < 1 + round % 4; ++i) b[random() % 8 ? head + random() % (b.size() - head) : 8 + random() % (head - 8)] = uint8_t(random());
    if (round % 9 == 0) b.resize(head + random() % (b.size() - head));
    auto x = open(b);
    if (x) {
      opened++;
      x->select_track(0);
      for (const Got& g : drain(*x)) samples += g.bytes.size() / 2;
      for (int64_t time : {int64_t(random() % 400000), INT64_MAX}) seek(*x, time, SeekMode::kClosestSync);
    }
    // The codec too: an error or sound.
    auto decoder = flac_decoder({});
    std::deque<DecodedBuffer> out;
    for (size_t at = 0; at < b.size(); at += 2000) {
      if (!decoder->queue(std::span<const uint8_t>(b).subspan(at, std::min<size_t>(2000, b.size() - at)), 0, 0, out, nullptr)) break;
    }
  }
  std::printf("  %d fichiers abîmés ouverts, %zu échantillons, %lld ms\n", opened, samples, static_cast<long long>(ms_since(start)));
  CHECK(opened > 4000);
  CHECK(ms_since(start) < 30000);
}

// c2.android.flac.decoder: the metadata in csd-0 or first, then a frame a buffer.
TEST(media_flac_codec) {
  struct Case {
    const char* file;
    size_t head;
    std::vector<size_t> sizes;
    const char *as_16, *as_float;
    int32_t rate, channels;
  };
  for (const Case& c : {Case{kS16, kHead16, {2272, 2276, 2274, 1551}, "ae57c24fa0bb9f68d2df2b0a383914b2", "8cb8053e2121ee0c62e6deb9932d1103", 44100, 2},
                        Case{kS24, kHead24, {1272, 1006, 1084, 1274, 277}, "b1f5410ddc7ab5576ac00217772368bf", "9e1a6a06e905f5000db92fc5028cd6ed", 48000, 1}}) {
    const Bytes file = read_file(c.file), head(file.begin(), file.begin() + long(c.head));
    std::vector<Bytes> frames;
    size_t at = c.head;
    for (size_t size : c.sizes) frames.emplace_back(file.begin() + long(at), file.begin() + long(at + size)), at += size;
    CHECK_EQ(at, file.size());
    std::string error;
    for (int32_t encoding : {2, 4}) {
      for (int way = 0; way < 3; ++way) {  // csd-0; a buffer flagged so; the first buffer, not flagged
        auto decoder = flac_decoder(way == 0 ? head : Bytes{}, encoding);
        CHECK(decoder != nullptr);
        CHECK_EQ(decoder->initial_format().pcm_encoding, encoding);
        std::deque<DecodedBuffer> out;
        if (way) CHECK(decoder->queue(head, 0, way == 1 ? kFlagCodecConfig : 0, out, &error));
        CHECK(out.empty());
        for (size_t i = 0; i < frames.size(); ++i) CHECK(decoder->queue(frames[i], int64_t(i) * 1000, i + 1 == frames.size() ? kFlagEndOfStream : 0, out, &error));
        CHECK(decoder->queue(frames[0], 0, 0, out, &error));  // behind the end: ignored
        CHECK_EQ(out.front().format.pcm_encoding, encoding);
        Decoded d;
        take(out, d);
        CHECK(d.ended);
        CHECK_EQ(d.formats, 1);
        CHECK_EQ(d.rate, c.rate);
        CHECK_EQ(d.channels, c.channels);
        CHECK_EQ(size_t(d.buffers), frames.size());
        CHECK_EQ(d.times.back(), int64_t(frames.size() - 1) * 1000);
        CHECK_EQ(md5(d.bytes), std::string(encoding == 4 ? c.as_float : c.as_16));

        // flush: from there on, without the metadata or with it.
        decoder->flush();
        if (way) CHECK(decoder->queue(head, 0, kFlagCodecConfig, out, &error));
        CHECK(decoder->queue(frames[1], 5, 0, out, &error));
        CHECK_EQ(out.size(), size_t(1));
        CHECK_EQ(out[0].pts_us, 5);
      }
    }

    // Two frames in one buffer: one comes out, then the other.
    auto decoder = flac_decoder(head);
    std::deque<DecodedBuffer> out;
    CHECK(decoder->queue(frames[0] + frames[1], 0, 0, out, &error));
    CHECK_EQ(out.size(), size_t(2));  // the format and the sound
    CHECK(decoder->queue(frames[2], 0, 0, out, &error));
    CHECK_EQ(out.size(), size_t(3));
    CHECK_EQ(out[1].data.size(), out[2].data.size());
    CHECK(out[1].data != out[2].data);
    // libFLAC at END_OF_STREAM: a unit cut, damaged or without a frame gives an empty buffer, and so
    // does every one behind it until flush.
    Bytes damaged = frames[0];
    damaged.back() ^= 1;
    for (const Bytes& unit : {Bytes(frames[0].begin(), frames[0].end() - 40), damaged, Bytes(100, 7), Bytes{0xFF}}) {
      decoder = flac_decoder(head);
      out.clear();
      CHECK(decoder->queue(unit, 3, 0, out, &error));
      CHECK(decoder->queue(frames[1], 4, 0, out, &error));
      CHECK_EQ(out.size(), size_t(3));
      CHECK(out[0].format_change);
      CHECK(out[1].data.empty() && out[1].pts_us == 3 && !out[1].eos);
      CHECK(out[2].data.empty() && out[2].pts_us == 4 && !out[2].eos);
      CHECK(decoder->queue({}, 9, kFlagEndOfStream, out, &error));
      CHECK_EQ(out.size(), size_t(4));
      CHECK(out[3].eos);
      decoder->flush();
      out.clear();
      CHECK(decoder->queue(head, 0, kFlagCodecConfig, out, &error));
      CHECK(decoder->queue(frames[1], 5, 0, out, &error));
      CHECK_EQ(out.size(), size_t(1));
      CHECK(!out[0].data.empty());
    }
    // Cut within the head of a frame, or behind a unit that never came: an error, until flush.
    for (int way = 0; way < 2; ++way) {
      decoder = flac_decoder(head);
      if (way) CHECK(decoder->queue(frames[0], 0, 0, out, &error));
      CHECK(!decoder->queue(way ? frames[2] : Bytes(frames[0].begin(), frames[0].begin() + 4), 0, 0, out, &error));
      CHECK_EQ(error, std::string(way ? "FLAC : échantillons manquants entre deux trames" : "FLAC : en-tête de trame tronqué"));
      CHECK(!decoder->queue(frames[1], 0, 0, out, &error));
      decoder->flush();
      CHECK(decoder->queue(frames[1], 0, 0, out, &error));
    }
    // A frame first, metadata without STREAMINFO, that of another file.
    CHECK(!flac_decoder({})->queue(frames[0], 0, 0, out, &error));
    CHECK(!flac_decoder(ascii("fLaC") + Bytes{0x81, 0, 0, 0})->queue(frames[0], 0, 0, out, &error));
    CHECK(!flac_decoder(stream_info({16, 16}))->queue(frames[0], 0, 0, out, &error));
    CHECK(!flac_decoder(stream_info({0, 0}))->queue(frames[0], 0, 0, out, &error));
    CHECK(!flac_decoder(stream_info({16, 16, 655351}))->queue({}, 0, 0, out, &error));
  }
  // A frame that leaves its rate to STREAMINFO: libFLAC has none after flush, until it comes again.
  const Bytes head = stream_info({16, 16}), one = frame({16}, [](Writer& w) { constant(w, 5, 16); });
  auto reset = flac_decoder(head);
  std::deque<DecodedBuffer> sound;
  CHECK(reset->queue(one, 0, 0, sound, nullptr));
  CHECK_EQ(sound.back().data.size(), size_t(32));
  for (uint32_t config_flag : {0u, kFlagCodecConfig}) {
    reset->flush();
    if (config_flag) CHECK(reset->queue(head, 0, config_flag, sound, nullptr));
    CHECK(reset->queue(one, 0, 0, sound, nullptr));
    CHECK_EQ(sound.back().data.size(), config_flag ? size_t(32) : size_t(0));
  }

  CodecConfig config;
  config.mime = "audio/flac";
  CHECK_EQ(bridge::media::input_buffer_size(config, 0), 32768);
  auto decoder = Decoder::create(config, nullptr);
  CHECK_EQ(decoder->initial_format().sample_rate, 44100);
  CHECK_EQ(decoder->initial_format().channels, 1);
}

// What MediaPlayer plays, and a library through libmediandk.
TEST(media_flac_play) {
  DecodedAudio sound;
  std::string error;
  CHECK(bridge::media::decode(read_file(kS16), sound, &error));
  CHECK_EQ(sound.sample_rate, 44100u);
  CHECK_EQ(sound.channels, 2u);
  CHECK_EQ(sound.frames(), size_t(14994));
  CHECK(sound.duration_us == std::optional<int64_t>(340000));
  const Fit left = fit_sine(sound.pcm, 44100, 2, 0, 0, 14994), right = fit_sine(sound.pcm, 44100, 2, 1, 0, 14994);
  CHECK(std::abs(left.amplitude - 4096) < 1 && std::abs(right.amplitude - 2048) < 1);
  CHECK(std::abs(left.late) < 0.01 && left.residue < 0.001);

  // Behind an ID3v2 tag, as SniffFLAC skips it.
  const Bytes tagged = ascii("ID3") + Bytes{3, 0, 0, 0, 0, 1, 2} + Bytes(130, 0xFF) + read_file(kS16);
  DecodedAudio other;
  CHECK(bridge::media::decode(tagged, other, &error));
  CHECK(other.pcm == sound.pcm);
  CHECK(!bridge::media::decode(stream_info({16, 16, 44100, 1, 12}) + Bytes(20), other, &error));

  // Its raw track through c2.android.raw.decoder.
  const Decoded d = play_file(read_file(kS16));
  CHECK(d.pcm == sound.pcm);
  NdkProcess process;
  process.write("a.flac", read_file(kS16));
  CHECK(ndk_play("a.flac").pcm == sound.pcm);
}
