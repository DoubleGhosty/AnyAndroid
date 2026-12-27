// Ogg and WAV for MediaExtractor and MediaCodec: OggExtractor (framework-bridge/media_ogg.h),
// WAVExtractor (media_wav.h), C2SoftVorbisDec (media_vorbis.h) and C2SoftRawDec, and the same by
// libmediandk. Nothing here needs Media Foundation.
//
// Samples (tests/e2e/data/media), made once with FFmpeg 9.0.2, libvorbis and libopus, half a second
// of a 440 Hz sine of amplitude 4096/32768 ($S is sine=frequency=440:sample_rate=44100:duration=0.5):
//   ffmpeg -f lavfi -i "$S" -ac 1 -c:a libvorbis -q:a 2 -page_duration 100000 -metadata title=Sinus
//          -metadata artist=ffmpeg -metadata ANDROID_LOOP=true -bitexact sine440-vorbis.ogg
//   ffmpeg -f lavfi -i "$S" -ac 2 -c:a libvorbis -q:a 0 -bitexact sine440-vorbis-stereo.ogg
//   ffmpeg -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=0.5" -ac 1 -c:a libopus
//          -b:a 32k -page_duration 100000 -bitexact sine440-opus.opus
// and a quarter of a second of it at 8 kHz, for ENCODING in u8, s16le, s24le, s32le and f32le (FFmpeg
// writes those of 24 and 32 bits as WAVE_FORMAT_EXTENSIBLE):
//   ffmpeg -f lavfi -i "sine=frequency=440:sample_rate=8000:duration=0.25" -ac 1 -c:a pcm_ENCODING
//          -bitexact sine440-ENCODING.wav                          (its name without "le")
// The packets' sizes and positions are ffprobe's (-show_entries packet=pts,size); the pages' granules
// are read from their bytes, and where a seek leads was worked out from them by AOSP's formulas,
// apart from this code. The pages are taken apart and put together again by the test itself.
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"
#include "framework-bridge/media_vorbis.h"
#include "framework-bridge/media_wav.h"
#include "test.h"
#include "vfs/vfs.h"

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
Bytes buffer(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v ? v->bytes : Bytes();
}

Bytes operator+(Bytes a, const Bytes& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
Bytes ascii(const std::string& s) { return Bytes(s.begin(), s.end()); }
Bytes le(uint64_t v, int bytes) {
  Bytes b;
  for (int i = 0; i < bytes; ++i) b.push_back(uint8_t(v >> (8 * i)));
  return b;
}

struct Got {
  int64_t time_us = -1;
  Bytes bytes;
};
std::optional<Got> current(Extractor& x) {
  const Sample* s = nullptr;
  if (x.current(nullptr, &s) != Extractor::Status::kOk) return std::nullopt;
  Got g;
  g.time_us = s->time_us;
  CHECK(s->sync);
  CHECK(bridge::media::read_sample(x.source(), x.container().tracks[0], *s, g.bytes));
  CHECK_EQ(g.bytes.size(), size_t(s->size));
  return g;
}
int64_t time_now(Extractor& x) {
  const auto g = current(x);
  return g ? g->time_us : -1;
}
std::vector<Got> drain(Extractor& x) {
  std::vector<Got> out;
  while (auto g = current(x)) {
    out.push_back(std::move(*g));
    if (x.advance() != Extractor::Status::kOk) break;
  }
  return out;
}
// Where a seek leads, the same in the three modes: OggSource and WAVSource look at none of them.
int64_t seek(Extractor& x, int64_t time_us) {
  int64_t first = 0;
  for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
    x.seek_to(time_us, mode);
    const int64_t t = time_now(x);
    if (mode == SeekMode::kPreviousSync) first = t;
    CHECK_EQ(t, first);
  }
  return first;
}

// --- Ogg's pages ----------------------------------------------------------------------------------

struct Page {
  uint8_t flags = 0;
  uint64_t granule = 0;
  uint32_t number = 0;
  Bytes laces, body;
};
Bytes bytes_of(const Page& p, uint32_t checksum = 0) {
  return ascii("OggS") + Bytes{0, p.flags} + le(p.granule, 8) + le(1, 4) + le(p.number, 4) + le(checksum, 4) + Bytes{uint8_t(p.laces.size())} +
         p.laces + p.body;
}
std::vector<Page> pages_of(const Bytes& f) {
  std::vector<Page> out;
  for (size_t at = 0; at < f.size();) {
    Page p;
    p.flags = f[at + 5];
    for (int i = 7; i >= 0; --i) p.granule = p.granule << 8 | f[at + 6 + size_t(i)];
    p.number = uint32_t(out.size());
    const auto laces = f.begin() + long(at + 27);
    p.laces.assign(laces, laces + f[at + 26]);
    size_t size = 0;
    for (uint8_t l : p.laces) size += l;
    p.body.assign(laces + f[at + 26], laces + f[at + 26] + long(size));
    at += 27 + p.laces.size() + size;
    out.push_back(std::move(p));
  }
  return out;
}
Bytes join(const std::vector<Page>& pages) {
  Bytes f;
  for (const Page& p : pages) f = std::move(f) + bytes_of(p);
  return f;
}
std::vector<Bytes> packets_of(const std::vector<Page>& pages) {
  std::vector<Bytes> out(1);
  for (const Page& p : pages) {
    size_t at = 0;
    for (uint8_t l : p.laces) {
      out.back().insert(out.back().end(), p.body.begin() + long(at), p.body.begin() + long(at + l));
      at += l;
      if (l < 255) out.emplace_back();
    }
  }
  out.pop_back();
  return out;
}
Page page_with(uint8_t flags, uint64_t granule, uint32_t number, const std::vector<Bytes>& packets) {
  Page p;
  p.flags = flags;
  p.granule = granule;
  p.number = number;
  for (const Bytes& packet : packets) {
    for (size_t left = packet.size();; left -= 255) {
      p.laces.push_back(uint8_t(std::min<size_t>(left, 255)));
      if (left < 255) break;
    }
    p.body = std::move(p.body) + packet;
  }
  return p;
}
// The same packets, `segments` to a page: most of the long ones span several. A page where no packet
// ends has the granule -1, the others that of the page of `pages` the packet came from.
std::vector<Page> paged_again(const std::vector<Page>& pages, size_t segments) {
  std::vector<Page> out;
  Page p;
  bool open = false, ends = false;
  const auto close = [&] {
    if (!ends) p.granule = UINT64_MAX;
    p.number = uint32_t(out.size());
    out.push_back(std::move(p));
    p = Page{};
    p.flags = open ? 1 : 0;
    ends = false;
  };
  for (const Page& from : pages) {
    size_t at = 0;
    for (uint8_t l : from.laces) {
      p.laces.push_back(l);
      p.body.insert(p.body.end(), from.body.begin() + long(at), from.body.begin() + long(at + l));
      at += l;
      open = l == 255;
      if (!open) ends = true, p.granule = from.granule;
      if (p.laces.size() == segments) close();
    }
    // The headers have their own pages, and the sound begins on a new one.
    if (from.granule == 0 && !p.laces.empty()) close();
  }
  if (!p.laces.empty()) close();
  out.front().flags = 2;
  out.back().flags |= 4;
  return out;
}

// ffprobe's: the sizes of the packets of sound, and their times in samples (a first packet gives none,
// it is before zero).
constexpr int kVorbisSizes[] = {30, 57, 37, 35, 35, 35, 35, 34, 34, 37, 37, 34, 35, 36, 39, 34, 34, 35, 34, 37, 34, 37, 117};
constexpr int kVorbisTimes[] = {0,    0,    576,   1600,  2624,  3648,  4672,  5696,  6720,  7744,  8768, 9792,
                                10816, 11840, 12864, 13888, 14912, 15936, 16960, 17984, 19008, 20032, 21056};
constexpr int kStereoSizes[] = {31, 70, 49, 51, 48, 50, 49, 52, 50, 50, 52, 49, 50, 48, 52, 50, 50, 52, 49, 51, 48, 51, 81};
constexpr int kOpusSizes[] = {115, 73, 73, 75, 81, 74, 77, 74, 72, 74, 75, 76, 73, 74, 74, 74, 70, 114, 97, 94, 95, 95, 94, 95, 95, 157};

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
  if (f.find("pcm-encoding")) c.pcm_encoding = int32_t(number(f, "pcm-encoding"));
  c.csd0 = buffer(f, "csd-0");
  c.csd1 = buffer(f, "csd-1");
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
  // Away from both ends.
  const int edge = 600, frames = int(d.pcm.size()) / d.channels;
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


int64_t us(int64_t samples, int64_t rate) { return samples * 1000000 / rate; }

}  // namespace

