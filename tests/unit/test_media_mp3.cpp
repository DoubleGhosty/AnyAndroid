// MP3 for MediaExtractor and MediaCodec (framework-bridge/media_mp3.h): MP3Extractor's sync, tags,
// formats, times and seeking (bit rate, Xing table, VBRI table), then C2SoftMp3Dec and the
// SkipCutBuffer behind it. Nothing here needs Media Foundation.
//
// Samples (tests/e2e/data/media), made once with FFmpeg 9.0.2 and libmp3lame, half a second of a
// 440 Hz sine of amplitude 4096/32768 ($S is sine=frequency=440:sample_rate=44100:duration=0.5):
//   ffmpeg -f lavfi -i "$S" -ac 1 -c:a libmp3lame -b:a 48k -write_xing 0 -id3v2_version 0 -bitexact
//          sine440-cbr48.mp3        (no tag, no table)
//   ffmpeg -f lavfi -i "$S" -af "volume='if(lt(t,0.25),1,0.05)':eval=frame" -ac 1 -c:a libmp3lame
//          -q:a 6 -id3v2_version 0 -bitexact sine440-vbr-xing.mp3    (Xing)
//   ffmpeg -f lavfi -i "$S" -ac 2 -c:a libmp3lame -b:a 64k -id3v2_version 3 -metadata title=Sinus
//          -metadata artist=ffmpeg -bitexact sine440-info-id3.mp3    (ID3v2.3, Info)
//   ffmpeg -f lavfi -i "sine=frequency=440:sample_rate=16000:duration=0.5" -ac 1 -c:a libmp3lame
//          -b:a 24k -id3v2_version 0 -bitexact sine440-mpeg2-16k.mp3 (MPEG-2, Info)
// The frames' positions and sizes are ffprobe's (-show_entries packet=pos,size), the durations and
// LAME's delays are read from the tags' bytes; where a seek leads was worked out from the tables by
// AOSP's formulas, apart from this code.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_decoder.h"
#include "framework-bridge/media_extractor.h"
#include "framework-bridge/media_mp3.h"
#include "test.h"

using namespace aa;
using bridge::media::CodecConfig;
using bridge::media::Container;
using bridge::media::DecodedBuffer;
using bridge::media::Decoder;
using bridge::media::Extractor;
using bridge::media::Format;
using bridge::media::FormatValue;
using bridge::media::MemorySource;
using bridge::media::Sample;
using bridge::media::SeekMode;

