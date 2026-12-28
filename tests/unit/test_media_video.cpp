// The video decoders on AOSP's libraries (framework-bridge/media_vpx.h, media_dav1d.h, media_hevc.h, media_mpeg4.h),
// fed as MediaCodec feeds them: each clip through the extractor, then its decoder. Decoding is exact:
// the reference CRC-32 of the pictures are those of FFmpeg 9.0.2's own decoding, brought to 8 bits and
// 4:2:0 as Android brings them (Codec2BufferUtils.cpp and libyuv: the two lowest bits dropped, 128 for the
// chroma of a grey stream, the bilinear filter for 4:2:2 and 4:4:4) by a separate program. Not so for MPEG-4
// and H.263, whose standards leave the rounding of the inverse transform to the decoder: the CRC-32 are this
// decoder's, whose pictures differ from FFmpeg's by 1 at most (in 7.7 % and 0.8 % of the bytes).
//
// Clips (tests/e2e/data/media), made once with FFmpeg 9.0.2; each `IN(format, n)` is
//   -f lavfi -i "testsrc2=size=82x62:rate=10,format=yuv444p,crop=81:61,format=FORMAT" -frames:v N
// and each command ends with -map_metadata -1 -bitexact:
//   ffmpeg IN(yuv420p, 12) -c:v libvpx -b:v 60k -g 6 -auto-alt-ref 1 -lag-in-frames 8 testsrc2-vp8.webm
//   ffmpeg IN(yuv420p, 12) -c:v libvpx-vp9 -b:v 60k -g 6 -auto-alt-ref 1 -lag-in-frames 8 testsrc2-vp9.mp4
//   ffmpeg IN(yuv420p10le,setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc, 6) -c:v libvpx-vp9 -b:v 60k -g 6
//          -profile:v 2 testsrc2-vp9-10.mp4
//   ffmpeg IN(yuv444p, 2) -c:v libvpx-vp9 -b:v 60k -profile:v 1 testsrc2-vp9-444.webm
//   ffmpeg IN(yuv420p,setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv, 12) AV1 -g 6 -lag-in-frames 8
//          testsrc2-av1.mp4                                      with AV1 = -c:v libaom-av1 -cpu-used 6 -crf 40 -b:v 0
//   ffmpeg IN(yuv420p10le | gray | yuv422p | yuv444p, 3) AV1 testsrc2-av1-10.mp4 | -gray.mp4 | -422.mp4 | -444.mp4
//   ffmpeg -f lavfi -i "testsrc2=size=80x60:rate=10,format=yuv444p10le" -frames:v 3 AV1 testsrc2-av1-444-10.mp4
//   ffmpeg -f lavfi -i "testsrc2=size=82x62:rate=10" -frames:v 14 -c:v libx265 -crf 34 -preset medium -pix_fmt yuv420p
//          -x265-params "bframes=3:b-adapt=0:keyint=7:min-keyint=7:log-level=none:info=0:colorprim=bt709:transfer=bt709:
//          colormatrix=bt709:range=full:repeat-headers=0" -tag:v hvc1 testsrc2-hevc-b.mp4
//   ffmpeg -f lavfi -i "testsrc2=size=82x62:rate=10" -frames:v 12 -c:v mpeg4 -q:v 12 -g 6 -pix_fmt yuv420p testsrc2-mpeg4.mp4
//   ffmpeg -f lavfi -i "testsrc2=size=128x96:rate=10" -frames:v 6 -c:v h263 -q:v 20 -g 3 -pix_fmt yuv420p testsrc2-h263.3gp
// and from quadrants-sine440.mp4, for the programs that show them (tests/CMakeLists.txt):
//   ffmpeg -i quadrants-sine440.mp4 -c:v libvpx -b:v 40k -c:a libopus -b:a 10k quadrants-vp8.webm
//   ffmpeg -i quadrants-sine440.mp4 -c:v libvpx-vp9 -b:v 0 -crf 20 -c:a libopus -b:a 10k quadrants-vp9.webm
//   ffmpeg -i quadrants-sine440.mp4 -c:v libaom-av1 -cpu-used 6 -b:v 0 -crf 20 -c:a aac -b:a 16k quadrants-av1.mp4
//   ffmpeg -i quadrants-sine440.mp4 -c:v libx265 -crf 20 -tag:v hvc1 -x265-params "log-level=none:info=0" -c:a aac -b:a 16k quadrants-hevc.mp4
//   ffmpeg -i quadrants-sine440.mp4 -c:v mpeg4 -q:v 3 -c:a aac -b:a 16k quadrants-mpeg4.mp4
//   ffmpeg -i quadrants-sine440.mp4 -vf scale=176:144:flags=neighbor:out_color_matrix=bt601 -c:v h263 -q:v 10 -c:a aac -ar 22050 -b:a 10k quadrants-h263.3gp
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_picture.h"
#include "media_test.h"
#include "test.h"