TEST(media_ogg_vorbis) {
  const Bytes file = read_file("sine440-vorbis.ogg");
  auto x = open(file);
  CHECK(x != nullptr);
  CHECK_EQ(x->container().extractor, std::string("OggExtractor"));
  CHECK_EQ(text(x->container().format, "mime"), std::string("audio/ogg"));
  CHECK_EQ(x->container().format.entries().size(), size_t(1));  // getFileFormat: no comments
  const Format& m = x->container().metadata;
  CHECK_EQ(text(m, "title"), std::string("Sinus"));
  CHECK_EQ(text(m, "artist"), std::string("ffmpeg"));
  CHECK_EQ(number(m, "loop"), int64_t(1));
  CHECK_EQ(x->container().tracks.size(), size_t(1));
  CHECK(x->container().tracks[0].format_valid);
  const Format& f = x->container().tracks[0].format;
  const auto packets = packets_of(pages_of(file));
  CHECK_EQ(packets.size(), size_t(3 + 23));
  CHECK_EQ(text(f, "mime"), std::string("audio/vorbis"));
  CHECK_EQ(number(f, "sample-rate"), int64_t(44100));
  CHECK_EQ(number(f, "channel-count"), int64_t(1));
  CHECK_EQ(number(f, "channel-mask"), int64_t(1));
  CHECK_EQ(number(f, "bitrate"), int64_t(70000));  // ffprobe: 70000
  CHECK_EQ(number(f, "durationUs"), int64_t(500000));
  CHECK_EQ(buffer(f, "csd-0"), packets[0]);
  CHECK_EQ(buffer(f, "csd-1"), packets[2]);
  CHECK_EQ(buffer(f, "csd-0").size(), size_t(30));
  CHECK_EQ(buffer(f, "csd-1").size(), size_t(3077));
  CHECK_EQ(f.entries().size(), size_t(8));

  CHECK(x->select_track(0));
  const auto got = drain(*x);
  CHECK_EQ(got.size(), std::size(kVorbisSizes));
  for (size_t i = 0; i < got.size(); ++i) {
    CHECK_EQ(got[i].bytes.size(), size_t(kVorbisSizes[i] + 4));
    CHECK_EQ(got[i].time_us, us(kVorbisTimes[i], 44100));
    // The samples of the page behind its first packet, -1 behind the others.
    const int64_t valid = i == 0 ? 4672 : i == 6 || i == 11 || i == 16 ? 5120 : i == 21 ? 22050 - 20032 : -1;
    CHECK_EQ(got[i].bytes, packets[i + 3] + le(uint64_t(valid), 4));
  }
  CHECK(!current(*x));

  // The pages end at 105941, 222040, 338140, 454240 and 500000 µs: a seek takes the first one that
  // does not end before, and starts where it starts.
  CHECK_EQ(seek(*x, 0), int64_t(0));
  CHECK_EQ(seek(*x, 105941), int64_t(0));
  CHECK_EQ(seek(*x, 105942), us(4672, 44100));
  CHECK_EQ(seek(*x, 222040), us(4672, 44100));
  CHECK_EQ(seek(*x, 250000), us(9792, 44100));
  const auto rest = drain(*x);
  CHECK_EQ(rest.size(), size_t(23 - 11));
  CHECK_EQ(rest[0].bytes, got[11].bytes);
  CHECK_EQ(rest[1].time_us, rest[0].time_us);  // the first packet after a seek gives no sound
  CHECK_EQ(rest[2].time_us, us(9792 + 1024, 44100));
  CHECK_EQ(seek(*x, 5000000), us(20032, 44100));
  CHECK_EQ(seek(*x, INT64_MAX), us(20032, 44100));
  // The track selected again goes on where the file stands.
  CHECK(x->unselect_track(0));
  CHECK(x->select_track(0));
  CHECK_EQ(current(*x)->bytes, got[22].bytes);

  x = open(read_file("sine440-vorbis-stereo.ogg"));
  CHECK(x != nullptr);
  const Format& g = x->container().tracks[0].format;
  CHECK_EQ(number(g, "channel-count"), int64_t(2));
  CHECK_EQ(number(g, "channel-mask"), int64_t(3));
  CHECK_EQ(number(g, "bitrate"), int64_t(64000));
  CHECK_EQ(number(g, "durationUs"), int64_t(500000));
  CHECK_EQ(x->container().metadata.entries().size(), size_t(1));
  CHECK(x->select_track(0));
  const auto stereo = drain(*x);
  CHECK_EQ(stereo.size(), std::size(kStereoSizes));
  for (size_t i = 0; i < stereo.size(); ++i) {
    CHECK_EQ(stereo[i].bytes.size(), size_t(kStereoSizes[i] + 4));
    CHECK_EQ(stereo[i].time_us, us(i < 2 ? 0 : 576 + 1024 * (int64_t(i) - 2), 44100));
  }
}

TEST(media_ogg_opus) {
  const Bytes file = read_file("sine440-opus.opus");
  auto x = open(file);
  CHECK(x != nullptr);
  CHECK_EQ(text(x->container().format, "mime"), std::string("audio/ogg"));
  const Format& f = x->container().tracks[0].format;
  const auto packets = packets_of(pages_of(file));
  CHECK_EQ(text(f, "mime"), std::string("audio/opus"));
  CHECK_EQ(number(f, "sample-rate"), int64_t(48000));
  CHECK_EQ(number(f, "channel-count"), int64_t(1));
  CHECK_EQ(number(f, "channel-mask"), int64_t(1));
  CHECK_EQ(number(f, "durationUs"), int64_t(500000));
  CHECK_EQ(buffer(f, "csd-0"), packets[0]);
  CHECK_EQ(buffer(f, "csd-1"), le(6500000, 8));   // 312 samples (ffprobe's initial_padding), in ns
  CHECK_EQ(buffer(f, "csd-2"), le(80000000, 8));  // 80 ms
  CHECK(f.find("bitrate") == nullptr);

  CHECK(x->select_track(0));
  const auto got = drain(*x);
  CHECK_EQ(got.size(), std::size(kOpusSizes));
  for (size_t i = 0; i < got.size(); ++i) {
    CHECK_EQ(got[i].bytes.size(), size_t(kOpusSizes[i]));  // nothing behind an Opus packet
    CHECK_EQ(got[i].bytes, packets[i + 2]);
    CHECK_EQ(got[i].time_us, us(std::max<int64_t>(0, 960 * int64_t(i) - 312), 48000));
  }
  // The pages end at 93500, 193500... 493500 and 500000 µs; a seek starts 80 ms early.
  CHECK_EQ(seek(*x, 0), int64_t(0));
  CHECK_EQ(seek(*x, 100000), int64_t(0));
  CHECK_EQ(seek(*x, 250000), int64_t(93500));
  CHECK(x->advance() == Extractor::Status::kOk);
  CHECK_EQ(time_now(*x), int64_t(113500));
  CHECK_EQ(seek(*x, 5000000), int64_t(493500));

  // A stream cut out of a longer one: its first page ends 4800 samples after 100000, what comes
  // before is taken off the first page alone.
  auto pages = pages_of(file);
  for (size_t i = 2; i < pages.size(); ++i) pages[i].granule += 100000;
  x = open(join(pages));
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  CHECK_EQ(time_now(*x), us(100000 - 312, 48000));
  // Every packet comes, once.
  CHECK_EQ(drain(*x).size(), std::size(kOpusSizes));

  // Durations by the first byte: CELT 2.5 ms, SILK 60 ms, hybrid 20 ms, two frames, three frames.
  std::vector<Bytes> sound = {{16 << 3, 0}, {3 << 3, 0}, {13 << 3, 0}, {19 << 3 | 1, 0}, {17 << 3 | 3, 3, 3}, {31 << 3, 0}};
  x = open(bytes_of(page_with(2, 0, 0, {packets[0]})) + bytes_of(page_with(0, 0, 1, {packets[1]})) + bytes_of(page_with(4, 7200, 2, sound)));
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  const int64_t at[] = {0, 120, 3000, 3960, 5880, 6600};
  const auto timed = drain(*x);
  CHECK_EQ(timed.size(), std::size(at));
  for (size_t i = 0; i < timed.size(); ++i) {
    // 7560 samples in a page that ends at 7200: the page's own, 7200, give the start.
    CHECK_EQ(timed[i].time_us, us(std::max<int64_t>(0, at[i] - 312), 48000));
  }
}