namespace {

using Bytes = std::vector<uint8_t>;

Bytes read_file(const char* name) {
  std::ifstream in(std::string(AA_MEDIA_TEST_DIR) + "/" + name, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::unique_ptr<Extractor> open(Bytes bytes) {
  auto source = std::make_shared<MemorySource>(std::move(bytes));
  Container c;
  std::string error;
  if (!bridge::media::open_container(*source, c, &error)) return nullptr;
  return std::make_unique<Extractor>(source, std::move(c));
}

int64_t number(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v ? v->number : -12345;
}
std::string text(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v ? v->text : "(absent)";
}

struct Frame {
  int64_t position = -1, size = -1, time_us = -1;
};
Frame current(Extractor& x) {
  const Sample* s = nullptr;
  if (x.current(nullptr, &s) != Extractor::Status::kOk) return {};
  return {int64_t(s->offset), int64_t(s->size), s->time_us};
}
std::vector<Frame> drain(Extractor& x) {
  std::vector<Frame> out;
  for (Frame f = current(x); f.position >= 0; f = current(x)) {
    out.push_back(f);
    if (x.advance() != Extractor::Status::kOk) break;
  }
  return out;
}
// Where a seek leads, the same in the three modes: MP3Source does not look at them.
Frame seek(Extractor& x, int64_t time_us) {
  Frame first;
  for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
    x.seek_to(time_us, mode);
    const Frame f = current(x);
    if (mode == SeekMode::kPreviousSync) first = f;
    CHECK_EQ(f.position, first.position);
    CHECK_EQ(f.time_us, first.time_us);
  }
  return first;
}
void check_frame(const Frame& f, int64_t position, int64_t time_us) {
  CHECK_EQ(f.position, position);
  CHECK_EQ(f.time_us, time_us);
}

Bytes operator+(Bytes a, const Bytes& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
Bytes ascii(const std::string& s) { return Bytes(s.begin(), s.end()); }
Bytes be(uint32_t v, int bytes) {
  Bytes b;
  for (int i = bytes - 1; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i)));
  return b;
}
Bytes syncsafe(uint32_t v) {
  return {uint8_t(v >> 21 & 0x7f), uint8_t(v >> 14 & 0x7f), uint8_t(v >> 7 & 0x7f), uint8_t(v & 0x7f)};
}
Bytes id3(int version, const Bytes& body) { return Bytes{'I', 'D', '3', uint8_t(version), 0, 0} + syncsafe(uint32_t(body.size())) + body; }

// The 21 frames of sine440-cbr48.mp3, as ffprobe places them.
constexpr int64_t kCbr[] = {0,    156,  313,  470,  627,  783,  940,  1097, 1254, 1410, 1567,
                            1724, 1881, 2037, 2194, 2351, 2508, 2664, 2821, 2978, 3134};

// The same behind a VBRI frame of 156 bytes: 21 frames in seven entries of three.
Bytes vbri_file(int entry_size, uint32_t scale) {
  const Bytes cbr = read_file("sine440-cbr48.mp3");
  Bytes f(cbr.begin(), cbr.begin() + 4);
  f.resize(36);
  f = f + ascii("VBRI") + be(1, 2) + be(0, 2) + be(75, 2) + be(uint32_t(cbr.size()), 4) + be(21, 4) + be(7, 2) + be(scale, 2) +
      be(uint32_t(entry_size), 2) + be(3, 2);
  for (size_t i = 0; i < 7; ++i) {
    const int64_t end = i == 6 ? int64_t(cbr.size()) : kCbr[3 * i + 3];
    f = f + be(uint32_t(end - kCbr[3 * i]) / scale, entry_size);
  }
  f.resize(156);
  return f + cbr;
}

struct Decoded {
  bool ok = true;
  int formats = 0, buffers = 0, empty = 0;
  int32_t rate = 0, channels = 0;
  std::vector<int16_t> pcm;
  std::vector<int64_t> times;
  bool ended = false;
};
void take(std::deque<DecodedBuffer>& out, Decoded& d) {
  for (const DecodedBuffer& b : out) {
    if (b.format_change) {
      d.formats++;
      d.rate = b.format.sample_rate;
      d.channels = b.format.channels;
      continue;
    }
    d.buffers++;
    if (b.data.empty()) d.empty++;
    d.times.push_back(b.pts_us);
    for (size_t i = 0; i + 1 < b.data.size(); i += 2) d.pcm.push_back(int16_t(b.data[i] | b.data[i + 1] << 8));
    if (b.eos) d.ended = true;
  }
  out.clear();
}
CodecConfig config_of(const Format& f) {
  CodecConfig c;
  c.mime = text(f, "mime");
  c.sample_rate = int32_t(number(f, "sample-rate"));
  c.channels = int32_t(number(f, "channel-count"));
  if (f.find("encoder-delay")) c.encoder_delay = int32_t(number(f, "encoder-delay"));
  if (f.find("encoder-padding")) c.encoder_padding = int32_t(number(f, "encoder-padding"));
  return c;
}
// The selected track from where it stands, to its end.
Decoded play(Extractor& x, Decoder& decoder) {
  Decoded d;
  std::deque<DecodedBuffer> out;
  std::string error;
  const Sample* s = nullptr;
  Bytes data;
  while (d.ok && x.current(nullptr, &s) == Extractor::Status::kOk) {
    d.ok = bridge::media::read_sample(x.source(), x.container().tracks[0], *s, data) && decoder.queue(data, s->time_us, 0, out, &error);
    if (x.advance() != Extractor::Status::kOk) break;
  }
  d.ok = d.ok && decoder.queue({}, 0, bridge::media::kFlagEndOfStream, out, &error);
  if (!d.ok) std::printf("  %s\n", error.c_str());
  take(out, d);
  return d;
}

// A channel against sin(2 pi 440 t): its amplitude, how many samples late it is, and what is left
// once that sine is taken away (root mean square, over the amplitude).
struct Fit {
  double amplitude = 0, late = 0, residue = 0;
};
Fit fit_sine(const Decoded& d, int channel) {
  const double w = 2 * 3.14159265358979323846 * 440 / d.rate;
  // Half a second at most, away from both ends (the MP3 without LAME's tag ends in silence).
  const int edge = 1200, frames = std::min(int(d.pcm.size()) / d.channels, d.rate / 2);
  double ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, xx = 0;
  for (int i = edge; i < frames - edge; ++i) {
    const double x = d.pcm[size_t(i * d.channels + channel)], s = std::sin(w * i), c = std::cos(w * i);
    ss += s * s, cc += c * c, sc += s * c, xs += x * s, xc += x * c, xx += x * x;
  }
  const double det = ss * cc - sc * sc, a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det;
  Fit f;
  f.amplitude = std::hypot(a, b);
  f.late = -std::atan2(b, a) / w;
  f.residue = std::sqrt(std::max(0.0, xx - a * xs - b * xc) / (frames - 2 * edge)) / f.amplitude;
  return f;
}

}  // namespace