// libvpx's motion compensation: the versions in C and those of x86 processors (vpx_dsp_rtcd.h).
extern "C" {
typedef int16_t Taps[8];
extern const Taps* vp9_filter_kernels[5];
void vpx_dsp_rtcd(void);
typedef void Convolve(const uint8_t*, ptrdiff_t, uint8_t*, ptrdiff_t, const Taps*, int, int, int, int, int, int);
typedef void HighConvolve(const uint16_t*, ptrdiff_t, uint16_t*, ptrdiff_t, const Taps*, int, int, int, int, int, int, int);
#define VERSIONS(name) \
  Convolve vpx_convolve8_##name##c, vpx_convolve8_##name##ssse3, vpx_convolve8_##name##avx2; \
  HighConvolve vpx_highbd_convolve8_##name##c, vpx_highbd_convolve8_##name##avx2;
VERSIONS()
VERSIONS(avg_)
VERSIONS(horiz_)
VERSIONS(vert_)
VERSIONS(avg_horiz_)
VERSIONS(avg_vert_)
#undef VERSIONS
}

using namespace media_test;
using bridge::media::kFlagCodecConfig;
using bridge::media::kFlagEndOfStream;
using bridge::media::OutputFormat;

namespace {

uint32_t crc32(const Bytes& data) {
  uint32_t crc = 0xFFFFFFFFu;
  for (const uint8_t b : data) {
    crc ^= b;
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

using Crcs = std::vector<uint32_t>;
const Crcs kVp8 = {0xa6db475d, 0x68e7d94b, 0xd60c5cb5, 0x2f25e8e6, 0x44395e81, 0x9ff34006,
                   0xe6fd367a, 0x84c62b94, 0xfc5e85c4, 0x49f4566d, 0x4b960ae3, 0x34491101};
const Crcs kVp9 = {0x6594ca37, 0x81b97869, 0x215e4c54, 0xa8ce5f88, 0x0c7b0ea5, 0xcbdfd493,
                   0xb7003ab8, 0xf4468707, 0x2f3527ea, 0xdb870c88, 0xcb55395e, 0x8332bc44};
const Crcs kVp9Ten = {0x1bfe33e2, 0x16f57a86, 0x4348dcdf, 0xfae1836c, 0x56ecfe49, 0xb9ffe891};
const Crcs kAv1 = {0x3c29433f, 0xf21e92b2, 0xdbb8ef25, 0x7a29c6f9, 0xe7fc9522, 0x23630bcd,
                   0x24f1551e, 0x847ae736, 0x01c2b127, 0x69506261, 0x10e1ea98, 0x2b5f556d};
const Crcs kAv1Ten = {0xc3e4ca5b, 0xe1a59e27, 0x36e7262d}, kAv1Grey = {0xb7b8e5bf, 0x7e6fdde5, 0xa703ec25},
           kAv1Half = {0xcf3ee82a, 0xc7d083c4, 0x992f3ded}, kAv1Full = {0x9adc7521, 0x5186d9b0, 0x8ef4bdac},
           kAv1FullTen = {0xeecead8b, 0x73fb79ba, 0x0ba4456c};
const Crcs kHevc = {0x4e9e850d, 0x6c1940c1, 0xab0d9f52, 0x86c94892, 0x329ab031, 0xcfaf8b09, 0xa129420a,
                    0x202799d5, 0xf128dbf6, 0x79b80c6b, 0x9dfa8159, 0xc996874e, 0x46eb34af, 0x099670ba};
const Crcs kMpeg4 = {0x4f96f738, 0xfdf924e8, 0x55df6b92, 0x71ff4563, 0x676c6214, 0xea906043,
                     0xe025e62f, 0xe474579c, 0x4b9fda87, 0x3fa6b189, 0xcc0b91a9, 0xdb88c78e};
const Crcs kH263 = {0xf884d302, 0xa989208d, 0x59424afd, 0xcb2822bc, 0xb2159e7c, 0x75f63164};

struct Pictures {
  Crcs crcs;
  std::vector<int64_t> times;
  std::vector<OutputFormat> formats;
  bool ended = false, end_has_picture = false;
};

void gather(std::deque<DecodedBuffer>& out, Pictures& p) {
  for (const DecodedBuffer& b : out) {
    if (b.format_change) {
      p.formats.push_back(b.format);
      continue;
    }
    if (!b.data.empty()) {
      p.crcs.push_back(crc32(b.data));
      p.times.push_back(b.pts_us);
      const OutputFormat& f = p.formats.back();
      CHECK_EQ(b.data.size(), size_t(f.width * f.height + (f.width + 1) / 2 * ((f.height + 1) / 2) * 2));
    }
    if (b.eos) p.ended = true, p.end_has_picture = !b.data.empty();
  }
  out.clear();
}

struct Clip {
  Format format;
  std::vector<Got> units;
};
Clip clip(const char* name) {
  auto x = open(read_file(name));
  if (!x || !x->select_track(0)) throw test::Failure(std::string("fichier refusé : ") + name);
  return {x->container().tracks[0].format, drain(*x)};
}

std::unique_ptr<Decoder> decoder_for(const Clip& c, int32_t color_format = 0) {
  CodecConfig config = config_of(c.format);
  config.width = int32_t(number(c.format, "width"));
  config.height = int32_t(number(c.format, "height"));
  config.color_format = color_format;
  std::string error;
  auto decoder = Decoder::create(config, &error);
  if (!decoder) throw test::Failure(error);
  return decoder;
}

void feed(Decoder& decoder, const std::vector<Got>& units, std::deque<DecodedBuffer>& out) {
  std::string error;
  for (const Got& u : units) {
    if (!decoder.queue(u.bytes, u.time_us, 0, out, &error)) throw test::Failure(error);
  }
}
void finish(Decoder& decoder, std::deque<DecodedBuffer>& out) {
  std::string error;
  if (!decoder.queue({}, 0, kFlagEndOfStream, out, &error)) throw test::Failure(error);
}

Pictures play_clip(const char* name, int32_t color_format = 0) {
  const Clip c = clip(name);
  auto decoder = decoder_for(c, color_format);
  std::deque<DecodedBuffer> out;
  Pictures p;
  feed(*decoder, c.units, out);
  finish(*decoder, out);
  gather(out, p);
  return p;
}

std::vector<int64_t> tenths(size_t n) {
  std::vector<int64_t> v;
  for (size_t i = 0; i < n; ++i) v.push_back(int64_t(i) * 100000);
  return v;
}

Crcs both(Crcs a, const Crcs& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

}  // namespace

TEST(media_video_exact) {
  const struct {
    const char* name;
    const Crcs& crcs;
    int32_t width, height;
  } kClips[] = {{"testsrc2-vp8.webm", kVp8, 81, 61},       {"testsrc2-vp9.mp4", kVp9, 81, 61},         {"testsrc2-vp9-10.mp4", kVp9Ten, 81, 61},
                {"testsrc2-av1.mp4", kAv1, 81, 61},        {"testsrc2-av1-10.mp4", kAv1Ten, 81, 61},   {"testsrc2-av1-gray.mp4", kAv1Grey, 81, 61},
                {"testsrc2-av1-422.mp4", kAv1Half, 81, 61}, {"testsrc2-av1-444.mp4", kAv1Full, 81, 61}, {"testsrc2-av1-444-10.mp4", kAv1FullTen, 80, 60},
                {"testsrc2-hevc-b.mp4", kHevc, 82, 62},    {"testsrc2-mpeg4.mp4", kMpeg4, 82, 62},    {"testsrc2-h263.3gp", kH263, 128, 96}};
  for (const auto& k : kClips) {
    const Pictures p = play_clip(k.name);
    if (p.crcs != k.crcs || p.times != tenths(k.crcs.size())) throw test::Failure(std::string("images ou temps différents : ") + k.name);
    CHECK(p.ended && !p.end_has_picture);
    CHECK_EQ(p.formats.size(), size_t(1));
    const OutputFormat& f = p.formats[0];
    CHECK(!f.audio);
    CHECK_EQ(f.width, k.width);
    CHECK_EQ(f.height, k.height);
    CHECK_EQ(f.stride, k.width);
    CHECK_EQ(f.slice_height, k.height);
    CHECK_EQ(f.color_format, bridge::media::kColorYUV420Planar);
  }
}

TEST(media_video_semi_planar) {
  const Clip c = clip("testsrc2-vp9.mp4");
  std::deque<DecodedBuffer> planar, semi;
  feed(*decoder_for(c), c.units, planar);
  feed(*decoder_for(c, bridge::media::kColorYUV420SemiPlanar), c.units, semi);
  CHECK_EQ(planar.size(), semi.size());
  CHECK_EQ(semi[0].format.color_format, bridge::media::kColorYUV420SemiPlanar);
  const Bytes &a = planar[1].data, &b = semi[1].data;
  const size_t luma = 81 * 61, chroma = 41 * 31;
  CHECK_EQ(b.size(), luma + 2 * chroma);
  CHECK(std::equal(a.begin(), a.begin() + long(luma), b.begin()));
  for (size_t i = 0; i < chroma; ++i) {
    CHECK(b[luma + 2 * i] == a[luma + i] && b[luma + 2 * i + 1] == a[luma + chroma + i]);
  }
}

TEST(media_video_tracks) {
  // av1C and vpcC become csd-0, with the profile and level they say; colr, the colours.
  Format f = clip("testsrc2-av1.mp4").format;
  CHECK_EQ(text(f, "mime"), "video/av01");
  CHECK_EQ(number(f, "profile"), 1);
  CHECK_EQ(number(f, "level"), 1);
  CHECK_EQ(int(buffer(f, "csd-0").at(0)), 0x81);
  CHECK_EQ(number(f, "color-standard"), 1);
  CHECK_EQ(number(f, "color-range"), 2);
  CHECK_EQ(number(f, "color-transfer"), 3);
  f = clip("testsrc2-av1-10.mp4").format;
  CHECK_EQ(number(f, "profile"), 2);
  f = clip("testsrc2-vp9.mp4").format;
  CHECK_EQ(text(f, "mime"), "video/x-vnd.on2.vp9");
  CHECK_EQ(number(f, "profile"), 1);
  CHECK(buffer(f, "csd-0") == (Bytes{1, 1, 0, 2, 1, 10, 3, 1, 8, 4, 1, 1}));
  f = clip("testsrc2-vp9-10.mp4").format;
  CHECK_EQ(number(f, "profile"), 0x1000);  // VP9Profile2HDR, by the transfer
  CHECK_EQ(number(f, "color-standard"), 6);
  CHECK_EQ(number(f, "color-transfer"), 6);
  f = clip("testsrc2-hevc-b.mp4").format;
  CHECK_EQ(number(f, "profile"), 1);
  CHECK_EQ(number(f, "color-range"), kNone);  // no colr: only its VUI says it

  f = clip("testsrc2-mpeg4.mp4").format;
  CHECK_EQ(text(f, "mime"), "video/mp4v-es");
  CHECK(buffer(f, "csd-0").size() > 4 && buffer(f, "csd-0")[3] == 0xb0);
  CHECK(number(f, "profile") == 1 && number(f, "level") == 4);  // Simple, level 1
  CHECK(number(f, "bitrate") > 0 && number(f, "max-bitrate") >= number(f, "bitrate"));
  f = clip("testsrc2-h263.3gp").format;
  CHECK_EQ(text(f, "mime"), "video/3gpp");
  CHECK(number(f, "profile") == 1 && number(f, "level") == 1);  // Baseline, level 10
  CHECK(f.find("csd-0") == nullptr);

  // What is missing or broken: a track without its box is left out, a broken vpcC is a broken file.
  const auto without = [](const char* name, const char* type) {
    Bytes file = read_file(name);
    file[find_box(file, type) + 4] = 'x';
    return open(file);
  };
  CHECK(without("testsrc2-av1.mp4", "av1C")->container().tracks.empty());
  CHECK(without("testsrc2-vp9.mp4", "vpcC")->container().tracks.empty());
  CHECK(without("testsrc2-mpeg4.mp4", "esds")->container().tracks.empty());
  CHECK(without("testsrc2-h263.3gp", "d263")->container().tracks[0].format.find("profile") == nullptr);
  CHECK(without("testsrc2-av1.mp4", "colr")->container().tracks[0].format.find("color-range") == nullptr);
  Bytes file = read_file("testsrc2-vp9.mp4");
  file[find_box(file, "vpcC") + 8] = 0;  // version 0
  auto broken = open(file);
  CHECK(!broken || broken->container().tracks.empty());
}

TEST(media_video_colors) {
  // From the stream for AV1 and HEVC, never for VP9 (its container's stand).
  OutputFormat f = play_clip("testsrc2-av1.mp4").formats[0];
  CHECK(f.color_standard == 1 && f.color_range == 2 && f.color_transfer == 3);
  f = play_clip("testsrc2-av1-gray.mp4").formats[0];
  CHECK(f.color_standard == 0 && f.color_transfer == 0);
  f = play_clip("testsrc2-hevc-b.mp4").formats[0];
  CHECK(f.color_standard == 1 && f.color_range == 1 && f.color_transfer == 3);
  f = play_clip("testsrc2-vp9-10.mp4").formats[0];
  CHECK(f.color_standard == 0 && f.color_range == 0 && f.color_transfer == 0);
  using bridge::media::platform_colors;
  CHECK_EQ(platform_colors(9, 18, 9, false).standard, 6);
  CHECK_EQ(platform_colors(9, 18, 9, false).transfer, 7);
  CHECK_EQ(platform_colors(5, 6, 6, true).standard, 2);
  CHECK_EQ(platform_colors(5, 6, 6, true).range, 1);
  CHECK_EQ(platform_colors(1, 1, 0, true).standard, 0);  // RGB: no number for it
}

TEST(media_video_size_change) {
  // Another size in the middle: every picture of before, then the new format.
  const char* const kPairs[][2] = {{"testsrc2-vp9.mp4", "testsrc2-vp9-opus.webm"}, {"testsrc2-av1.mp4", "testsrc2-av1-444-10.mp4"},
                                   {"testsrc2-hevc-b.mp4", "testsrc2-hevc.mkv"},   {"testsrc2-vp8.webm", "quadrants-vp8.webm"},
                                   {"testsrc2-mpeg4.mp4", "quadrants-mpeg4.mp4"},  {"testsrc2-h263.3gp", "quadrants-h263.3gp"},
                                   {"quadrants-h263.3gp", "testsrc2-h263.3gp"}};
  for (const auto& pair : kPairs) {
    const Clip a = clip(pair[0]), b = clip(pair[1]);
    const Pictures alone = play_clip(pair[1]);
    auto decoder = decoder_for(a);
    std::deque<DecodedBuffer> out;
    feed(*decoder, a.units, out);
    std::string error;
    if (const Bytes csd = buffer(b.format, "csd-0"); !csd.empty()) CHECK(decoder->queue(csd, 0, kFlagCodecConfig, out, &error));
    feed(*decoder, b.units, out);
    finish(*decoder, out);
    Pictures p;
    gather(out, p);
    CHECK_EQ(p.formats.size(), size_t(2));
    CHECK_EQ(p.formats[1].width, alone.formats[0].width);
    CHECK(p.crcs == both(play_clip(pair[0]).crcs, alone.crcs));
  }
}

TEST(media_video_flush) {
  const std::pair<const char*, const Crcs*> kClips[] = {
      {"testsrc2-vp8.webm", &kVp8}, {"testsrc2-vp9.mp4", &kVp9}, {"testsrc2-av1.mp4", &kAv1}, {"testsrc2-hevc-b.mp4", &kHevc},
      {"testsrc2-mpeg4.mp4", &kMpeg4}, {"testsrc2-h263.3gp", &kH263}};
  for (const auto& [name, crcs] : kClips) {
    const Clip c = clip(name);
    auto decoder = decoder_for(c);
    std::deque<DecodedBuffer> out;
    // In the middle of the second group, back to the start: nothing of before comes out.
    feed(*decoder, {c.units.begin(), c.units.begin() + long(c.units.size() * 3 / 4)}, out);
    Pictures p;
    gather(out, p);
    CHECK_EQ(p.formats.size(), size_t(1));
    decoder->flush();
    p.crcs.clear(), p.times.clear();
    feed(*decoder, c.units, out);
    finish(*decoder, out);
    gather(out, p);
    CHECK(p.crcs == *crcs);
    CHECK_EQ(p.formats.size(), size_t(1));  // it is still the same
    CHECK(p.times == tenths(crcs->size()));
    // Behind the end of the stream too, where an input without a flush is refused.
    std::string error;
    CHECK(!decoder->queue(c.units[0].bytes, 0, 0, out, &error));
    CHECK(!error.empty() && out.empty());
    decoder->flush();
    feed(*decoder, c.units, out);
    finish(*decoder, out);
    p.crcs.clear();
    gather(out, p);
    CHECK(p.crcs == *crcs);
  }
}

TEST(media_video_end_with_data) {
  // The last input marked as the end: its picture carries the mark, except for HEVC, which adds an empty one.
  for (const char* name : {"testsrc2-vp8.webm", "testsrc2-vp9.mp4", "testsrc2-av1-10.mp4", "testsrc2-hevc-b.mp4", "testsrc2-mpeg4.mp4",
                           "testsrc2-h263.3gp"}) {
    Clip c = clip(name);
    const Got last = std::move(c.units.back());
    c.units.pop_back();
    auto decoder = decoder_for(c);
    std::deque<DecodedBuffer> out;
    std::string error;
    feed(*decoder, c.units, out);
    CHECK(decoder->queue(last.bytes, last.time_us, kFlagEndOfStream, out, &error));
    Pictures p;
    gather(out, p);
    CHECK(p.ended);
    CHECK_EQ(p.end_has_picture, text(c.format, "mime") != "video/hevc");
    CHECK_EQ(p.crcs.size(), c.units.size() + 1);
  }
}

TEST(media_video_errors) {
  // VP9 in 4:4:4 has no output format on Android: an error, which stays until a flush.
  const Clip full = clip("testsrc2-vp9-444.webm"), fine = clip("testsrc2-vp9.mp4");
  auto decoder = decoder_for(full);
  std::deque<DecodedBuffer> out;
  std::string error;
  CHECK(!decoder->queue(full.units[0].bytes, 0, 0, out, &error));
  CHECK(error.find("4:2:0") != std::string::npos);
  CHECK(!decoder->queue(fine.units[0].bytes, 0, 0, out, &error));
  CHECK(out.empty());
  decoder->flush();
  CHECK(decoder->queue(fine.units[0].bytes, 0, 0, out, &error));
  CHECK_EQ(out.size(), size_t(2));

  // A VP8 key frame of 16383 x 16383, or of 1 x 1: refused by its header, before anything is allocated.
  for (const uint16_t side : {uint16_t(16383), uint16_t(1)}) {
    Clip c = clip("testsrc2-vp8.webm");
    Bytes& key = c.units[0].bytes;
    key[6] = key[8] = uint8_t(side);
    key[7] = key[9] = uint8_t(side >> 8);
    auto vp8 = decoder_for(c);
    CHECK(!vp8->queue(key, 0, 0, out, &error));
    CHECK(error.find("taille") != std::string::npos);
  }

  // An AV1 sequence header of 65536 x 65536 (its size fields all ones).
  Clip av1 = clip("testsrc2-av1.mp4");
  CodecConfig config;
  config.mime = "video/av01";
  auto huge = Decoder::create(config, &error);
  // A temporal delimiter, then: profile 0, still_picture and reduced_still_picture_header, level 0,
  // 16 bits for each side, both 65536, and the tools left out.
  const Bytes sequence = {0x12, 0x00, 0x0a, 0x0a, 0x18, 0x3f, 0xff, 0xff, 0xff, 0xff, 0xfc, 0x00, 0x08, 0x00};
  CHECK(!huge->queue(sequence, 0, 0, out, &error));
  CHECK(error.find("taille") != std::string::npos);

  // An MPEG-4 header (a video object layer alone) of 8191x8191, refused before the library reads it; of
  // 1922x1080, by the buffers, at the first picture. 1920x1920 is taken.
  const auto layer = [](uint32_t width, uint32_t height) {
    std::string bits;
    const auto put = [&](uint32_t v, int n) {
      while (n--) bits += char('0' + (v >> n & 1));
    };
    // random_accessible_vol, simple object, no verid, square pixels, no control parameters, rectangular
    put(0, 1), put(1, 8), put(0, 1), put(1, 4), put(0, 1), put(0, 2), put(1, 1);
    put(10, 16), put(1, 1), put(0, 1), put(1, 1);  // time increments of 1/10 s, not fixed
    put(width, 13), put(1, 1), put(height, 13), put(1, 1);
    // progressive, no OBMC, no sprite, 8 bits, H.263's quantiser, nothing else
    put(0b01000110, 8), put(0, 1);
    while (bits.size() % 8) bits += '1';
    Bytes b = {0, 0, 1, 0, 0, 0, 1, 0x20};
    for (size_t i = 0; i < bits.size(); i += 8) b.push_back(uint8_t(std::stoi(bits.substr(i, 8), nullptr, 2)));
    return b;
  };
  const Clip small = clip("testsrc2-mpeg4.mp4");
  const auto starts = [&](uint32_t width, uint32_t height) {
    CodecConfig mpeg4;
    mpeg4.mime = "video/mp4v-es";
    mpeg4.csd0 = layer(width, height);
    out.clear();
    error.clear();
    return Decoder::create(mpeg4, &error)->queue(small.units[0].bytes, 0, 0, out, &error);
  };
  for (const auto& [width, height] : {std::pair(8191u, 8191u), std::pair(1922u, 1080u)}) {
    CHECK(!starts(width, height));
    CHECK(error.find("taille") != std::string::npos);
  }
  CHECK(starts(82, 62));
  CHECK(out.size() == 2 && crc32(out[1].data) == kMpeg4[0]);
  CHECK(starts(1920, 1920) || error.find("taille") == std::string::npos);

  // Without its headers, MPEG-4 does not start; H.263 is no MPEG-4.
  Clip bare = small;
  bare.format = clip("testsrc2-h263.3gp").format;
  bare.format.set_string("mime", "video/mp4v-es");
  CHECK(!decoder_for(bare)->queue(small.units[0].bytes, 0, 0, out, &error));
  CHECK(!decoder_for(bare)->queue(clip("testsrc2-h263.3gp").units[0].bytes, 0, 0, out, &error));
}

TEST(media_video_damaged) {
  // Cut units, noise in place of data, units of noise: never a crash nor an endless loop, and the decoder
  // is still good after a flush (HEVC's errors stay: a new one).
  uint32_t state = 2463534242u;
  const auto noise = [&] {
    state ^= state << 13, state ^= state >> 17, state ^= state << 5;
    return state;
  };
  for (const char* name : {"testsrc2-vp8.webm", "testsrc2-vp9.mp4", "testsrc2-vp9-10.mp4", "testsrc2-av1.mp4", "testsrc2-av1-444.mp4",
                           "testsrc2-hevc-b.mp4", "testsrc2-mpeg4.mp4", "testsrc2-h263.3gp"}) {
    const Clip c = clip(name);
    const Crcs whole = play_clip(name).crcs;
    std::unique_ptr<Decoder> decoder = decoder_for(c);
    for (int round = 0; round < 60; ++round) {
      std::deque<DecodedBuffer> out;
      std::string error;
      bool ok = true;
      for (size_t i = 0; i < c.units.size() && ok; ++i) {
        Bytes unit = c.units[i].bytes;
        if (round % 3 == 0) {
          unit.resize(noise() % unit.size() + 1);
        } else if (round % 3 == 1) {
          for (int k = 0; k < 4; ++k) unit[noise() % unit.size()] = uint8_t(noise());
        } else {
          for (size_t k = noise() % 16; k < unit.size(); ++k) unit[k] = uint8_t(noise());
        }
        ok = decoder->queue(unit, c.units[i].time_us, 0, out, &error);
        if (!ok) CHECK(!error.empty());
      }
      if (ok) decoder->queue({}, 0, kFlagEndOfStream, out, &error);
      CHECK(out.size() <= 2 * c.units.size() + 2);
      decoder->flush();
      if (!ok && text(c.format, "mime") == "video/hevc") decoder = decoder_for(c);
    }
    std::deque<DecodedBuffer> out;
    decoder = decoder_for(c);
    feed(*decoder, c.units, out);
    finish(*decoder, out);
    Pictures p;
    gather(out, p);
    CHECK(p.crcs == whole);
  }
}

TEST(media_video_input_size) {
  CodecConfig c;
  c.mime = "video/av01";
  c.width = 1920, c.height = 1080;
  CHECK_EQ(bridge::media::input_buffer_size(c, 0), 2 << 20);
  c.width = 3840, c.height = 2160;
  CHECK_EQ(bridge::media::input_buffer_size(c, 0), 60 * 34 * 3072);
  c.mime = "video/mp4v-es";
  CHECK_EQ(bridge::media::input_buffer_size(c, 0), 120 * 120 * 384);
  c.mime = "video/av01";
  c.width = c.height = INT32_MAX;  // the format's word is not trusted
  CHECK_EQ(bridge::media::input_buffer_size(c, 0), 64 * 64 * 3072);
}

// Some of their filters are ours (third_party/libvpx/config/x86_64/subpixel_x86.c): every filter, position and size
// gives what the C version gives, on random and on extreme pixels.
TEST(media_video_filters) {
#define VERSIONS(name) \
  {vpx_convolve8_##name##c, vpx_convolve8_##name##ssse3, vpx_convolve8_##name##avx2, vpx_highbd_convolve8_##name##c, vpx_highbd_convolve8_##name##avx2}
  const struct {
    Convolve *plain, *ssse3, *avx2;
    HighConvolve *high, *high_avx2;
  } kKinds[] = {VERSIONS(), VERSIONS(avg_), VERSIONS(horiz_), VERSIONS(vert_), VERSIONS(avg_horiz_), VERSIONS(avg_vert_)};
#undef VERSIONS
  const bool avx2 = __builtin_cpu_supports("avx2");
  if (!__builtin_cpu_supports("ssse3")) return;
  vpx_dsp_rtcd();  // the C version of two directions calls the others through it
  // The block is on a multiple of 16, as in a decoder's picture: the versions for 16 pixels and more store aligned.
  constexpr int kStride = 96, kRows = 80, kAt = 8 * kStride + 16;
  std::minstd_rand noise(9);
  std::vector<uint8_t> in(kStride * kRows), before(in.size());
  std::vector<uint16_t> high_in(in.size()), high_before(in.size());
  int compared = 0;
  for (int turn = 0; turn < 2; ++turn) {
    for (size_t i = 0; i < in.size(); ++i) {
      in[i] = turn ? uint8_t(noise() % 2 * 255) : uint8_t(noise() >> 8);
      before[i] = uint8_t(noise() >> 8);
      high_in[i] = turn ? uint16_t(noise() % 2 * 1023) : uint16_t(noise() >> 8 & 1023);
      high_before[i] = uint16_t(noise() >> 8 & 1023);
    }
    for (const auto& kind : kKinds) {
      for (const Taps* filter : vp9_filter_kernels) {
        for (int at = 1; at < 16; ++at) {
          for (const auto& [w, h] : {std::pair{4, 4}, {4, 8}, {8, 4}, {8, 16}, {16, 8}, {32, 32}, {64, 64}}) {
            const auto run = [&](Convolve* f) {
              std::vector<uint8_t> out = before;
              CHECK_EQ(reinterpret_cast<uintptr_t>(out.data() + kAt) % 16, uintptr_t(0));  // not every compiler's code minds
              f(in.data() + kAt, kStride, out.data() + kAt, kStride, filter, at, 16, 16 - at, 16, w, h);
              return out;
            };
            const auto run_high = [&](HighConvolve* f) {
              std::vector<uint16_t> out = high_before;
              f(high_in.data() + kAt, kStride, out.data() + kAt, kStride, filter, at, 16, 16 - at, 16, w, h, 10);
              return out;
            };
            const std::vector<uint8_t> expected = run(kind.plain);
            CHECK(run(kind.ssse3) == expected);
            if (avx2) {
              CHECK(run(kind.avx2) == expected);
              CHECK(run_high(kind.high_avx2) == run_high(kind.high));
            }
            ++compared;
          }
        }
      }
    }
  }
  CHECK_EQ(compared, 2 * 6 * 5 * 15 * 7);
}