// Packets on several pages, pages that lie, pages that are missing.
TEST(media_ogg_pages) {
  const Bytes file = read_file("sine440-vorbis.ogg");
  const auto pages = pages_of(file);
  CHECK_EQ(join(pages).size(), file.size());
  auto x = open(file);
  CHECK(x->select_track(0));
  const auto whole = drain(*x);

  // Checksums are not looked at (here all zero), nor are serial numbers.
  x = open(join(pages));
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  auto got = drain(*x);
  CHECK_EQ(got.size(), whole.size());
  for (size_t i = 0; i < got.size(); ++i) CHECK_EQ(got[i].bytes, whole[i].bytes);

  // One, two, three segments to a page: the setup header alone is on thirteen pages of one.
  const auto packets = packets_of(pages);
  for (size_t segments : {size_t(1), size_t(2), size_t(3), size_t(255)}) {
    x = open(join(paged_again(pages, segments)));
    CHECK(x != nullptr);
    CHECK_EQ(buffer(x->container().tracks[0].format, "csd-1"), packets[2]);
    CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), int64_t(500000));
    CHECK(x->select_track(0));
    got = drain(*x);
    CHECK_EQ(got.size(), whole.size());
    for (size_t i = 0; i < got.size(); ++i) CHECK_EQ(Bytes(got[i].bytes.begin(), got[i].bytes.end() - 4), packets[i + 3]);
  }

  // A packet of sound over three pages, then the rest.
  const Bytes large(600, 0x55 & 0xfe);
  Page first = page_with(0, UINT64_MAX, 2, {}), second = first, third = page_with(5, 22050, 4, {});
  first.laces = {255}, first.body = Bytes(large.begin(), large.begin() + 255);
  second.flags = 1, second.laces = {255}, second.body = Bytes(large.begin() + 255, large.begin() + 510);
  third.laces = {90, 30}, third.body = Bytes(large.begin() + 510, large.end()) + packets[3];
  const Bytes headers = bytes_of(pages[0]) + bytes_of(pages[1]);
  x = open(headers + bytes_of(first) + bytes_of(second) + bytes_of(third));
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  got = drain(*x);
  CHECK_EQ(got.size(), size_t(2));
  CHECK_EQ(Bytes(got[0].bytes.begin(), got[0].bytes.end() - 4), large);
  // The second page is lost: the packet is stuck together without it.
  x = open(headers + bytes_of(first) + bytes_of(third));
  CHECK(x->select_track(0));
  got = drain(*x);
  CHECK_EQ(got.size(), size_t(2));
  CHECK_EQ(got[0].bytes.size(), size_t(255 + 90 + 4));
  // The pages behind the first are lost and the next one starts a packet: what there is has no time,
  // an error (ERROR_MALFORMED), until a seek.
  x = open(headers + bytes_of(first) + bytes_of(page_with(4, 22050, 9, {packets[3], packets[4]})));
  CHECK(x->select_track(0));
  const Sample* s = nullptr;
  CHECK(x->current(nullptr, &s) == Extractor::Status::kError);
  CHECK(x->current(nullptr, &s) == Extractor::Status::kError);
  x->seek_to(100000000, SeekMode::kClosestSync);
  CHECK(x->current(nullptr, &s) == Extractor::Status::kOk);

  // A page missing between two packets: nobody notices but the times.
  auto holed = pages;
  holed.erase(holed.begin() + 3);
  x = open(join(holed));
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), whole.size() - 5);

  // The end: without its flag, the file's; with it, what follows is not read.
  auto endless = pages;
  endless.back().flags = 0;
  x = open(join(endless));
  CHECK(x != nullptr);
  CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), int64_t(500000));
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), whole.size());
  // Without it and with other bytes behind, no last page is found: no table, and the bit rate gives
  // the duration and the place of a seek (400 ms: 3500 bytes in, the page at 3539).
  x = open(join(endless) + Bytes(100, 'O'));
  CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), int64_t((file.size() + 100) * 8000000 / 70000));
  CHECK(x->select_track(0));
  CHECK_EQ(seek(*x, 250000), int64_t(0));
  CHECK_EQ(seek(*x, 400000), us(4672, 44100));
  CHECK_EQ(seek(*x, 5000000), int64_t(-1));
  x = open(file + Bytes(5000, 'O'));
  CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), int64_t(500000));
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), whole.size());
  // Bytes before the first page after the sound's headers, a seek finds the page.
  x = open(headers + Bytes(3000, 'O') + bytes_of(pages[2]));
  CHECK(x->select_track(0));
  CHECK(x->current(nullptr, &s) == Extractor::Status::kError);
  x->seek_to(0, SeekMode::kPreviousSync);
  CHECK(x->current(nullptr, &s) == Extractor::Status::kOk);

  // Cut in the last page, whose laces promise more: its packets until there, then an error.
  x = open(Bytes(file.begin(), file.end() - 10));
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), whole.size() - 1);
  CHECK(x->current(nullptr, &s) == Extractor::Status::kError);
  // Cut in the headers, or without sound.
  for (size_t size : {size_t(20), size_t(58), size_t(200), size_t(3270)}) {
    x = open(Bytes(file.begin(), file.begin() + long(size)));
    CHECK(x != nullptr);
    CHECK_EQ(x->track_count(), size_t(0));
    CHECK(x->container().format.find("mime") == nullptr);
  }
  x = open(headers);
  CHECK_EQ(x->track_count(), size_t(1));
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), size_t(0));
  CHECK(open(ascii("Ogg")) == nullptr);
  // Neither Vorbis nor Opus (here FLAC's first packet): OggExtractor stands, without a track.
  x = open(bytes_of(page_with(2, 0, 0, {Bytes{0x7f} + ascii("FLAC") + Bytes(46)})));
  CHECK(x != nullptr);
  CHECK_EQ(x->track_count(), size_t(0));
}

// 600 pages: the table keeps 512 of them, evenly.
TEST(media_ogg_table) {
  const auto pages = pages_of(read_file("sine440-vorbis.ogg"));
  const auto packets = packets_of(pages);
  Bytes file = bytes_of(pages[0]) + bytes_of(pages[1]);
  for (uint32_t i = 0; i < 600; ++i) file = std::move(file) + bytes_of(page_with(i == 599 ? 4 : 0, 44100 * uint64_t(i + 1), i + 2, {packets[3]}));
  auto x = open(file);
  CHECK(x != nullptr);
  CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), int64_t(600000000));
  CHECK(x->select_track(0));
  // Of n pages, the i-th goes when the sum of i times 88 wraps past 600: the 7th is the first. The
  // page that ends at 7 s is not in the table, the next one is.
  CHECK_EQ(seek(*x, 6000000), int64_t(5000000));
  CHECK_EQ(seek(*x, 7000000), int64_t(7000000));
  CHECK_EQ(seek(*x, 8000000), int64_t(7000000));
}

TEST(media_ogg_comments) {
  const auto parse_vorbis_comments = [](const Bytes& body, bool framing, std::vector<std::string>& found) {
    found.clear();
    return bridge::media::parse_vorbis_comments(body, framing, [&](const std::string& c) { found.push_back(c); });
  };
  const auto block = [](const std::vector<std::string>& comments) {
    Bytes b = le(3, 4) + ascii("moi") + le(comments.size(), 4);
    for (const std::string& c : comments) b = std::move(b) + le(c.size(), 4) + ascii(c);
    return b;
  };
  std::vector<std::string> out;
  const Bytes good = block({"TITLE=un", "", "x"});
  CHECK(parse_vorbis_comments(good, false, out));
  CHECK_EQ(out.size(), size_t(3));
  CHECK(!parse_vorbis_comments(good, true, out));  // no framing bit
  CHECK(!parse_vorbis_comments(good + Bytes{2}, true, out));
  CHECK(parse_vorbis_comments(good + Bytes{1}, true, out));
  for (size_t n = 0; n < good.size(); ++n) CHECK(!parse_vorbis_comments(Bytes(good.begin(), good.begin() + long(n)), false, out));
  // Sizes that lie: the vendor's, the number of comments, a comment's.
  for (uint32_t size : {100u, 0x7fffffffu, 0x80000000u, 0xffffffffu}) {
    CHECK(!parse_vorbis_comments(le(size, 4) + Bytes(20, 1), true, out));
    CHECK(!parse_vorbis_comments(le(0, 4) + le(size, 4) + Bytes(20, 1), true, out));
    CHECK(!parse_vorbis_comments(le(0, 4) + le(1, 4) + le(size, 4) + Bytes(20, 1), true, out));
  }

  Format m;
  const std::string zero("GENRE=a\0b", 9);
  for (const std::string& c : {std::string("title=Été"), std::string("Album Artist=B"), std::string("ALBUM=C"), std::string("TRACKNUMBER=4/9"),
                               std::string("ANDROID_LOOP=false"), std::string("ANDROID_HAPTIC=1"), std::string("UNKNOWN=1"), std::string("ARTIST"),
                               zero, std::string("DATE=")}) {
    bridge::media::add_vorbis_comment(m, c);
  }
  CHECK_EQ(text(m, "title"), std::string("Été"));
  CHECK_EQ(text(m, "albumartist"), std::string("B"));
  CHECK_EQ(text(m, "album"), std::string("C"));
  CHECK_EQ(text(m, "cdtracknum"), std::string("4/9"));
  CHECK_EQ(text(m, "genre"), std::string("a"));
  CHECK_EQ(text(m, "date"), std::string(""));
  CHECK_EQ(number(m, "haptic-channel-count"), int64_t(1));
  CHECK(m.find("loop") == nullptr);
  CHECK(m.find("artist") == nullptr);
  CHECK_EQ(m.entries().size(), size_t(7));
  // A FLAC picture block, type 3 (front cover), "image/png", no description, five bytes: base64 by
  // Python. Then the same as a back cover, and with a size that lies.
  const std::string picture = "METADATA_BLOCK_PICTURE=";
  bridge::media::add_vorbis_comment(m, picture + "AAAAAwAAAAlpbWFnZS9wbmcAAAAAAAAAAQAAAAEAAAAYAAAAAAAAAAVoZWxsbw==");
  CHECK_EQ(buffer(m, "albumart"), ascii("hello"));
  Format none;
  for (const char* bad : {"AAAABAAAAAlpbWFnZS9wbmcAAAAAAAAAAQAAAAEAAAAYAAAAAAAAAAVoZWxsbw==",
                          "AAAAAwAAAAlpbWFnZS9wbmcAAAAAAAAAAQAAAAEAAAAYAAAAAAAAAAZoZWxsbw==",
                          "AAAAA/////9pbWFnZS9wbmcAAAAAAAAAAQAAAAEAAAAYAAAAAAAAAAVoZWxsbw==", "AAAA", "A", "====", "!!!!", ""}) {
    bridge::media::add_vorbis_comment(none, picture + bad);
  }
  CHECK(none.entries().empty());

  // In a file: the haptic channel leaves the mask of the others, or no mask at all.
  const auto pages = pages_of(read_file("sine440-vorbis-stereo.ogg"));
  const auto packets = packets_of(pages);
  const auto with_haptic = [&](const char* count) {
    const Bytes comments = Bytes{3} + ascii("vorbis") + block({std::string("ANDROID_HAPTIC=") + count}) + Bytes{1};
    return open(bytes_of(pages[0]) + bytes_of(page_with(0, 0, 1, {comments, packets[2]})) + bytes_of(pages[2]));
  };
  auto x = with_haptic("1");
  CHECK(x != nullptr);
  CHECK_EQ(number(x->container().tracks[0].format, "channel-mask"), int64_t(0x20000001));
  CHECK_EQ(number(x->container().tracks[0].format, "haptic-channel-count"), int64_t(1));
  x = with_haptic("2");  // no channel left for the sound
  CHECK(x->container().tracks[0].format.find("channel-mask") == nullptr);
  CHECK_EQ(number(with_haptic("0")->container().tracks[0].format, "channel-mask"), int64_t(3));
}