// A constant bit rate without a table: the duration and the times of a seek come from the bit rate.
TEST(media_mp3_constant_bitrate) {
  auto x = open(read_file("sine440-cbr48.mp3"));
  CHECK(x != nullptr);
  CHECK_EQ(text(x->container().format, "mime"), std::string("audio/mpeg"));
  CHECK_EQ(x->container().tracks.size(), size_t(1));
  const Format& f = x->container().tracks[0].format;
  CHECK_EQ(text(f, "mime"), std::string("audio/mpeg"));
  CHECK_EQ(number(f, "sample-rate"), int64_t(44100));
  CHECK_EQ(number(f, "channel-count"), int64_t(1));
  CHECK_EQ(number(f, "bitrate"), int64_t(48000));
  CHECK_EQ(number(f, "durationUs"), int64_t(548500));  // ffprobe: 0.548500
  CHECK(f.find("encoder-delay") == nullptr);
  CHECK(f.find("encoder-padding") == nullptr);

  CHECK(x->select_track(0));
  const auto frames = drain(*x);
  CHECK_EQ(frames.size(), std::size(kCbr));
  for (size_t i = 0; i < frames.size(); ++i) {
    check_frame(frames[i], kCbr[i], int64_t(i) * 1152 * 1000000 / 44100);
    CHECK_EQ(frames[i].size, (i + 1 < frames.size() ? kCbr[i + 1] : 3291) - kCbr[i]);
  }
  CHECK_EQ(current(*x).position, int64_t(-1));

  // 250 ms are 1500 bytes in: the next frame is the 11th, 1567 bytes in, 261166 µs at 48 kbit/s.
  check_frame(seek(*x, 0), 0, 0);
  check_frame(seek(*x, 250000), 1567, 261166);
  CHECK(x->advance() == Extractor::Status::kOk);
  check_frame(current(*x), 1724, 261166 + 26122);
  check_frame(seek(*x, 400000), 2508, 418000);
  // Three frames must follow the one a lost reading resumes at: not so near the end.
  CHECK_EQ(seek(*x, 500000).position, int64_t(-1));
  CHECK_EQ(seek(*x, 5000000).position, int64_t(-1));
  CHECK_EQ(seek(*x, INT64_MAX).position, int64_t(-1));
  check_frame(seek(*x, 0), 0, 0);  // the end is not for ever
}

