// The MediaCodec decoders on Media Foundation (framework-bridge/media_codec_mf.h), fed the way
// MediaCodec feeds them: AAC access units after their AudioSpecificConfig (or ADTS frames),
// H.264 Annex B access units after the SPS and PPS of csd-0 and csd-1.
//
// Samples (tests/e2e/data/media, also pushed to the e2e host-media-codec), made once with
// FFmpeg 9.0.2:
//   ffmpeg -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=0.2" -ac 1 -c:a aac -b:a 48k
//          -f adts sine440-mono-44k.aac                                   (10 AAC LC frames)
//   ffmpeg -f lavfi -i "testsrc2=size=80x60:rate=10" -frames:v 5 -c:v libx264 -profile:v baseline
//          -pix_fmt yuv420p -g 5 -bf 0 -x264-params aud=1:keyint=5 -bitexact -f h264 testsrc2-80x60.h264
// H.264 decoding is exact: the reference CRC-32 of the pictures are those of FFmpeg's own
// decoding (ffmpeg -i testsrc2-80x60.h264 -f rawvideo -pix_fmt yuv420p).
// Where Media Foundation or its decoders are missing (Windows Server without its Media
// Foundation feature, N editions), the decoding tests say so and check nothing else.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "test.h"

using namespace aa;
using bridge::media::CodecConfig;
using bridge::media::DecodedBuffer;
using bridge::media::Decoder;