// Headers that lie.
TEST(media_ogg_headers) {
  const auto pages = pages_of(read_file("sine440-vorbis.ogg"));
  const auto packets = packets_of(pages);
  const auto file = [&](const Bytes& info, const Bytes& books) {
    return open(bytes_of(page_with(2, 0, 0, {info})) + bytes_of(page_with(0, 0, 1, {packets[1], books})) + bytes_of(pages[2]));
  };
  const auto patched = [](Bytes b, size_t at, const Bytes& with) {
    std::copy(with.begin(), with.end(), b.begin() + long(at));
    return b;
  };
  CHECK_EQ(file(packets[0], packets[2])->track_count(), size_t(1));
  // Version, no channel, no rate, block sizes, framing.
  CHECK_EQ(file(patched(packets[0], 7, le(1, 4)), packets[2])->track_count(), size_t(0));
  CHECK_EQ(file(patched(packets[0], 11, {0}), packets[2])->track_count(), size_t(0));
  CHECK_EQ(file(patched(packets[0], 12, le(0, 4)), packets[2])->track_count(), size_t(0));
  CHECK_EQ(file(patched(packets[0], 28, {0x11}), packets[2])->track_count(), size_t(0));
  CHECK_EQ(file(patched(packets[0], 29, {0}), packets[2])->track_count(), size_t(0));
  // No nominal rate: none in the format; the limits' middle then guesses the length.
  auto x = file(patched(packets[0], 16, le(80000, 4) + le(0, 4) + le(40000, 4)), packets[2]);
  CHECK_EQ(x->track_count(), size_t(1));
  CHECK(x->container().tracks[0].format.find("bitrate") == nullptr);
  // -1 says "not set" to libvorbis; Android takes it for 4294967295.
  x = file(patched(packets[0], 16, Bytes(12, 0xff)), packets[2]);
  CHECK_EQ(x->track_count(), size_t(1));
  CHECK(x->container().tracks[0].format.find("bitrate") == nullptr);

  // Codebooks of eight million entries in ten bytes each, ordered, of one length: 256 of them would
  // take sixteen gigabytes.
  Bytes books = Bytes{5} + ascii("vorbis") + Bytes{0xff};
  std::vector<bool> bits;
  const auto put = [&](uint32_t v, int n) {
    for (int i = 0; i < n; ++i) bits.push_back(v >> i & 1);
  };
  for (int i = 0; i < 256; ++i) put(0x564342, 24), put(1, 16), put(1 << 22, 24), put(1, 1), put(21, 5), put(1 << 22, 23), put(0, 4);
  for (size_t i = 0; i < bits.size(); i += 8) {
    uint8_t b = 0;
    for (size_t k = 0; k < 8 && i + k < bits.size(); ++k) b = uint8_t(b | int(bits[i + k]) << k);
    books.push_back(b);
  }
  const auto start = std::chrono::steady_clock::now();
  CHECK_EQ(file(packets[0], books)->track_count(), size_t(0));
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
}

// Bytes at random, and the samples with bytes changed at random: everything ends, soon.
TEST(media_ogg_hostile) {
  const auto start = std::chrono::steady_clock::now();
  std::mt19937 random(440);
  Bytes noise(1 << 20);
  for (uint8_t& b : noise) b = uint8_t(random());
  std::copy_n("OggS", 4, noise.begin());
  CHECK_EQ(open(noise)->track_count(), size_t(0));
  Bytes zeros(1 << 20);
  std::copy_n("OggS", 4, zeros.begin());
  CHECK_EQ(open(zeros)->track_count(), size_t(0));
  // Pages without a segment, then packets that never end.
  const auto pages = pages_of(read_file("sine440-vorbis.ogg"));
  const Bytes headers = bytes_of(pages[0]) + bytes_of(pages[1]);
  Bytes many = headers;
  for (int i = 0; i < 40000; ++i) many = std::move(many) + bytes_of(Page{});
  auto x = open(many);
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), size_t(0));
  many = headers;
  for (int i = 0; i < 70000; ++i) many = std::move(many) + bytes_of(Page{1, 0, 0, {255}, Bytes(255)});
  x = open(many);
  CHECK(x->select_track(0));
  const Sample* s = nullptr;
  CHECK(x->current(nullptr, &s) == Extractor::Status::kError);  // past 16 MiB

  const Bytes opus = read_file("sine440-opus.opus");
  // An Opus granule out of all proportion: AOSP starts over for ever.
  auto far = pages_of(opus);
  for (Page& p : far) p.granule = p.granule ? UINT64_MAX - 5 : 0;
  x = open(join(far));
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), std::size(kOpusSizes));

  const Bytes files[] = {join(pages), read_file("sine440-vorbis-stereo.ogg"), opus, join(paged_again(pages, 2))};
  int opened = 0;
  size_t samples = 0;
  for (int round = 0; round < 2000; ++round) {
    Bytes file = files[size_t(round) % std::size(files)];
    const size_t from = round % 3 == 0 ? 0 : file.size() / 3 * 2, span = file.size() - from;  // the headers too, or the sound
    for (int i = 0; i < 1 + round % 13; ++i) file[from + random() % span] = uint8_t(round % 5 ? random() : 0xff);
    if (round % 7 == 0) file.resize(random() % file.size());
    const size_t size = file.size();
    x = open(std::move(file));
    if (!x || x->track_count() == 0) continue;
    opened++;
    CHECK(x->select_track(0));
    for (int64_t time : {int64_t(0), int64_t(123456), int64_t(random()), INT64_MAX}) {
      x->seek_to(time, SeekMode::kClosestSync);
      current(*x);
    }
    x->seek_to(0, SeekMode::kClosestSync);
    const auto got = drain(*x);
    size_t total = 0;
    for (const Got& g : got) total += g.bytes.size();
    CHECK(total <= size + 4 * got.size());
    samples += got.size();
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  std::printf("  %d fichiers abîmés ouverts, %zu échantillons, %lld ms\n", opened, samples, static_cast<long long>(ms));
  CHECK(opened > 500);
  CHECK(ms < 30000);
}