// Xing and Info frames: LAME's delays, the duration from the count of frames, seeks by the table.
TEST(media_mp3_xing) {
  auto x = open(read_file("sine440-vbr-xing.mp3"));
  CHECK(x != nullptr);
  const Format& f = x->container().tracks[0].format;
  CHECK_EQ(number(f, "durationUs"), int64_t(548571));  // 21 frames
  CHECK_EQ(number(f, "encoder-delay"), int64_t(576));
  CHECK_EQ(number(f, "encoder-padding"), int64_t(1566));
  CHECK(x->select_track(0));
  const auto frames = drain(*x);
  CHECK_EQ(frames.size(), size_t(21));
  check_frame(frames[0], 182, 0);  // the Xing frame is not a sample
  CHECK_EQ(frames[0].size, int64_t(626));
  check_frame(frames[1], 808, 26122);
  check_frame(frames[10], 1744, 261224);
  CHECK_EQ(frames[10].size, int64_t(261));
  check_frame(frames[20], 2941, 522448);
  check_frame(seek(*x, 0), 182, 0);
  check_frame(seek(*x, 100000), 1328, 100000);  // the time asked for, whatever the frame
  check_frame(seek(*x, 250000), 2005, 250000);
  CHECK(x->advance() == Extractor::Status::kOk);
  check_frame(current(*x), 2109, 276122);
  CHECK_EQ(seek(*x, 400000).position, int64_t(-1));
  CHECK_EQ(seek(*x, INT64_MAX).position, int64_t(-1));

  x = open(read_file("sine440-mpeg2-16k.mp3"));  // 576 samples a frame, the tag 9 bytes in
  CHECK(x != nullptr);
  const Format& g = x->container().tracks[0].format;
  CHECK_EQ(number(g, "sample-rate"), int64_t(16000));
  CHECK_EQ(number(g, "bitrate"), int64_t(24000));
  CHECK_EQ(number(g, "durationUs"), int64_t(576000));
  CHECK_EQ(number(g, "encoder-delay"), int64_t(576));
  CHECK_EQ(number(g, "encoder-padding"), int64_t(640));
  CHECK(x->select_track(0));
  const auto short_frames = drain(*x);
  CHECK_EQ(short_frames.size(), size_t(16));
  for (size_t i = 0; i < short_frames.size(); ++i) check_frame(short_frames[i], 180 + 108 * int64_t(i), 36000 * int64_t(i));
  check_frame(seek(*x, 100000), 720, 100000);
  check_frame(seek(*x, 250000), 1260, 250000);
}

// VBRI: a seek goes to the start of a segment, and says so.
TEST(media_mp3_vbri) {
  for (const auto& [entry_size, scale] : {std::pair<int, uint32_t>{2, 1}, {1, 2}, {3, 1}, {4, 1}}) {
    auto x = open(vbri_file(entry_size, scale));
    CHECK(x != nullptr);
    const Format& f = x->container().tracks[0].format;
    CHECK_EQ(number(f, "durationUs"), int64_t(548571));
    CHECK(f.find("encoder-delay") == nullptr);
    CHECK(x->select_track(0));
    const auto frames = drain(*x);
    CHECK_EQ(frames.size(), size_t(21));
    check_frame(frames[0], 156, 0);
    check_frame(seek(*x, 0), 156, 0);
    // Seven segments of 78367 µs: the third one's end is the tenth frame.
    check_frame(seek(*x, 200000), 156 + kCbr[9], 235101);
    CHECK(x->advance() == Extractor::Status::kOk);
    check_frame(current(*x), 156 + kCbr[10], 235101 + 26122);
    CHECK_EQ(seek(*x, 5000000).position, int64_t(-1));
  }
}