namespace {

std::vector<uint8_t> read_sample(const char* name) {
  std::ifstream in(std::string(AA_MEDIA_TEST_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

uint32_t crc32(const uint8_t* data, size_t size) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

struct AdtsFrame {
  std::vector<uint8_t> whole;  // with its header
  std::vector<uint8_t> raw;    // the access unit alone
};

// ADTS frames, and the AudioSpecificConfig their header describes (as an MP4 track's esds
// would hold it).
std::vector<AdtsFrame> split_adts(const std::vector<uint8_t>& file, std::vector<uint8_t>& asc) {
  std::vector<AdtsFrame> frames;
  size_t at = 0;
  while (at + 7 <= file.size() && file[at] == 0xFF && (file[at + 1] & 0xF0) == 0xF0) {
    size_t header = (file[at + 1] & 1) ? 7 : 9;
    size_t length = (size_t(file[at + 3] & 3) << 11) | (size_t(file[at + 4]) << 3) | (file[at + 5] >> 5);
    if (length < header || at + length > file.size()) break;
    if (asc.empty()) {
      unsigned object = (file[at + 2] >> 6) + 1, rate = (file[at + 2] >> 2) & 15;
      unsigned channels = ((file[at + 2] & 1) << 2) | (file[at + 3] >> 6);
      asc = {uint8_t((object << 3) | (rate >> 1)), uint8_t(((rate & 1) << 7) | (channels << 3))};
    }
    AdtsFrame f;
    f.whole.assign(file.begin() + long(at), file.begin() + long(at + length));
    f.raw.assign(file.begin() + long(at + header), file.begin() + long(at + length));
    frames.push_back(std::move(f));
    at += length;
  }
  return frames;
}

struct Nal {
  uint8_t type;
  std::vector<uint8_t> bytes;  // with its start code
};

std::vector<Nal> split_annex_b(const std::vector<uint8_t>& s) {
  std::vector<size_t> starts;
  for (size_t i = 0; i + 3 <= s.size(); ++i) {
    if (s[i] == 0 && s[i + 1] == 0 && s[i + 2] == 1) {
      starts.push_back(i > 0 && s[i - 1] == 0 ? i - 1 : i);
      i += 2;
    }
  }
  std::vector<Nal> nals;
  for (size_t k = 0; k < starts.size(); ++k) {
    size_t end = k + 1 < starts.size() ? starts[k + 1] : s.size();
    Nal n;
    n.bytes.assign(s.begin() + long(starts[k]), s.begin() + long(end));
    size_t header = starts[k] + (s[starts[k] + 2] == 1 ? 3 : 4);
    n.type = s[header] & 0x1F;
    nals.push_back(std::move(n));
  }
  return nals;
}

// The SPS and PPS (csd-0, csd-1) and the access units without them, as MPEG4Extractor gives an
// avc track: one per access unit delimiter.
std::vector<std::vector<uint8_t>> split_access_units(const std::vector<uint8_t>& stream, std::vector<uint8_t>& sps,
                                                     std::vector<uint8_t>& pps) {
  std::vector<std::vector<uint8_t>> units;
  for (Nal& n : split_annex_b(stream)) {
    if (n.type == 7) {
      sps = n.bytes;
    } else if (n.type == 8) {
      pps = n.bytes;
    } else if (n.type == 9) {
      units.emplace_back();
    } else if (!units.empty()) {
      units.back().insert(units.back().end(), n.bytes.begin(), n.bytes.end());
    }
  }
  return units;
}

bool skip_without(const char* mime) {
  std::string why;
  if (bridge::media::decoder_available(mime, &why)) return false;
  std::printf("  (%s : décodeur absent, test non exécuté : %s)\n", mime, why.c_str());
  return true;
}

struct AudioResult {
  bool formatted = false;
  int32_t rate = 0, channels = 0;
  std::vector<int16_t> pcm;
  bool eos = false;
  size_t buffers = 0;
};

AudioResult collect_audio(std::deque<DecodedBuffer>& out) {
  AudioResult r;
  for (DecodedBuffer& b : out) {
    if (b.format_change) {
      r.formatted = true;
      r.rate = b.format.sample_rate;
      r.channels = b.format.channels;
    } else if (b.eos) {
      r.eos = true;
    } else {
      size_t n = b.data.size() / 2;
      size_t at = r.pcm.size();
      r.pcm.resize(at + n);
      for (size_t i = 0; i < n; ++i) r.pcm[at + i] = int16_t(b.data[2 * i] | (b.data[2 * i + 1] << 8));
      ++r.buffers;
    }
  }
  return r;
}

// The tone's frequency from its rising zero crossings, away from the encoder's priming.
double frequency(const std::vector<int16_t>& pcm, int32_t rate) {
  size_t from = 2048, to = pcm.size() > 1024 ? pcm.size() - 1024 : 0;
  size_t first = 0, last = 0, crossings = 0;
  for (size_t i = from + 1; i < to; ++i) {
    if (pcm[i - 1] < 0 && pcm[i] >= 0) {
      if (crossings == 0) first = i;
      last = i;
      ++crossings;
    }
  }
  return crossings > 1 ? double(crossings - 1) * rate / double(last - first) : 0;
}

}  // namespace

TEST(media_audio_specific_config) {
  int32_t rate = 0, channels = 0;
  const uint8_t stereo[] = {0x12, 0x10};  // AAC LC, 44.1 kHz, 2 channels
  CHECK(bridge::media::parse_audio_specific_config(stereo, rate, channels));
  CHECK_EQ(rate, 44100);
  CHECK_EQ(channels, 2);
  const uint8_t mono[] = {0x11, 0x88};  // AAC LC, 48 kHz, 1 channel
  CHECK(bridge::media::parse_audio_specific_config(mono, rate, channels));
  CHECK_EQ(rate, 48000);
  CHECK_EQ(channels, 1);
  const uint8_t escaped[] = {0x17, 0x80, 0x2E, 0xE0, 0x10};  // explicit 24000 Hz, 2 channels
  CHECK(bridge::media::parse_audio_specific_config(escaped, rate, channels));
  CHECK_EQ(rate, 24000);
  CHECK_EQ(channels, 2);
  const uint8_t truncated[] = {0x12};
  CHECK(!bridge::media::parse_audio_specific_config(truncated, rate, channels));
}

TEST(media_codec_list) {
  const auto& list = bridge::media::codec_descriptions();
  const char* const kNames[][2] = {{"c2.android.aac.decoder", "OMX.google.aac.decoder"},
                                   {"c2.android.amrnb.decoder", "OMX.google.amrnb.decoder"},
                                   {"c2.android.amrwb.decoder", "OMX.google.amrwb.decoder"}, {"c2.android.av1-dav1d.decoder", nullptr},
                                   {"c2.android.avc.decoder", "OMX.google.h264.decoder"},  {"c2.android.flac.decoder", "OMX.google.flac.decoder"},
                                   {"c2.android.h263.decoder", "OMX.google.h263.decoder"},
                                   {"c2.android.hevc.decoder", "OMX.google.hevc.decoder"}, {"c2.android.mp3.decoder", "OMX.google.mp3.decoder"},
                                   {"c2.android.mpeg4.decoder", "OMX.google.mpeg4.decoder"},
                                   {"c2.android.opus.decoder", "OMX.google.opus.decoder"}, {"c2.android.raw.decoder", "OMX.google.raw.decoder"},
                                   {"c2.android.vorbis.decoder", "OMX.google.vorbis.decoder"}, {"c2.android.vp8.decoder", "OMX.google.vp8.decoder"},
                                   {"c2.android.vp9.decoder", "OMX.google.vp9.decoder"}};
  CHECK_EQ(list.size(), std::size(kNames));
  for (size_t i = 0; i < list.size(); ++i) {
    CHECK(bridge::media::named(list[i], kNames[i][0]));
    CHECK_EQ(list[i].alias != nullptr, kNames[i][1] != nullptr);
    if (kNames[i][1]) CHECK(bridge::media::named(list[i], kNames[i][1]));
    CHECK(!bridge::media::named(list[i], ""));
  }
  std::string why;
  CHECK(bridge::media::decoder_available("audio/mpeg", &why));  // with or without Media Foundation
  CHECK(bridge::media::decoder_available("audio/flac", &why));
  CHECK(bridge::media::decoder_available("audio/opus", &why));
  CHECK(bridge::media::decoder_available("audio/raw", &why));
  CHECK(bridge::media::decoder_available("audio/vorbis", &why));
  for (const char* mime : {"video/av01", "video/hevc", "video/x-vnd.on2.vp8", "video/x-vnd.on2.vp9", "video/mp4v-es", "video/3gpp"}) CHECK(bridge::media::decoder_available(mime, &why));
  for (const char* mime : {"audio/3gpp", "audio/amr-wb"}) CHECK(bridge::media::decoder_available(mime, &why));
  CHECK(!bridge::media::decoder_available("audio/ac3", &why));
  CHECK(!why.empty());
}

TEST(media_aac_decoder) {
  if (skip_without("audio/mp4a-latm")) return;
  std::vector<uint8_t> asc;
  std::vector<AdtsFrame> frames = split_adts(read_sample("sine440-mono-44k.aac"), asc);
  CHECK_EQ(frames.size(), size_t(10));
  CHECK_EQ(asc, (std::vector<uint8_t>{0x12, 0x08}));
  // Raw access units after the AudioSpecificConfig of csd-0 (an MP4 track), then the same
  // frames with their ADTS headers ("is-adts" = 1): the same samples.
  for (bool adts : {false, true}) {
    CodecConfig config;
    config.mime = "audio/mp4a-latm";
    config.sample_rate = 44100;
    config.channels = 1;
    config.adts = adts;
    if (!adts) config.csd0 = asc;
    std::string error;
    auto decoder = Decoder::create(config, &error);
    CHECK(decoder != nullptr);
    if (!decoder) {
      std::printf("  %s\n", error.c_str());
      return;
    }
    CHECK_EQ(decoder->initial_format().sample_rate, 44100);
    std::deque<DecodedBuffer> out;
    for (size_t i = 0; i < frames.size(); ++i) {
      const auto& unit = adts ? frames[i].whole : frames[i].raw;
      bool ok = decoder->queue(unit, int64_t(i) * 1024 * 1000000 / 44100, 0, out, &error);
      if (!ok) std::printf("  %s\n", error.c_str());
      CHECK(ok);
    }
    CHECK(decoder->queue({}, 0, bridge::media::kFlagEndOfStream, out, &error));
    CHECK(out.front().format_change);
    CHECK(out.back().eos);
    AudioResult r = collect_audio(out);
    CHECK(r.formatted);
    CHECK(r.eos);
    CHECK_EQ(r.rate, 44100);
    CHECK_EQ(r.channels, 1);
    // 1024 samples per AAC LC frame.
    CHECK_EQ(r.pcm.size(), frames.size() * 1024);
    double f = frequency(r.pcm, r.rate);
    CHECK(f > 430 && f < 450);
    int32_t peak = 0;
    for (int16_t v : r.pcm) peak = std::max(peak, std::abs(int32_t(v)));
    CHECK(peak > 2000);  // lavfi's sine: an eighth of full scale (4096)
  }
}

TEST(media_aac_decoder_errors) {
  if (skip_without("audio/mp4a-latm")) return;
  // Raw AAC without its AudioSpecificConfig: C2SoftAacDec has nothing to configure from.
  CodecConfig config;
  config.mime = "audio/mp4a-latm";
  config.sample_rate = 44100;
  config.channels = 1;
  std::string error;
  auto decoder = Decoder::create(config, &error);
  CHECK(decoder != nullptr);
  std::deque<DecodedBuffer> out;
  const uint8_t unit[] = {0x21, 0x10, 0x04};
  CHECK(!decoder->queue(unit, 0, 0, out, &error));
  CHECK(!error.empty());
  // The configuration given as a codec config buffer instead.
  std::vector<uint8_t> asc;
  std::vector<AdtsFrame> frames = split_adts(read_sample("sine440-mono-44k.aac"), asc);
  auto late = Decoder::create(config, &error);
  CHECK(late->queue(asc, 0, bridge::media::kFlagCodecConfig, out, &error));
  CHECK(out.empty());
  CHECK(late->queue(frames[0].raw, 0, 0, out, &error));
  CHECK(late->queue(frames[1].raw, 23219, 0, out, &error));
  AudioResult r = collect_audio(out);
  CHECK(r.formatted);
  CHECK(r.pcm.size() >= 1024);
}

namespace {

struct VideoResult {
  std::vector<bridge::media::OutputFormat> formats;
  std::vector<std::vector<uint8_t>> frames;
  std::vector<int64_t> pts;
  bool eos = false;
};

VideoResult collect_video(std::deque<DecodedBuffer>& out) {
  VideoResult r;
  for (DecodedBuffer& b : out) {
    if (b.format_change) {
      r.formats.push_back(b.format);
    } else if (b.eos) {
      r.eos = true;
    } else {
      r.frames.push_back(b.data);
      r.pts.push_back(b.pts_us);
    }
  }
  return r;
}

}  // namespace

TEST(media_avc_decoder) {
  if (skip_without("video/avc")) return;
  std::vector<uint8_t> sps, pps;
  auto units = split_access_units(read_sample("testsrc2-80x60.h264"), sps, pps);
  CHECK_EQ(units.size(), size_t(5));
  CHECK(!sps.empty());
  CHECK(!pps.empty());
  // FFmpeg's decoding of the same stream, picture by picture (I420, 80x60).
  const uint32_t kI420[] = {0x26f85dc8, 0xb2a4e52b, 0xc9c58b9d, 0x3d9f40e6, 0xb5532586};
  const uint32_t kFirstLuma = 0x583cf975;
  for (int32_t color : {0, bridge::media::kColorYUV420SemiPlanar}) {
    CodecConfig config;
    config.mime = "video/avc";
    config.width = 80;
    config.height = 60;
    config.color_format = color;
    config.csd0 = sps;
    config.csd1 = pps;
    std::string error;
    auto decoder = Decoder::create(config, &error);
    CHECK(decoder != nullptr);
    if (!decoder) {
      std::printf("  %s\n", error.c_str());
      return;
    }
    std::deque<DecodedBuffer> out;
    for (size_t i = 0; i < units.size(); ++i) {
      bool ok = decoder->queue(units[i], int64_t(i) * 100000, i == 0 ? bridge::media::kFlagKeyFrame : 0, out, &error);
      if (!ok) std::printf("  %s\n", error.c_str());
      CHECK(ok);
    }
    CHECK(decoder->queue({}, 0, bridge::media::kFlagEndOfStream, out, &error));
    VideoResult r = collect_video(out);
    CHECK(r.eos);
    CHECK_EQ(r.formats.size(), size_t(1));
    CHECK_EQ(r.formats[0].width, 80);
    CHECK_EQ(r.formats[0].height, 60);
    CHECK_EQ(r.formats[0].stride, 80);
    CHECK_EQ(r.formats[0].slice_height, 60);
    CHECK_EQ(r.formats[0].color_format, color ? color : bridge::media::kColorYUV420Planar);
    CHECK_EQ(r.frames.size(), size_t(5));
    CHECK_EQ(r.pts, (std::vector<int64_t>{0, 100000, 200000, 300000, 400000}));
    for (size_t i = 0; i < r.frames.size(); ++i) {
      CHECK_EQ(r.frames[i].size(), size_t(80 * 60 * 3 / 2));
      if (r.frames[i].size() != size_t(80 * 60 * 3 / 2)) continue;
      if (i == 0) CHECK_EQ(crc32(r.frames[i].data(), 80 * 60), kFirstLuma);
      if (color == bridge::media::kColorYUV420SemiPlanar) {
        // NV12 back to I420: the same picture.
        std::vector<uint8_t> i420(r.frames[i].begin(), r.frames[i].begin() + 4800);
        for (size_t p = 0; p < 2; ++p) {
          for (size_t k = 0; k < 1200; ++k) i420.push_back(r.frames[i][4800 + 2 * k + p]);
        }
        CHECK_EQ(crc32(i420.data(), i420.size()), kI420[i]);
      } else {
        CHECK_EQ(crc32(r.frames[i].data(), r.frames[i].size()), kI420[i]);
      }
    }
  }
}

TEST(media_avc_decoder_flush) {
  if (skip_without("video/avc")) return;
  std::vector<uint8_t> sps, pps;
  auto units = split_access_units(read_sample("testsrc2-80x60.h264"), sps, pps);
  CodecConfig config;
  config.mime = "video/avc";
  config.width = 80;
  config.height = 60;
  std::string error;
  auto decoder = Decoder::create(config, &error);
  CHECK(decoder != nullptr);
  if (!decoder) return;
  // SPS and PPS as codec config buffers (BUFFER_FLAG_CODEC_CONFIG), then two pictures dropped by
  // a flush; the stream again from its first picture (the parameter sets sent again).
  std::deque<DecodedBuffer> out;
  CHECK(decoder->queue(sps, 0, bridge::media::kFlagCodecConfig, out, &error));
  CHECK(decoder->queue(pps, 0, bridge::media::kFlagCodecConfig, out, &error));
  CHECK(decoder->queue(units[0], 0, 0, out, &error));
  CHECK(decoder->queue(units[1], 100000, 0, out, &error));
  decoder->flush();
  out.clear();
  for (size_t i = 0; i < units.size(); ++i) CHECK(decoder->queue(units[i], 1000000 + int64_t(i) * 100000, 0, out, &error));
  CHECK(decoder->queue({}, 0, bridge::media::kFlagEndOfStream, out, &error));
  VideoResult r = collect_video(out);
  CHECK_EQ(r.frames.size(), size_t(5));
  if (!r.frames.empty()) CHECK_EQ(crc32(r.frames[0].data(), r.frames[0].size()), 0x26f85dc8u);
  CHECK_EQ(r.pts.front(), int64_t(1000000));
}