// c2.android.vorbis.decoder: as many samples as went in (FFmpeg's decoder gives the same numbers), and
// the sine itself where it was.
TEST(media_vorbis_decode) {
  struct Case {
    const char* file;
    int32_t channels;
    double amplitude;
  };
  for (const Case& c : {Case{"sine440-vorbis.ogg", 1, 4096}, Case{"sine440-vorbis-stereo.ogg", 2, 4096 * 0.70711}}) {
    auto x = open(read_file(c.file));
    CHECK(x->select_track(0));
    auto decoder = Decoder::create(config_of(x->container().tracks[0].format), nullptr);
    CHECK(decoder != nullptr);
    CHECK_EQ(decoder->initial_format().channels, c.channels);
    for (int turn = 0; turn < 2; ++turn) {  // again after a flush
      Decoded d = play(*x, *decoder);
      CHECK(d.ok);
      CHECK(d.ended);
      CHECK_EQ(d.formats, turn == 0 ? 1 : 0);
      CHECK_EQ(d.pcm.size(), size_t(22050 * c.channels));
      CHECK_EQ(d.buffers, 22 + 1);  // nothing comes of the first packet; the end is empty
      CHECK_EQ(d.empty, 1);
      CHECK_EQ(d.times[1], us(576, 44100));
      if (turn == 0) {
        CHECK_EQ(d.rate, 44100);
        CHECK_EQ(d.channels, c.channels);
      }
      d.rate = 44100, d.channels = c.channels;
      for (int channel = 0; channel < c.channels; ++channel) {
        const Fit fit = fit_sine(d, channel);
        if (turn == 0) std::printf("  %s, canal %d : amplitude %.0f, retard %.3f, reste %.4f\n", c.file, channel, fit.amplitude, fit.late, fit.residue);
        CHECK(std::fabs(fit.amplitude / c.amplitude - 1) < 0.02);
        CHECK(std::fabs(fit.late) < 0.1);
        CHECK(fit.residue < 0.02);
      }
      decoder->flush();
      x->seek_to(0, SeekMode::kClosestSync);
    }
    if (c.channels == 2) continue;
    // From 250 ms: the page of the 9792th sample, to the end. Its first packet (1024 samples) only
    // laps over the second, which has the same time, as there.
    x->seek_to(250000, SeekMode::kClosestSync);
    Decoded d = play(*x, *decoder);
    CHECK_EQ(d.pcm.size(), size_t(22050 - 9792 - 1024));
    CHECK_EQ(d.times[0], us(9792, 44100));
    d.rate = 44100, d.channels = 1;
    CHECK(std::fabs(std::remainder(fit_sine(d, 0).late + 9792 + 1024, 44100 / 440.0)) < 0.1);
  }
}

TEST(media_vorbis_decoder_errors) {
  auto x = open(read_file("sine440-vorbis.ogg"));
  CHECK(x->select_track(0));
  const Format& f = x->container().tracks[0].format;
  const Bytes info = buffer(f, "csd-0"), books = buffer(f, "csd-1");
  const auto sound = drain(*x);
  CodecConfig bare;
  bare.mime = "audio/vorbis";
  std::deque<DecodedBuffer> out;
  std::string error;
  // The headers in buffers rather than in the format; the format is theirs.
  auto decoder = Decoder::create(bare, nullptr);
  CHECK_EQ(decoder->initial_format().sample_rate, 48000);
  CHECK_EQ(decoder->initial_format().channels, 1);
  CHECK(decoder->queue(info, 0, bridge::media::kFlagCodecConfig, out, &error));
  CHECK(decoder->queue(books, 0, bridge::media::kFlagCodecConfig, out, &error));
  CHECK(decoder->queue(sound[0].bytes, 0, 0, out, &error));
  CHECK(out.empty());
  CHECK(decoder->queue(sound[1].bytes, 7, 0, out, &error));
  CHECK_EQ(out.size(), size_t(2));
  CHECK(out[0].format_change);
  CHECK_EQ(out[0].format.sample_rate, 44100);
  CHECK_EQ(out[1].data.size(), size_t(576 * 2));
  CHECK_EQ(out[1].pts_us, int64_t(7));
  // A header again is a packet, that makes no sound; nor does an empty one.
  CHECK(decoder->queue(info, 0, 0, out, &error));
  CHECK(decoder->queue({}, 0, 0, out, &error));
  CHECK_EQ(out.size(), size_t(2));
  CHECK(!decoder->queue(Bytes(3), 0, 0, out, &error));
  CHECK(!error.empty());
  CHECK(!decoder->queue(sound[2].bytes, 0, 0, out, &error));  // for good

  // No header, the second one first, the comments, a broken one, a rate and channels too many.
  const auto refused = [&](const std::vector<Bytes>& buffers) {
    auto d = Decoder::create(bare, nullptr);
    for (size_t i = 0; i < buffers.size(); ++i) {
      error.clear();
      if (!d->queue(buffers[i], 0, 0, out, &error)) return i + 1 == buffers.size() && !error.empty();
    }
    return false;
  };
  const auto patched = [&](size_t at, const Bytes& with) {
    Bytes b = info;
    std::copy(with.begin(), with.end(), b.begin() + long(at));
    return b;
  };
  CHECK(refused({sound[0].bytes}));
  CHECK(refused({books}));
  CHECK(refused({info, packets_of(pages_of(read_file("sine440-vorbis.ogg")))[1]}));
  CHECK(refused({info, sound[0].bytes}));
  CHECK(refused({info, Bytes(books.begin(), books.begin() + 1000)}));
  CHECK(refused({patched(12, le(7999, 4))}));
  CHECK(refused({patched(12, le(192001, 4))}));
  CHECK(refused({patched(12, le(0xffffffff, 4))}));
  CHECK(refused({patched(11, {9})}));
  // The end alone, before any header; what follows it is ignored until a flush.
  decoder = Decoder::create(bare, nullptr);
  out.clear();
  CHECK(decoder->queue({}, 77, bridge::media::kFlagEndOfStream, out, &error));
  CHECK_EQ(out.size(), size_t(1));
  CHECK(out[0].eos && out[0].data.empty() && !out[0].format_change);
  CHECK(decoder->queue(sound[0].bytes, 0, 0, out, &error));
  decoder->flush();
  CHECK(!decoder->queue(sound[0].bytes, 0, 0, out, &error));
  CHECK_EQ(bridge::media::input_buffer_size(bare, 0), 32768);
  CHECK_EQ(bridge::media::input_buffer_size(bare, 40000), 40000);
  bare.csd1.resize(50000);
  CHECK_EQ(bridge::media::input_buffer_size(bare, 40000), 50000);
}