TEST(media_mp3_id3) {
  auto x = open(read_file("sine440-info-id3.mp3"));
  CHECK(x != nullptr);
  const Format& f = x->container().tracks[0].format;
  CHECK_EQ(number(f, "channel-count"), int64_t(2));
  CHECK_EQ(number(f, "bitrate"), int64_t(64000));
  CHECK_EQ(number(f, "durationUs"), int64_t(548571));
  CHECK_EQ(number(f, "encoder-delay"), int64_t(576));
  CHECK_EQ(number(f, "encoder-padding"), int64_t(1566));
  CHECK(x->select_track(0));
  const auto frames = drain(*x);
  CHECK_EQ(frames.size(), size_t(21));
  check_frame(frames[0], 263, 0);
  check_frame(frames[1], 471, 26122);
  check_frame(frames[20], 4442, 522448);
  check_frame(seek(*x, 100000), 1307, 100000);
  check_frame(seek(*x, 400000), 3815, 400000);

  // Two tags in a row, the first with frames of sound inside: they are skipped.
  const Bytes cbr = read_file("sine440-cbr48.mp3");
  const Bytes tags = id3(3, cbr) + id3(4, Bytes(20));
  x = open(tags + cbr);
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  check_frame(current(*x), int64_t(tags.size()), 0);
  CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), int64_t(548500));

  // iTunes's comment, in the three versions, before LAME's values: hexadecimal.
  const Bytes value = Bytes{0, 'e', 'n', 'g'} + ascii("iTunSMPB") + Bytes{0} + ascii(" 00000000 00000210 00000A0E 0000000000005622") + Bytes{0};
  const auto n = uint32_t(value.size());
  const Bytes padding(30);
  for (const Bytes& tag : {id3(2, ascii("COM") + be(n, 3) + value + padding), id3(3, ascii("COMM") + be(n, 4) + Bytes(2) + value + padding),
                           id3(4, ascii("COMM") + syncsafe(n) + Bytes(2) + value + padding)}) {
    for (const char* name : {"sine440-cbr48.mp3", "sine440-vbr-xing.mp3"}) {
      x = open(tag + read_file(name));
      CHECK(x != nullptr);
      CHECK_EQ(number(x->container().tracks[0].format, "encoder-delay"), int64_t(0x210));
      CHECK_EQ(number(x->container().tracks[0].format, "encoder-padding"), int64_t(0xA0E));
    }
  }
}

TEST(media_mp3_damaged) {
  const Bytes cbr = read_file("sine440-cbr48.mp3");
  // Cut in its last frame.
  auto x = open(Bytes(cbr.begin(), cbr.end() - 10));
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), size_t(20));
  // Sync lost: found again behind 500 other bytes, the times going on.
  Bytes holed(cbr.begin(), cbr.begin() + kCbr[8]);
  holed = holed + Bytes(500, 0x55) + Bytes(cbr.begin() + kCbr[8], cbr.end());
  x = open(holed);
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  const auto frames = drain(*x);
  CHECK_EQ(frames.size(), size_t(21));
  check_frame(frames[8], 500 + kCbr[8], 208979);
  // Lost for good.
  x = open(cbr + Bytes(200000));
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), size_t(21));

  // Not MP3, or too short to be sure (four frames).
  CHECK(open(Bytes()) == nullptr);
  CHECK(open(Bytes(3)) == nullptr);
  CHECK(open(Bytes(1 << 20)) == nullptr);
  CHECK(open(Bytes(1 << 20, 0xff)) == nullptr);
  CHECK(open(Bytes(cbr.begin(), cbr.begin() + kCbr[3])) == nullptr);
  CHECK(open(ascii("RIFF") + cbr) == nullptr);
  Bytes tags;
  for (int i = 0; i < 20000; ++i) tags = std::move(tags) + id3(3, {});
  CHECK(open(tags) == nullptr);
  // The table's frame, then nothing: MP3Extractor stands, without a track or a type.
  const Bytes xing = read_file("sine440-vbr-xing.mp3");
  x = open(Bytes(xing.begin(), xing.begin() + 1000));
  CHECK(x != nullptr);
  CHECK_EQ(x->container().tracks.size(), size_t(0));
  CHECK(x->container().format.find("mime") == nullptr);
}