// Noise for packets, behind headers that are good or a little wrong.
TEST(media_vorbis_hostile) {
  const auto start = std::chrono::steady_clock::now();
  std::mt19937 random(441);
  int ready = 0;
  size_t samples = 0;
  for (int round = 0; round < 3000; ++round) {
    auto x = open(read_file(round % 2 ? "sine440-vorbis.ogg" : "sine440-vorbis-stereo.ogg"));
    CHECK(x->select_track(0));
    CodecConfig config = config_of(x->container().tracks[0].format);
    if (round % 3) config.csd1[7 + random() % (config.csd1.size() - 7)] ^= uint8_t(1 << random() % 8);
    if (round % 5 == 0) config.csd0[28] = uint8_t(random());  // block sizes
    auto decoder = Decoder::create(config, nullptr);
    std::deque<DecodedBuffer> out;
    bool ok = true;
    const auto sound = drain(*x);
    for (int i = 0; ok && i < 12; ++i) {
      Bytes data = sound[size_t(i)].bytes;
      if (i % 2) data = Bytes(4 + random() % 300);
      for (size_t k = 0; k < data.size(); k += i % 2 ? 1 : 1 + random() % 40) data[k] = uint8_t(random());
      data[0] &= 0xfe;  // sound
      ok = decoder->queue(data, 0, 0, out, nullptr);
    }
    ready += ok;
    for (const DecodedBuffer& b : out) {
      CHECK(b.data.size() <= 8192u * 2 * 2);
      samples += b.data.size() / 2;
    }
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  std::printf("  %d flux sur 3000 décodés, %zu échantillons, %lld ms\n", ready, samples, static_cast<long long>(ms));
  CHECK(ready > 800);
  CHECK(ms < 30000);
}

// --- WAV ------------------------------------------------------------------------------------------

namespace {

Bytes chunk(const char* id, const Bytes& body) { return ascii(id) + le(body.size(), 4) + body; }
// The size RIFF announces leaves out the eight bytes in front of it.
Bytes riff(const Bytes& chunks) { return ascii("RIFF") + le(chunks.size() + 4, 4) + ascii("WAVE") + chunks; }
Bytes wave_format(int format, int channels, uint32_t rate, int bits) {
  const int frame = channels * bits / 8;
  return le(uint64_t(format), 2) + le(uint64_t(channels), 2) + le(rate, 4) + le(uint64_t(rate) * uint64_t(frame), 4) + le(uint64_t(frame), 2) +
         le(uint64_t(bits), 2);
}
// WAVE_FORMAT_EXTENSIBLE: the format in the subformat's GUID (KSDATAFORMAT_SUBTYPE_PCM and others:
// 0000xxxx-0000-0010-8000-00aa00389b71).
Bytes extensible(int format, int channels, uint32_t rate, int bits, uint32_t mask, int valid_bits) {
  return wave_format(0xfffe, channels, rate, bits) + le(22, 2) + le(uint64_t(valid_bits), 2) + le(mask, 4) + le(uint64_t(format), 2) +
         Bytes{0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
}
Bytes wave(const Bytes& format, const Bytes& data) { return riff(chunk("fmt ", format) + chunk("data", data)); }
Bytes counting(size_t n) {
  Bytes b(n);
  for (size_t i = 0; i < n; ++i) b[i] = uint8_t(i * 7 + (i >> 8));
  return b;
}
std::vector<int16_t> shorts(const Bytes& b) {
  std::vector<int16_t> out;
  for (size_t i = 0; i + 1 < b.size(); i += 2) out.push_back(int16_t(b[i] | b[i + 1] << 8));
  return out;
}

}  // namespace

// FFmpeg's files: the same 2000 samples in five encodings, all handed over as 16-bit PCM.
TEST(media_wav_formats) {
  const Bytes s16 = read_file("sine440-s16.wav");
  CHECK_EQ(s16.size(), size_t(4044));
  const std::vector<int16_t> sine = shorts(Bytes(s16.begin() + 44, s16.end()));
  struct Case {
    const char* file;
    int bits, mask;
  };
  for (const Case& c : {Case{"sine440-u8.wav", 8, 0}, Case{"sine440-s16.wav", 16, 0}, Case{"sine440-s24.wav", 24, 4}, Case{"sine440-s32.wav", 32, 4},
                        Case{"sine440-f32.wav", 32, 0}}) {
    auto x = open(read_file(c.file));
    CHECK(x != nullptr);
    CHECK_EQ(x->container().extractor, std::string("WAVExtractor"));
    CHECK_EQ(text(x->container().format, "mime"), std::string("audio/x-wav"));
    CHECK_EQ(x->track_count(), size_t(1));
    const auto& track = x->container().tracks[0];
    CHECK(track.format_valid);
    CHECK_EQ(text(track.format, "mime"), std::string("audio/raw"));
    CHECK_EQ(number(track.format, "sample-rate"), int64_t(8000));
    CHECK_EQ(number(track.format, "channel-count"), int64_t(1));
    CHECK_EQ(number(track.format, "bits-per-sample"), int64_t(c.bits));
    CHECK_EQ(number(track.format, "channel-mask"), int64_t(c.mask));
    CHECK_EQ(number(track.format, "durationUs"), int64_t(250000));
    CHECK_EQ(number(track.format, "pcm-encoding"), int64_t(2));
    CHECK(x->select_track(0));
    const auto got = drain(*x);
    CHECK_EQ(got.size(), size_t(1));
    CHECK_EQ(got[0].time_us, int64_t(0));
    const auto pcm = shorts(got[0].bytes);
    CHECK_EQ(pcm.size(), size_t(2000));
    for (size_t i = 0; i < pcm.size(); ++i) CHECK_EQ(int(pcm[i]), c.bits == 8 ? sine[i] >> 8 << 8 : int(sine[i]));

    // To its end and back, through c2.android.raw.decoder.
    CHECK_EQ(seek(*x, 0), int64_t(0));
    auto decoder = Decoder::create(config_of(track.format), nullptr);
    CHECK(decoder != nullptr);
    Decoded d = play(*x, *decoder);
    CHECK(d.ok && d.ended);
    CHECK_EQ(d.formats, 1);
    CHECK_EQ(d.buffers, 2);
    CHECK_EQ(d.pcm.size(), size_t(2000));
    const Fit fit = fit_sine(d, 0);
    if (c.bits != 8) CHECK(std::fabs(fit.amplitude - 4096) < 4 && std::fabs(fit.late) < 0.01 && fit.residue < 0.001);
  }
}

// The conversions, on values worked out by hand from audio_utils' memcpy_to_i16_from_*.
TEST(media_wav_conversions) {
  const auto first = [](const Bytes& file) {
    auto x = open(file);
    CHECK(x != nullptr);
    CHECK(x->select_track(0));
    const auto got = current(*x);
    CHECK(got.has_value());
    return shorts(got->bytes);
  };
  using Pcm = std::vector<int16_t>;
  CHECK(first(wave(wave_format(1, 1, 8000, 8), {0, 1, 127, 128, 129, 255})) == (Pcm{-32768, -32512, -256, 0, 256, 32512}));
  CHECK(first(wave(wave_format(1, 1, 8000, 24), {0xff, 0xff, 0x7f, 0, 0, 0x80, 0xff, 0x34, 0x12})) == (Pcm{32767, -32768, 0x1234}));
  CHECK(first(wave(wave_format(1, 1, 8000, 32), le(0x7fffffff, 4) + le(0x80000000, 4) + le(0x1234ffff, 4) + le(0xffffffff, 4))) ==
        (Pcm{32767, -32768, 0x1234, -1}));
  Bytes floats;
  // Halves away from zero; beyond the range, its ends; not a number, the largest.
  for (float f : {0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 7.0f, -7.0f, 1.5f / 32768, -1.5f / 32768, 1.25f / 32768, -0.25f / 32768}) {
    floats = std::move(floats) + le(std::bit_cast<uint32_t>(f), 4);
  }
  floats = std::move(floats) + le(0x7fc00000, 4) + le(0x7f800000, 4) + le(0xff800000, 4);
  CHECK(first(wave(wave_format(3, 1, 8000, 32), floats)) ==
        (Pcm{0, 16384, -16384, 32767, -32768, 32767, -32768, 2, -2, 1, 0, 32767, 32767, -32768}));
}

// 32768 bytes of the file at a time (16384 of 8-bit), in whole frames; a seek goes to the frame.
TEST(media_wav_samples) {
  struct Case {
    int channels, bits;
    size_t in, out;  // the bytes of a full read, and of the sample it gives
  };
  for (const Case& c : {Case{2, 16, 32768, 32768}, Case{1, 8, 16384, 32768}, Case{3, 8, 16383, 32766}, Case{2, 24, 32766, 21844},
                        Case{6, 16, 32760, 32760}, Case{12, 32, 32736, 16368}}) {
    const size_t frame = size_t(c.channels * c.bits / 8), frames = 100000 / frame;
    const Bytes data = counting(frames * frame);
    auto x = open(wave(wave_format(1, c.channels, 11025, c.bits), data));
    CHECK(x != nullptr);
    CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), us(int64_t(frames), 11025));
    CHECK(x->select_track(0));
    const auto got = drain(*x);
    CHECK_EQ(got.size(), (data.size() + c.in - 1) / c.in);
    size_t total = 0;
    for (size_t i = 0; i < got.size(); ++i) {
      CHECK_EQ(got[i].time_us, us(int64_t(i * c.in / frame), 11025));
      if (i + 1 < got.size()) CHECK_EQ(got[i].bytes.size(), c.out);
      total += got[i].bytes.size();
    }
    CHECK_EQ(total, frames * size_t(c.channels) * 2);
    if (c.bits == 16) {
      Bytes all;
      for (const Got& g : got) all = std::move(all) + g.bytes;
      CHECK(all == data);
    }
    // 100 ms: the 1102nd frame, whatever the mode; the last one; the end and beyond.
    CHECK_EQ(seek(*x, 100000), us(1102, 11025));
    if (c.bits == 16) {
      const auto g = current(*x);
      CHECK(std::equal(g->bytes.begin(), g->bytes.end(), data.begin() + long(1102 * frame)));
    }
    CHECK_EQ(seek(*x, us(int64_t(frames), 11025)), us(int64_t(frames) - 1, 11025));
    CHECK_EQ(seek(*x, us(int64_t(frames), 11025) + 100), int64_t(-1));
    CHECK_EQ(seek(*x, 3600000000), int64_t(-1));
    CHECK_EQ(seek(*x, 0), int64_t(0));
    // A time that overflows is an error, and leaves the track where it was.
    const Sample* s = nullptr;
    x->seek_to(INT64_MAX, SeekMode::kClosestSync);
    CHECK(x->current(nullptr, &s) == Extractor::Status::kError);
    CHECK_EQ(seek(*x, 0), int64_t(0));
    // Selected again, it starts again.
    x->seek_to(100000, SeekMode::kClosestSync);
    CHECK(x->unselect_track(0));
    CHECK(x->select_track(0));
    CHECK_EQ(time_now(*x), int64_t(0));
  }
}

TEST(media_wav_headers) {
  const Bytes data = counting(64);
  const auto taken = [&](const Bytes& format) { return open(wave(format, data)) != nullptr; };
  CHECK(taken(wave_format(1, 1, 8000, 16)));
  // Encodings and widths WAVExtractor does not take; no channel, or too many; no rate.
  for (int format : {0, 2, 4, 0x11, 0x55, 0xffff}) CHECK(!taken(wave_format(format, 1, 8000, 16)));
  for (int bits : {0, 1, 4, 12, 20, 40, 64}) CHECK(!taken(wave_format(1, 1, 8000, bits)));
  CHECK(!taken(wave_format(3, 1, 8000, 16)));
  CHECK(!taken(wave_format(3, 1, 8000, 64)));
  CHECK(!taken(wave_format(1, 0, 8000, 16)));
  CHECK(!taken(wave_format(1, 13, 8000, 16)));
  CHECK(taken(wave_format(1, 12, 8000, 16)));
  CHECK(!taken(wave_format(1, 1, 0, 16)));
  // A rate that is negative once in the format: the track is there, its format is not.
  auto x = open(wave(wave_format(1, 1, 0x80000000u, 16), data));
  CHECK(x != nullptr);
  CHECK(!x->container().tracks[0].format_valid);

  // WAVE_FORMAT_EXTENSIBLE: the mask as it is written, its bits as many as the channels.
  x = open(wave(extensible(1, 2, 48000, 16, 3, 16), data));
  CHECK(x != nullptr);
  CHECK_EQ(number(x->container().tracks[0].format, "channel-mask"), int64_t(3));
  CHECK_EQ(number(x->container().tracks[0].format, "sample-rate"), int64_t(48000));
  CHECK(taken(extensible(3, 6, 48000, 32, 0x3f, 32)));
  CHECK(taken(extensible(1, 2, 48000, 16, 0, 0)));
  CHECK(!taken(extensible(1, 2, 48000, 16, 1, 16)));
  CHECK(!taken(extensible(1, 1, 48000, 16, 0x40000, 16)));
  CHECK(!taken(extensible(1, 2, 48000, 24, 3, 20)));
  CHECK(!taken(extensible(0xfffe, 2, 48000, 16, 3, 16)));
  Bytes guid = extensible(1, 2, 48000, 16, 3, 16);
  const Bytes ambisonic{0, 0, 0x21, 7, 0xd3, 0x11, 0x86, 0x44, 0xc8, 0xc1, 0xca, 0, 0, 0};
  std::copy(ambisonic.begin(), ambisonic.end(), guid.begin() + 26);
  CHECK(taken(guid));
  guid[30] ^= 1;
  CHECK(!taken(guid));

  // No decoder for these: refused, and said so.
  for (const auto& [format, bits, name] : {std::tuple{6, 8, "A-law"}, std::tuple{7, 8, "µ-law"}, std::tuple{0x31, 0, "MS-GSM"}}) {
    for (const Bytes& f : {wave_format(format, 1, 8000, bits), extensible(format, 1, 8000, bits, 0, 0)}) {
      MemorySource source(wave(f, data));
      Container c;
      std::string error;
      CHECK(!bridge::media::open_container(source, c, &error));
      CHECK(error.find(name) != std::string::npos);
      CHECK(c.tracks.empty());
    }
  }
}

TEST(media_wav_chunks) {
  const Bytes format = chunk("fmt ", wave_format(1, 1, 8000, 16)), data = counting(400);
  // Others around, `data` before the format passed over, the last format before `data`.
  auto x = open(riff(chunk("LIST", counting(26)) + chunk("data", counting(10)) + chunk("fmt ", wave_format(1, 2, 44100, 24)) + format +
                     chunk("fact", le(200, 4)) + chunk("data", data) + chunk("data", counting(8))));
  CHECK(x != nullptr);
  CHECK_EQ(number(x->container().tracks[0].format, "sample-rate"), int64_t(8000));
  CHECK(x->select_track(0));
  auto got = drain(*x);
  CHECK_EQ(got.size(), size_t(1));
  CHECK(got[0].bytes == data);
  // An odd chunk has no padding there: what follows the padding byte is not found.
  CHECK(open(riff(chunk("junk", Bytes(3)) + format + chunk("data", data))) != nullptr);
  CHECK(open(riff(chunk("junk", Bytes(3)) + Bytes(1) + format + chunk("data", data))) == nullptr);
  // No format, no data, a short format.
  CHECK(open(riff(chunk("data", data))) == nullptr);
  CHECK(open(riff(format)) == nullptr);
  CHECK(open(riff(chunk("fmt ", Bytes(15)) + chunk("data", data))) == nullptr);
  CHECK(open(riff({})) == nullptr);
  // No sound at all: a track that is at its end.
  x = open(riff(format + chunk("data", {})));
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  CHECK_EQ(time_now(*x), int64_t(-1));

  // A chunk larger than what RIFF leaves refuses the file; one larger than the file only ends early.
  const auto claims = [&](uint32_t whole, uint32_t sound) {
    return open(ascii("RIFF") + le(whole, 4) + ascii("WAVE") + format + ascii("data") + le(sound, 4) + data);
  };
  CHECK(claims(500, 0x7fffffff) == nullptr);
  CHECK(claims(500, 0xffffffff) == nullptr);
  CHECK(claims(20, 400) == nullptr);
  CHECK(claims(0, 400) == nullptr);
  x = claims(0xffffffff, 0xffffff00);
  CHECK(x != nullptr);
  CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), int64_t(0xffffff00u / 2) * 125);
  CHECK(x->select_track(0));
  CHECK_EQ(drain(*x).size(), size_t(1));
  CHECK_EQ(seek(*x, 1000000000), int64_t(-1));
  CHECK_EQ(seek(*x, 1000), int64_t(1000));

  // Cut anywhere: refused in the headers, then what whole frames are left.
  for (const Bytes& whole : {wave(wave_format(1, 2, 8000, 24), data), wave(wave_format(3, 2, 8000, 32), data), wave(wave_format(1, 2, 8000, 16), data)}) {
    for (size_t n = 0; n < whole.size(); ++n) {
      x = open(Bytes(whole.begin(), whole.begin() + long(n)));
      CHECK_EQ(x != nullptr, n >= 44);
      if (!x) continue;
      CHECK(x->select_track(0));
      size_t frames = 0;
      const size_t width = whole[34] / 8u;
      for (const Got& g : drain(*x)) frames += g.bytes.size() / 4;
      CHECK_EQ(frames, (n - 44) / (2 * width));
    }
  }
}