// Random bytes, and the samples with bytes changed at random: whatever comes out lies in the file,
// and everything ends.
TEST(media_mp3_hostile) {
  const auto start = std::chrono::steady_clock::now();
  std::mt19937 random(440);
  Bytes noise(1 << 20);
  for (uint8_t& b : noise) b = uint8_t(random());
  open(noise);
  const Bytes files[] = {read_file("sine440-cbr48.mp3"), read_file("sine440-vbr-xing.mp3"), read_file("sine440-info-id3.mp3"),
                         read_file("sine440-mpeg2-16k.mp3"), vbri_file(2, 1)};
  int opened = 0, decoded = 0;
  for (int round = 0; round < 1500; ++round) {
    Bytes file = files[size_t(round) % std::size(files)];
    const size_t head = round % 2 ? 300 : file.size();  // the tags, or anywhere
    for (int i = 0; i < 1 + round % 13; ++i) file[random() % head] = uint8_t(round % 3 ? random() : 0xff);
    if (round % 7 == 0) file.resize(random() % file.size());
    const auto size = int64_t(file.size());
    auto x = open(std::move(file));
    if (!x || x->container().tracks.empty()) continue;
    opened++;
    if (!x->select_track(0)) continue;
    for (int64_t time : {int64_t(0), int64_t(123456), int64_t(random()), INT64_MAX}) {
      x->seek_to(time, SeekMode::kClosestSync);
      const Frame f = current(*x);
      CHECK(f.position < 0 || f.position + f.size <= size);
    }
    x->seek_to(0, SeekMode::kClosestSync);
    if (text(x->container().tracks[0].format, "mime") != "audio/mpeg") continue;
    auto decoder = Decoder::create(config_of(x->container().tracks[0].format), nullptr);
    CHECK(decoder != nullptr);
    std::deque<DecodedBuffer> out;
    std::string error;
    const Sample* s = nullptr;
    Bytes data;
    size_t frames = 0;
    bool ok = true;
    while (ok && x->current(nullptr, &s) == Extractor::Status::kOk) {
      CHECK(++frames <= size_t(size) / 24 + 1);  // the smallest frame
      CHECK(bridge::media::read_sample(x->source(), x->container().tracks[0], *s, data));
      ok = decoder->queue(data, s->time_us, 0, out, &error);
      if (x->advance() != Extractor::Status::kOk) break;
    }
    decoded += ok;
    CHECK_EQ(ok, error.empty());
  }
  // Raw noise behind a good header, frames of a wrong size: the decoder's own bounds.
  for (int round = 0; round < 1500; ++round) {
    Bytes data(1 + random() % 1500);
    for (uint8_t& b : data) b = uint8_t(random());
    if (round % 4) data = Bytes{0xff, uint8_t(round % 8 < 4 ? 0xfb : 0xf3), uint8_t((1 + random() % 14) << 4 | (random() % 3) << 2), uint8_t(random())} + data;
    CodecConfig config;
    config.mime = "audio/mpeg";
    config.encoder_delay = int32_t(random());
    config.encoder_padding = int32_t(random() % 5000);
    auto decoder = Decoder::create(config, nullptr);
    std::deque<DecodedBuffer> out;
    std::string error;
    for (int i = 0; i < 3; ++i) decoder->queue(data, 0, i == 2 ? bridge::media::kFlagEndOfStream : 0, out, &error);
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  std::printf("  %d fichiers abîmés ouverts, %d décodés sans erreur, %lld ms\n", opened, decoded, static_cast<long long>(ms));
  CHECK(opened > 300);
  CHECK(decoded > 100);
  CHECK(ms < 30000);
}

// The sound of the files: as many samples as went in (FFmpeg's decoder gives the same numbers), and
// the sine itself where it was, once the delays are taken off.
TEST(media_mp3_decode) {
  struct Case {
    const char* file;
    size_t frames;
    int32_t rate, channels;
    double late;
  };
  // Without LAME's tag nothing takes its 576 samples of delay off.
  for (const Case& c : {Case{"sine440-info-id3.mp3", 22050, 44100, 2, 0}, Case{"sine440-mpeg2-16k.mp3", 8000, 16000, 1, 0},
                        Case{"sine440-vbr-xing.mp3", 22050, 44100, 1, 0}, Case{"sine440-cbr48.mp3", 24192, 44100, 1, 576}}) {
    auto x = open(read_file(c.file));
    CHECK(x != nullptr);
    CHECK(x->select_track(0));
    auto decoder = Decoder::create(config_of(x->container().tracks[0].format), nullptr);
    CHECK(decoder != nullptr);
    for (int turn = 0; turn < 2; ++turn) {  // again after a flush
      const Decoded d = play(*x, *decoder);
      CHECK(d.ok);
      CHECK(d.ended);
      CHECK_EQ(d.formats, turn == 0 ? 1 : 0);
      if (turn == 0) {
        CHECK_EQ(d.rate, c.rate);
        CHECK_EQ(d.channels, c.channels);
      }
      CHECK_EQ(d.pcm.size(), c.frames * size_t(c.channels));
      Decoded sound = d;
      sound.rate = c.rate;
      sound.channels = c.channels;
      if (std::string(c.file) != "sine440-vbr-xing.mp3") {
        for (int channel = 0; channel < c.channels; ++channel) {
          const Fit fit = fit_sine(sound, channel);
          const double period = c.rate / 440.0;
          if (turn == 0) std::printf("  %s, canal %d : amplitude %.0f, retard %.3f, reste %.4f\n", c.file, channel, fit.amplitude, fit.late, fit.residue);
          CHECK(std::fabs(std::remainder(fit.late - c.late, period)) < 0.1);
          CHECK(fit.residue < 0.02);
        }
      }
      // The first buffer starts at 0, the second 529 samples before a whole frame.
      const int64_t spf = c.rate == 16000 ? 576 : 1152;
      CHECK_EQ(d.times[0], int64_t(0));
      CHECK_EQ(d.times[1], (spf - 529) * 1000000 / c.rate);
      decoder->flush();
      x->seek_to(0, SeekMode::kClosestSync);
    }
  }
}

TEST(media_mp3_decoder_errors) {
  CodecConfig config;
  config.mime = "audio/mpeg";
  config.sample_rate = 44100;
  config.channels = 1;
  auto decoder = Decoder::create(config, nullptr);
  CHECK(decoder != nullptr);
  std::deque<DecodedBuffer> out;
  std::string error;
  CHECK(!decoder->queue(Bytes(400), 0, 0, out, &error));  // no frame
  CHECK(!error.empty());
  decoder = Decoder::create(config, nullptr);
  error.clear();
  // The end alone, before any sound; what follows it is ignored until a flush.
  CHECK(decoder->queue({}, 77, bridge::media::kFlagEndOfStream, out, &error));
  CHECK_EQ(out.size(), size_t(1));
  CHECK(out[0].eos && out[0].data.empty());
  CHECK_EQ(out[0].pts_us, int64_t(77));
  CHECK(decoder->queue(Bytes(400), 0, 0, out, &error));
  CHECK_EQ(out.size(), size_t(1));
  decoder->flush();
  CHECK(!decoder->queue(Bytes(400), 0, 0, out, &error));
}

// What MediaPlayer and SoundPool play (media_decoder.h): the extractor's track through the codec.
TEST(media_mp3_player) {
  bridge::media::DecodedAudio sound;
  std::string error;
  struct Case {
    const char* file;
    size_t frames;
    int64_t duration_us;  // the table's frames, or the size over the bit rate
  };
  for (const Case& c : {Case{"sine440-info-id3.mp3", 22050, 21 * 1152 * int64_t(1000000) / 44100}, Case{"sine440-vbr-xing.mp3", 22050, 21 * 1152 * int64_t(1000000) / 44100},
                        Case{"sine440-mpeg2-16k.mp3", 8000, 16 * 576 * int64_t(1000000) / 16000}, Case{"sine440-cbr48.mp3", 24192, 3291 * 8000 / 48}}) {
    CHECK(bridge::media::decode(read_file(c.file), sound, &error));
    CHECK_EQ(sound.mime, std::string("audio/mpeg"));
    CHECK_EQ(sound.frames(), c.frames);
    CHECK_EQ(sound.duration_us.value_or(-1), c.duration_us);
    auto x = open(read_file(c.file));
    CHECK(x->select_track(0));
    auto decoder = Decoder::create(config_of(x->container().tracks[0].format), nullptr);
    const Decoded d = play(*x, *decoder);
    CHECK_EQ(int32_t(sound.sample_rate), d.rate);
    CHECK_EQ(int32_t(sound.channels), d.channels);
    CHECK(sound.pcm == d.pcm);
  }
  // No silence is left at either end: the first and last periods are as loud as the others.
  CHECK(bridge::media::decode(read_file("sine440-info-id3.mp3"), sound, &error));
  for (size_t from : {size_t(0), size_t(22050 - 101)}) {
    int peak = 0;
    for (size_t i = from; i < from + 101; ++i) peak = std::max(peak, std::abs(int(sound.pcm[2 * i])));
    CHECK(peak > 2500);  // of 2751
  }

  // As before: bytes in front of the first frame or between two, a last frame cut.
  const Bytes cbr = read_file("sine440-cbr48.mp3");
  CHECK(bridge::media::decode(Bytes{0xff, 0xe0, 0, 0} + Bytes(500, 0x55) + cbr, sound, &error));
  CHECK_EQ(sound.frames(), size_t(24192));
  CHECK(bridge::media::decode(Bytes(cbr.begin(), cbr.begin() + kCbr[8]) + Bytes(500, 0x55) + Bytes(cbr.begin() + kCbr[8], cbr.end()), sound, &error));
  CHECK_EQ(sound.frames(), size_t(24192));
  CHECK(bridge::media::decode(Bytes(cbr.begin(), cbr.end() - 10), sound, &error));
  CHECK_EQ(sound.frames(), size_t(24192 - 1152));
  // MP3Extractor asks for four frames in a row, 128 KiB at most behind the tags.
  CHECK(bridge::media::decode(Bytes(cbr.begin(), cbr.begin() + kCbr[4]), sound, &error));
  CHECK_EQ(sound.frames(), size_t(4 * 1152));
  CHECK(!bridge::media::decode(Bytes(cbr.begin(), cbr.begin() + kCbr[3]), sound, &error));
  CHECK(!bridge::media::decode(Bytes{0xff, 0xe0, 0, 0} + Bytes(130 * 1024, 0x55) + cbr, sound, &error));
  // Not sound.
  for (const Bytes& bytes : {Bytes(), Bytes(3), Bytes(100000), Bytes(100000, 0xff), ascii("pas un son"), id3(3, Bytes(50))}) {
    error.clear();
    CHECK(!bridge::media::decode(bytes, sound, &error));
    CHECK(!error.empty());
  }
  // Damaged anywhere: some sound or an error, and an end.
  const auto start = std::chrono::steady_clock::now();
  std::mt19937 random(441);
  int played = 0;
  for (int round = 0; round < 1000; ++round) {
    Bytes file = read_file(round % 2 ? "sine440-info-id3.mp3" : "sine440-vbr-xing.mp3");
    for (int i = 0; i < 1 + round % 13; ++i) file[random() % file.size()] = uint8_t(random());
    const bool ok = bridge::media::decode(file, sound, &error);
    played += ok;
    if (ok) CHECK(sound.frames() <= (file.size() / 24 + 2) * 1152);
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  std::printf("  %d fichiers abîmés joués, %lld ms\n", played, static_cast<long long>(ms));
  CHECK(played > 800);
  CHECK(ms < 20000);
}