// Bytes at random, a file of empty chunks, FFmpeg's files with bytes changed: everything ends, soon.
TEST(media_wav_hostile) {
  const auto start = std::chrono::steady_clock::now();
  std::mt19937 random(442);
  const Bytes head = ascii("RIFF") + le(0xffffffff, 4) + ascii("WAVE");
  Bytes noise(1 << 20);
  for (uint8_t& b : noise) b = uint8_t(random());
  CHECK(open(head + noise) == nullptr);
  CHECK(open(head + Bytes(64 << 20)) == nullptr);
  CHECK(open(Bytes(1 << 20)) == nullptr);
  int opened = 0;
  size_t samples = 0;
  const char* const names[] = {"sine440-u8.wav", "sine440-s16.wav", "sine440-s24.wav", "sine440-s32.wav", "sine440-f32.wav"};
  for (int round = 0; round < 20000; ++round) {
    Bytes file = read_file(names[round % 5]);
    const size_t size = file.size();
    for (int i = 0; i < 1 + round % 4; ++i) file[random() % 80] = uint8_t(random());
    if (round % 7 == 0) file.resize(random() % file.size());
    auto x = open(std::move(file));
    if (!x) continue;
    opened++;
    CHECK(x->select_track(0));
    for (int64_t time : {int64_t(123456), int64_t(random()), INT64_MAX, int64_t(0)}) {
      x->seek_to(time, SeekMode::kClosestSync);
      const Sample* s = nullptr;
      x->current(nullptr, &s);
    }
    size_t total = 0;
    for (const Got& g : drain(*x)) {
      CHECK(g.bytes.size() <= 32768);
      total += g.bytes.size();
    }
    CHECK(total <= 2 * size);
    samples += total / 2;
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  std::printf("  %d fichiers abîmés ouverts, %zu échantillons, %lld ms\n", opened, samples, static_cast<long long>(ms));
  CHECK(opened > 2000);
  CHECK(ms < 30000);
}

// c2.android.raw.decoder: every buffer as it came, in the encoding the format names.
TEST(media_raw_decoder) {
  CodecConfig config;
  config.mime = "audio/raw";
  CHECK_EQ(bridge::media::input_buffer_size(config, 0), 65536);
  CHECK_EQ(bridge::media::input_buffer_size(config, 100000), 100000);
  // What the component does not take leaves its defaults.
  config.channels = 13, config.sample_rate = -1, config.pcm_encoding = 13;
  auto format = Decoder::create(config, nullptr)->initial_format();
  CHECK_EQ(format.channels, 2);
  CHECK_EQ(format.sample_rate, 44100);
  CHECK_EQ(format.pcm_encoding, 2);
  // AudioFormat's ENCODING_PCM_16BIT, _8BIT, _FLOAT, _24BIT_PACKED and _32BIT.
  for (int32_t encoding : {2, 3, 4, 21, 22}) {
    config.channels = 12, config.sample_rate = 192000, config.pcm_encoding = encoding;
    auto decoder = Decoder::create(config, nullptr);
    CHECK_EQ(decoder->initial_format().pcm_encoding, encoding);
    std::deque<DecodedBuffer> out;
    const Bytes data = counting(1001);
    CHECK(decoder->queue({}, 1, 0, out, nullptr));
    CHECK(out.empty());
    CHECK(decoder->queue(data, 5, 0, out, nullptr));
    CHECK_EQ(out.size(), size_t(2));
    CHECK(out[0].format_change);
    CHECK_EQ(out[0].format.pcm_encoding, encoding);
    CHECK_EQ(out[0].format.channels, 12);
    CHECK_EQ(out[0].format.sample_rate, 192000);
    CHECK(out[1].data == data && out[1].pts_us == 5 && !out[1].eos);
    // The end with data; what follows it is ignored until a flush.
    CHECK(decoder->queue(data, 6, bridge::media::kFlagEndOfStream, out, nullptr));
    CHECK_EQ(out.size(), size_t(3));
    CHECK(out[2].data == data && out[2].eos);
    CHECK(decoder->queue(data, 7, 0, out, nullptr));
    CHECK_EQ(out.size(), size_t(3));
    decoder->flush();
    CHECK(decoder->queue(data, 8, 0, out, nullptr));
    CHECK_EQ(out.size(), size_t(4));
    CHECK_EQ(out[3].pts_us, int64_t(8));
  }
}

// --- libmediandk ----------------------------------------------------------------------------------

namespace {

// Calls a function of libmediandk as a library does: by its name, System V.
template <typename R, typename... A>
R ndk(const char* name, A... args) {
  void* p = bridge::platform_symbol(name);
  if (!p) throw test::Failure(std::string("symbole absent : ") + name);
  return reinterpret_cast<R(AA_SYSV*)(A...)>(p)(args...);
}

// A process of the shims whose /data holds the samples.
struct NdkProcess {
  std::filesystem::path dir =
      std::filesystem::temp_directory_path() / ("aa-ogg-wav-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  vfs::Vfs vfs;

  NdkProcess() {
    std::filesystem::create_directories(dir);
    write("mulaw.wav", wave(wave_format(7, 1, 8000, 8), Bytes(100)));
    vfs.mount("/data", vfs::host_mount(dir, false));
    bionic::Process p;
    p.vfs = &vfs;
    p.log = [](int, std::string_view, std::string_view) {};
    bionic::attach(std::move(p));
  }
  ~NdkProcess() {
    bionic::attach({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  void write(const std::string& name, const Bytes& bytes) {
    std::ofstream(dir / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  }
};

struct NdkBufferInfo {
  int32_t offset, size;
  int64_t time;
  uint32_t flags;
};

int32_t ndk_int(void* format, const char* key) {
  int32_t v = -12345;
  ndk<bool>("AMediaFormat_getInt32", format, key, &v);
  return v;
}

// The selected track through its decoder, by the synchronous calls.
Decoded ndk_play(void* extractor, void* format, const char* mime) {
  Decoded d;
  void* codec = ndk<void*>("AMediaCodec_createDecoderByType", mime);
  CHECK(codec != nullptr);
  CHECK_EQ(ndk<int32_t>("AMediaCodec_configure", codec, format, static_cast<void*>(nullptr), static_cast<void*>(nullptr), uint32_t(0)), 0);
  CHECK_EQ(ndk<int32_t>("AMediaCodec_start", codec), 0);
  bool fed = false;
  for (int round = 0; round < 1000 && !d.ended; ++round) {
    const int64_t in = fed ? -1 : ndk<int64_t>("AMediaCodec_dequeueInputBuffer", codec, int64_t(0));
    if (in >= 0) {
      size_t capacity = 0;
      uint8_t* buffer = ndk<uint8_t*>("AMediaCodec_getInputBuffer", codec, size_t(in), &capacity);
      const int64_t size = ndk<int64_t>("AMediaExtractor_readSampleData", extractor, buffer, capacity);
      const int64_t time = ndk<int64_t>("AMediaExtractor_getSampleTime", extractor);
      fed = size < 0;
      CHECK_EQ(ndk<int32_t>("AMediaCodec_queueInputBuffer", codec, size_t(in), int64_t(0), size_t(fed ? 0 : size), uint64_t(fed ? 0 : time),
                            uint32_t(fed ? bridge::media::kFlagEndOfStream : 0)),
               0);
      ndk<bool>("AMediaExtractor_advance", extractor);
    }
    NdkBufferInfo info{};
    const int64_t index = ndk<int64_t>("AMediaCodec_dequeueOutputBuffer", codec, &info, int64_t(0));
    if (index == -2) {  // AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED
      void* out = ndk<void*>("AMediaCodec_getOutputFormat", codec);
      d.formats++;
      d.rate = ndk_int(out, "sample-rate");
      d.channels = ndk_int(out, "channel-count");
      CHECK_EQ(ndk_int(out, "pcm-encoding"), ndk_int(format, "pcm-encoding") == 4 ? 4 : 2);
      ndk<int32_t>("AMediaFormat_delete", out);
    } else if (index >= 0) {
      const uint8_t* data = ndk<uint8_t*>("AMediaCodec_getOutputBuffer", codec, size_t(index), static_cast<size_t*>(nullptr));
      for (int32_t i = 0; i + 1 < info.size; i += 2) d.pcm.push_back(int16_t(data[info.offset + i] | data[info.offset + i + 1] << 8));
      d.buffers++;
      d.times.push_back(info.time);
      d.ended = info.flags & bridge::media::kFlagEndOfStream;
      CHECK_EQ(ndk<int32_t>("AMediaCodec_releaseOutputBuffer", codec, size_t(index), false), 0);
    }
  }
  CHECK_EQ(ndk<int32_t>("AMediaCodec_stop", codec), 0);
  CHECK_EQ(ndk<int32_t>("AMediaCodec_delete", codec), 0);
  return d;
}

}  // namespace

TEST(media_ogg_wav_ndk) {
  NdkProcess process;
  struct Case {
    const char* file;
    const char* format;  // without its csd
    int64_t after_100_ms;
    size_t samples;
    double amplitude;
  };
  for (const Case& c : {
           Case{"sine440-vorbis.ogg", "mime: string(audio/vorbis)", 0, 22050, 4096},
           Case{"sine440-vorbis-stereo.ogg", "mime: string(audio/vorbis)", 0, 2 * 22050, 4096 * 0.70711},
           Case{"sine440-s24.wav", "bits-per-sample: int32(24)", 100000, 2000, 4096},
           Case{"sine440-f32.wav", "pcm-encoding: int32(2)", 100000, 2000, 4096},
       }) {
    process.write(c.file, read_file(c.file));
    void* x = ndk<void*>("AMediaExtractor_new");
    const std::string path = std::string("/data/") + c.file;
    CHECK_EQ(ndk<int32_t>("AMediaExtractor_setDataSource", x, path.c_str()), 0);
    CHECK_EQ(ndk<size_t>("AMediaExtractor_getTrackCount", x), size_t(1));
    void* format = ndk<void*>("AMediaExtractor_getTrackFormat", x, size_t(0));
    const std::string all = ndk<const char*>("AMediaFormat_toString", format);
    CHECK(all.find(c.format) != std::string::npos);
    const char* mime = nullptr;
    CHECK(ndk<bool>("AMediaFormat_getString", format, "mime", &mime));
    CHECK_EQ(ndk<int32_t>("AMediaExtractor_selectTrack", x, size_t(0)), 0);
    for (int32_t mode : {0, 1, 2}) {
      CHECK_EQ(ndk<int32_t>("AMediaExtractor_seekTo", x, int64_t(100000), mode), 0);
      CHECK_EQ(ndk<int64_t>("AMediaExtractor_getSampleTime", x), c.after_100_ms);
    }
    CHECK_EQ(ndk<int32_t>("AMediaExtractor_seekTo", x, int64_t(0), int32_t(0)), 0);
    const Decoded d = ndk_play(x, format, mime);
    CHECK(d.ended);
    CHECK_EQ(d.formats, 1);
    CHECK_EQ(d.pcm.size(), c.samples);
    const Fit fit = fit_sine(d, 0);
    CHECK(std::fabs(fit.amplitude / c.amplitude - 1) < 0.02);
    CHECK(std::fabs(fit.late) < 0.1);
    // The raw codec takes the encoding of its format: a float one passes as it is.
    if (std::string(mime) == "audio/raw") {
      ndk<void>("AMediaFormat_setInt32", format, "pcm-encoding", int32_t(4));
      CHECK_EQ(ndk<int32_t>("AMediaExtractor_seekTo", x, int64_t(0), int32_t(0)), 0);
      CHECK_EQ(ndk_play(x, format, mime).pcm.size(), c.samples);
    }
    ndk<int32_t>("AMediaFormat_delete", format);
    CHECK_EQ(ndk<int32_t>("AMediaExtractor_delete", x), 0);
  }
  // No decoder: mu-law is no source; Opus is one (its decoder: test_media_opus.cpp).
  void* x = ndk<void*>("AMediaExtractor_new");
  CHECK(ndk<int32_t>("AMediaExtractor_setDataSource", x, "/data/mulaw.wav") != 0);
  CHECK_EQ(ndk<int32_t>("AMediaExtractor_delete", x), 0);
  x = ndk<void*>("AMediaExtractor_new");
  process.write("sine440-opus.opus", read_file("sine440-opus.opus"));
  CHECK_EQ(ndk<int32_t>("AMediaExtractor_setDataSource", x, "/data/sine440-opus.opus"), 0);
  CHECK_EQ(ndk<size_t>("AMediaExtractor_getTrackCount", x), size_t(1));
  CHECK(ndk<void*>("AMediaCodec_createDecoderByType", "audio/g711-mlaw") == nullptr);
  CHECK_EQ(ndk<int32_t>("AMediaExtractor_delete", x), 0);
}
