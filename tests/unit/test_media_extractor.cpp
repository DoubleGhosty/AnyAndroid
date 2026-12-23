// The extractors of MediaExtractor (framework-bridge/media_extractor.h): MPEG4Extractor's tracks,
// formats, samples and seeking, AACExtractor's frames, NuMediaExtractor's order of samples, and
// the decoders of MediaCodec fed from them (skipped where Media Foundation is missing).
//
// Samples (tests/e2e/data/media), made once with FFmpeg 9.0.2 from the streams of
// tests/unit/test_media_codec.cpp, without re-encoding (the same bytes):
//   ffmpeg -r 10 -i testsrc2-80x60.h264 -i sine440-mono-44k.aac -map 0:v -map 1:a -c copy -bitexact
//          -f mp4 testsrc2-sine440.mp4                  (moov after mdat; elst, pasp, btrt)
//   ffmpeg -i sine440-mono-44k.aac -c copy -bitexact -movflags +faststart -f mp4 sine440-mono-44k.m4a
// The tables the extractor does not meet there (co64, ctts, stz2, two-byte NAL lengths, an
// edit list's shift, several sync samples) are checked on an MP4 muxed by the test itself.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_decoder.h"
#include "framework-bridge/media_extractor.h"
#include "test.h"

using namespace aa;
using bridge::media::Container;
using bridge::media::Extractor;
using bridge::media::Format;
using bridge::media::FormatValue;
using bridge::media::MemorySource;
using bridge::media::Sample;
using bridge::media::SeekMode;

namespace {

std::vector<uint8_t> read_file(const char* name) {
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

std::unique_ptr<Extractor> open(std::vector<uint8_t> bytes) {
  auto source = std::make_shared<MemorySource>(std::move(bytes));
  Container c;
  std::string error;
  if (!bridge::media::open_container(*source, c, &error)) {
    std::printf("  %s\n", error.c_str());
    return nullptr;
  }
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

std::vector<uint8_t> bytes(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v ? v->bytes : std::vector<uint8_t>{};
}

// NAL units of an Annex B stream (00 00 01 or 00 00 00 01), without their start codes.
std::vector<std::vector<uint8_t>> nal_units(const std::vector<uint8_t>& s) {
  std::vector<size_t> starts, payloads;
  for (size_t i = 0; i + 3 <= s.size(); ++i) {
    if (s[i] == 0 && s[i + 1] == 0 && s[i + 2] == 1) {
      starts.push_back(i > 0 && s[i - 1] == 0 ? i - 1 : i);
      payloads.push_back(i + 3);
      i += 2;
    }
  }
  std::vector<std::vector<uint8_t>> out;
  for (size_t k = 0; k < starts.size(); ++k) {
    size_t end = k + 1 < starts.size() ? starts[k + 1] : s.size();
    out.emplace_back(s.begin() + long(payloads[k]), s.begin() + long(end));
  }
  return out;
}

// The raw AAC frames of an ADTS stream.
std::vector<std::vector<uint8_t>> adts_frames(const std::vector<uint8_t>& file) {
  std::vector<std::vector<uint8_t>> frames;
  size_t at = 0;
  while (at + 7 <= file.size() && file[at] == 0xFF && (file[at + 1] & 0xF0) == 0xF0) {
    size_t header = (file[at + 1] & 1) ? 7 : 9;
    size_t length = (size_t(file[at + 3] & 3) << 11) | (size_t(file[at + 4]) << 3) | (file[at + 5] >> 5);
    frames.emplace_back(file.begin() + long(at + header), file.begin() + long(at + length));
    at += length;
  }
  return frames;
}

struct Read {
  size_t track;
  Sample sample;
  std::vector<uint8_t> data;
};

// Every sample of the selected tracks, in the extractor's order.
std::vector<Read> drain(Extractor& x) {
  std::vector<Read> out;
  for (;;) {
    size_t track = 0;
    const Sample* s = nullptr;
    if (x.current(&track, &s) != Extractor::Status::kOk) break;
    Read r{track, *s, {}};
    CHECK(bridge::media::read_sample(x.source(), x.container().tracks[track], *s, r.data));
    out.push_back(std::move(r));
    if (x.advance() != Extractor::Status::kOk) break;
  }
  return out;
}

int64_t next_time(Extractor& x) {
  const Sample* s = nullptr;
  return x.current(nullptr, &s) == Extractor::Status::kOk ? s->time_us : -1;
}

// --- A minimal MP4 muxer ----------------------------------------------------------------------

void put32(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 3; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i)));
}
void put16(std::vector<uint8_t>& b, uint16_t v) {
  b.push_back(uint8_t(v >> 8));
  b.push_back(uint8_t(v));
}
void put64(std::vector<uint8_t>& b, uint64_t v) {
  put32(b, uint32_t(v >> 32));
  put32(b, uint32_t(v));
}
std::vector<uint8_t> box(const char* type, const std::vector<uint8_t>& body) {
  std::vector<uint8_t> b;
  put32(b, uint32_t(body.size() + 8));
  b.insert(b.end(), type, type + 4);
  b.insert(b.end(), body.begin(), body.end());
  return b;
}
std::vector<uint8_t> cat(std::initializer_list<std::vector<uint8_t>> parts) {
  std::vector<uint8_t> b;
  for (const auto& p : parts) b.insert(b.end(), p.begin(), p.end());
  return b;
}
std::vector<uint8_t> full(uint32_t version_flags, std::vector<uint8_t> rest) {
  std::vector<uint8_t> b;
  put32(b, version_flags);
  b.insert(b.end(), rest.begin(), rest.end());
  return b;
}

// The five access units of testsrc2-80x60.h264 (SPS and PPS in the avcC, the AUD and SEI
// dropped) with two-byte NAL lengths, in an MP4 with co64 chunk offsets (one per sample),
// stz2 sizes of 16 bits, a ctts of one frame each, an edit list that starts one frame in, and
// samples 1 and 4 marked sync (only the first truly is: the decoder is not involved).
std::vector<uint8_t> mux_synthetic(std::vector<std::vector<uint8_t>>& units, std::vector<uint8_t>& sps,
                                   std::vector<uint8_t>& pps) {
  units.clear();
  for (const auto& n : nal_units(read_file("testsrc2-80x60.h264"))) {
    uint8_t type = n[0] & 0x1F;
    if (type == 7) sps = n;
    else if (type == 8) pps = n;
    else if (type == 9) units.emplace_back();
    else if (type != 6) {
      put16(units.back(), uint16_t(n.size()));
      units.back().insert(units.back().end(), n.begin(), n.end());
    }
  }
  std::vector<uint8_t> avcc = {1, sps[1], sps[2], sps[3], 0xFD /* lengthSizeMinusOne 1 */, 0xE1};
  put16(avcc, uint16_t(sps.size()));
  avcc.insert(avcc.end(), sps.begin(), sps.end());
  avcc.push_back(1);
  put16(avcc, uint16_t(pps.size()));
  avcc.insert(avcc.end(), pps.begin(), pps.end());
  std::vector<uint8_t> entry(78, 0);
  entry[7] = 1;                                  // data_reference_index
  entry[24] = 0, entry[25] = 80, entry[27] = 60;  // 80x60
  entry = cat({entry, box("avcC", avcc)});
  std::vector<uint8_t> ftyp = box("ftyp", {'i', 's', 'o', 'm', 0, 0, 2, 0, 'i', 's', 'o', 'm'});
  std::vector<uint8_t> mdat_body;
  std::vector<uint64_t> offsets;
  size_t mdat_at = ftyp.size() + 8;
  for (const auto& u : units) {
    offsets.push_back(mdat_at + mdat_body.size());
    mdat_body.insert(mdat_body.end(), u.begin(), u.end());
  }
  std::vector<uint8_t> tkhd(4 + 80, 0);
  tkhd[3] = 3;
  tkhd[15] = 1;                       // track 1
  tkhd[23] = 0xF0;                    // duration 240 (movie timescale 600: 400 ms)
  for (size_t m : {40u, 56u}) tkhd[m + 1] = 1;  // matrix a = d = 1.0
  tkhd[4 + 72] = 0, tkhd[4 + 73] = 80;  // width 80.0
  tkhd[4 + 76] = 0, tkhd[4 + 77] = 60;  // height 60.0
  std::vector<uint8_t> elst;
  put32(elst, 1);
  put32(elst, 240);   // segment duration (movie timescale)
  put32(elst, 1024);  // media time: one frame in
  put32(elst, 0x10000);
  std::vector<uint8_t> mdhd;
  put32(mdhd, 0), put32(mdhd, 0), put32(mdhd, 10240), put32(mdhd, 5120), put16(mdhd, 0x55C4), put16(mdhd, 0);
  std::vector<uint8_t> stsd;
  put32(stsd, 1);
  stsd = cat({stsd, box("avc1", entry)});
  std::vector<uint8_t> stts, ctts, stsc, stz2, co64, stss;
  put32(stts, 1), put32(stts, 5), put32(stts, 1024);
  put32(ctts, 1), put32(ctts, 5), put32(ctts, 1024);
  put32(stsc, 1), put32(stsc, 1), put32(stsc, 1), put32(stsc, 1);
  put32(stz2, 16), put32(stz2, uint32_t(units.size()));
  for (const auto& u : units) put16(stz2, uint16_t(u.size()));
  put32(co64, uint32_t(offsets.size()));
  for (uint64_t o : offsets) put64(co64, o);
  put32(stss, 2), put32(stss, 1), put32(stss, 4);
  std::vector<uint8_t> stbl = cat({box("stsd", full(0, stsd)), box("stts", full(0, stts)), box("ctts", full(0, ctts)),
                                   box("stsc", full(0, stsc)), box("stz2", full(0, stz2)), box("co64", full(0, co64)),
                                   box("stss", full(0, stss))});
  std::vector<uint8_t> hdlr = full(0, {0, 0, 0, 0, 'v', 'i', 'd', 'e', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  std::vector<uint8_t> mdia = cat({box("mdhd", full(0, mdhd)), box("hdlr", hdlr), box("minf", box("stbl", stbl))});
  std::vector<uint8_t> trak = cat({box("tkhd", tkhd), box("edts", box("elst", full(0, elst))), box("mdia", mdia)});
  std::vector<uint8_t> mvhd(4 + 96, 0);
  mvhd[4 + 10] = 600 >> 8, mvhd[4 + 11] = 600 & 0xFF;  // timescale 600
  mvhd[4 + 15] = 240;                                   // duration
  return cat({ftyp, box("mdat", mdat_body), box("moov", cat({box("mvhd", mvhd), box("trak", trak)}))});
}

bool skip_without(const char* mime) {
  std::string why;
  if (bridge::media::decoder_available(mime, &why)) return false;
  std::printf("  (%s : décodeur absent, test non exécuté : %s)\n", mime, why.c_str());
  return true;
}

}  // namespace

TEST(media_extractor_mp4_formats) {
  auto x = open(read_file("testsrc2-sine440.mp4"));
  CHECK(x != nullptr);
  if (!x) return;
  CHECK_EQ(text(x->container().format, "mime"), std::string("video/mp4"));
  CHECK_EQ(x->track_count(), size_t(2));
  const Format& v = x->container().tracks[0].format;
  CHECK_EQ(text(v, "mime"), std::string("video/avc"));
  CHECK_EQ(number(v, "track-id"), int64_t(1));
  CHECK_EQ(number(v, "width"), int64_t(80));
  CHECK_EQ(number(v, "height"), int64_t(60));
  CHECK_EQ(number(v, "display-width"), int64_t(80));
  CHECK_EQ(number(v, "display-height"), int64_t(60));
  CHECK_EQ(number(v, "sar-width"), int64_t(1));
  CHECK_EQ(number(v, "sar-height"), int64_t(1));
  CHECK_EQ(number(v, "durationUs"), int64_t(500000));
  CHECK(v.find("durationUs")->type == FormatValue::Type::kInt64);
  CHECK_EQ(number(v, "frame-rate"), int64_t(10));
  CHECK_EQ(number(v, "frame-count"), int64_t(5));
  CHECK_EQ(number(v, "profile"), int64_t(0x10000));  // AVCProfileConstrainedBaseline
  CHECK_EQ(number(v, "level"), int64_t(1));          // AVCLevel1
  CHECK_EQ(text(v, "language"), std::string("und"));
  CHECK(v.find("rotation-degrees") == nullptr);
  // csd-0 and csd-1: the stream's SPS and PPS, each after 00 00 00 01.
  std::vector<uint8_t> sps, pps;
  for (const auto& n : nal_units(read_file("testsrc2-80x60.h264"))) {
    if ((n[0] & 0x1F) == 7) sps = n;
    if ((n[0] & 0x1F) == 8) pps = n;
  }
  std::vector<uint8_t> csd0 = {0, 0, 0, 1}, csd1 = {0, 0, 0, 1};
  csd0.insert(csd0.end(), sps.begin(), sps.end());
  csd1.insert(csd1.end(), pps.begin(), pps.end());
  CHECK_EQ(bytes(v, "csd-0"), csd0);
  CHECK_EQ(bytes(v, "csd-1"), csd1);
  uint32_t largest = 0;
  for (const Sample& s : x->container().tracks[0].samples) largest = std::max(largest, s.size);
  CHECK_EQ(number(v, "max-input-size"), int64_t(largest) + 20);

  const Format& a = x->container().tracks[1].format;
  CHECK_EQ(text(a, "mime"), std::string("audio/mp4a-latm"));
  CHECK_EQ(number(a, "track-id"), int64_t(2));
  CHECK_EQ(number(a, "sample-rate"), int64_t(44100));
  CHECK_EQ(number(a, "channel-count"), int64_t(1));
  CHECK_EQ(bytes(a, "csd-0"), (std::vector<uint8_t>{0x12, 0x08}));
  CHECK_EQ(number(a, "aac-profile"), int64_t(2));
  CHECK_EQ(number(a, "profile"), int64_t(2));  // AACObjectLC
  CHECK_EQ(number(a, "durationUs"), int64_t(232199));
  // The elst (one edit from 0): no delay; the mdhd's duration is shorter than the segment.
  CHECK_EQ(number(a, "encoder-delay"), int64_t(0));
  CHECK_EQ(number(a, "encoder-padding"), int64_t(0));
  CHECK(a.find("bitrate") != nullptr);
  CHECK(a.find("width") == nullptr);
  CHECK(a.find("display-width") == nullptr);
}

TEST(media_extractor_mp4_samples) {
  auto x = open(read_file("testsrc2-sine440.mp4"));
  CHECK(x != nullptr);
  if (!x) return;
  // Before any selection: no sample.
  CHECK(x->current(nullptr, nullptr) == Extractor::Status::kEndOfStream);
  CHECK(!x->select_track(2));
  CHECK(x->select_track(0));
  std::vector<Read> video = drain(*x);
  CHECK_EQ(video.size(), size_t(5));
  // Annex B: the stream's NAL units, in order, each after 00 00 00 01.
  std::vector<std::vector<uint8_t>> got;
  for (size_t i = 0; i < video.size(); ++i) {
    CHECK_EQ(video[i].sample.time_us, int64_t(i) * 100000);
    CHECK_EQ(video[i].sample.sync, i == 0);
    CHECK(video[i].data.size() >= 4 && video[i].data[0] == 0 && video[i].data[1] == 0 && video[i].data[2] == 0 &&
          video[i].data[3] == 1);
    for (auto& n : nal_units(video[i].data)) got.push_back(std::move(n));
  }
  CHECK(got == nal_units(read_file("testsrc2-80x60.h264")));
  CHECK(x->advance() == Extractor::Status::kEndOfStream);

  // Audio: the ADTS stream's frames, 1024 samples each at 44.1 kHz.
  CHECK(x->unselect_track(0));
  CHECK(x->select_track(1));
  std::vector<Read> audio = drain(*x);
  auto frames = adts_frames(read_file("sine440-mono-44k.aac"));
  CHECK_EQ(audio.size(), frames.size());
  for (size_t i = 0; i < audio.size() && i < frames.size(); ++i) {
    CHECK(audio[i].data == frames[i]);
    CHECK_EQ(audio[i].sample.time_us, int64_t(i) * 1024 * 1000000 / 44100);
    CHECK(audio[i].sample.sync);
  }

  // Both tracks: by time, the first selected first on a tie; a track selected again starts over.
  CHECK(x->unselect_track(1));
  CHECK(x->select_track(0));
  CHECK(x->select_track(1));
  CHECK(x->select_track(1));  // already selected: nothing changes
  std::vector<Read> both = drain(*x);
  CHECK_EQ(both.size(), size_t(15));
  CHECK_EQ(both[0].track, size_t(0));
  CHECK_EQ(both[1].track, size_t(1));
  for (size_t i = 1; i < both.size(); ++i) CHECK(both[i - 1].sample.time_us <= both[i].sample.time_us);
}

TEST(media_extractor_mp4_seek) {
  auto x = open(read_file("testsrc2-sine440.mp4"));
  CHECK(x != nullptr);
  if (!x) return;
  CHECK(x->select_track(1));
  // Audio: every sample is a sync sample; times 0, 23219, 46439, 69659, 92879, 116099...
  x->seek_to(100000, SeekMode::kPreviousSync);
  CHECK_EQ(next_time(*x), int64_t(92879));
  x->seek_to(100000, SeekMode::kNextSync);
  CHECK_EQ(next_time(*x), int64_t(116099));
  x->seek_to(100000, SeekMode::kClosestSync);
  CHECK_EQ(next_time(*x), int64_t(92879));
  x->seek_to(110000, SeekMode::kClosestSync);
  CHECK_EQ(next_time(*x), int64_t(116099));
  x->seek_to(5000000, SeekMode::kPreviousSync);
  CHECK_EQ(next_time(*x), int64_t(208979));
  x->seek_to(5000000, SeekMode::kNextSync);  // past the end: the end of the stream
  CHECK(x->current(nullptr, nullptr) == Extractor::Status::kEndOfStream);
  x->seek_to(-1, SeekMode::kPreviousSync);  // no seek
  CHECK(x->current(nullptr, nullptr) == Extractor::Status::kEndOfStream);
  // Video: one sync sample (the first).
  CHECK(x->unselect_track(1));
  CHECK(x->select_track(0));
  x->seek_to(250000, SeekMode::kPreviousSync);
  CHECK_EQ(next_time(*x), int64_t(0));
  x->seek_to(250000, SeekMode::kClosestSync);
  CHECK_EQ(next_time(*x), int64_t(0));
  x->seek_to(250000, SeekMode::kNextSync);  // after the last sync sample
  CHECK(x->current(nullptr, nullptr) == Extractor::Status::kEndOfStream);
  x->seek_to(0, SeekMode::kNextSync);
  CHECK_EQ(next_time(*x), int64_t(0));
}

TEST(media_extractor_m4a_and_adts) {
  auto frames = adts_frames(read_file("sine440-mono-44k.aac"));
  CHECK_EQ(frames.size(), size_t(10));
  // An M4A with its moov first: an audio/mp4 file of one track.
  auto m4a = open(read_file("sine440-mono-44k.m4a"));
  CHECK(m4a != nullptr);
  if (!m4a) return;
  CHECK_EQ(text(m4a->container().format, "mime"), std::string("audio/mp4"));
  CHECK_EQ(m4a->track_count(), size_t(1));
  CHECK(m4a->select_track(0));
  std::vector<Read> a = drain(*m4a);
  CHECK_EQ(a.size(), frames.size());
  for (size_t i = 0; i < a.size() && i < frames.size(); ++i) CHECK(a[i].data == frames[i]);

  // The ADTS stream itself (AACExtractor): frames without their headers, of a rounded-up
  // duration (23220 µs); the reassembled ESDS's bitrates.
  auto adts = open(read_file("sine440-mono-44k.aac"));
  CHECK(adts != nullptr);
  if (!adts) return;
  CHECK_EQ(text(adts->container().format, "mime"), std::string("audio/aac-adts"));
  const Format& f = adts->container().tracks[0].format;
  CHECK_EQ(text(f, "mime"), std::string("audio/mp4a-latm"));
  CHECK_EQ(bytes(f, "csd-0"), (std::vector<uint8_t>{0x12, 0x08}));
  CHECK_EQ(number(f, "sample-rate"), int64_t(44100));
  CHECK_EQ(number(f, "channel-count"), int64_t(1));
  CHECK_EQ(number(f, "aac-profile"), int64_t(2));
  CHECK_EQ(number(f, "profile"), int64_t(2));
  CHECK_EQ(number(f, "durationUs"), int64_t(232200));
  CHECK_EQ(number(f, "track-id"), int64_t(1));
  CHECK_EQ(number(f, "bitrate"), int64_t(64000));
  CHECK(adts->select_track(0));
  std::vector<Read> b = drain(*adts);
  CHECK_EQ(b.size(), frames.size());
  for (size_t i = 0; i < b.size() && i < frames.size(); ++i) {
    CHECK(b[i].data == frames[i]);
    CHECK_EQ(b[i].sample.time_us, int64_t(i) * 23220);
  }
  adts->seek_to(30000, SeekMode::kNextSync);
  CHECK_EQ(next_time(*adts), int64_t(46440));
  adts->seek_to(30000, SeekMode::kPreviousSync);
  CHECK_EQ(next_time(*adts), int64_t(23220));
  adts->seek_to(36000, SeekMode::kClosestSync);
  CHECK_EQ(next_time(*adts), int64_t(46440));
  // Past the last frame: AACSource's ERROR_MALFORMED, an error rather than the end.
  adts->seek_to(1000000, SeekMode::kPreviousSync);
  CHECK(adts->current(nullptr, nullptr) == Extractor::Status::kError);
  CHECK(adts->advance() == Extractor::Status::kError);

  // Neither MP4 nor ADTS.
  auto source = std::make_shared<MemorySource>(read_file("testsrc2-80x60.h264"));
  Container c;
  std::string error;
  CHECK(!bridge::media::open_container(*source, c, &error));
  CHECK(!error.empty());
}

TEST(media_extractor_mp4_tables) {
  std::vector<std::vector<uint8_t>> units;
  std::vector<uint8_t> sps, pps;
  auto x = open(mux_synthetic(units, sps, pps));
  CHECK(x != nullptr);
  if (!x) return;
  CHECK_EQ(x->track_count(), size_t(1));
  const auto& t = x->container().tracks[0];
  CHECK_EQ(t.nal_length_size, uint32_t(2));
  CHECK_EQ(number(t.format, "durationUs"), int64_t(400000));
  CHECK_EQ(number(t.format, "max-input-size"), int64_t(std::max_element(units.begin(), units.end(), [](auto& p, auto& q) {
                                                          return p.size() < q.size();
                                                        })->size()) + 20);
  CHECK(x->select_track(0));
  std::vector<Read> r = drain(*x);
  CHECK_EQ(r.size(), size_t(5));
  for (size_t i = 0; i < r.size(); ++i) {
    // ctts adds a frame, the elst takes it away: 0, 100000, ...
    CHECK_EQ(r[i].sample.time_us, int64_t(i) * 100000);
    CHECK_EQ(r[i].sample.sync, i == 0 || i == 3);
    // Two-byte lengths become four-byte start codes: two bytes more per NAL unit.
    std::vector<uint8_t> expected;
    size_t at = 0;
    while (at + 2 <= units[i].size()) {
      size_t n = size_t(units[i][at] << 8 | units[i][at + 1]);
      expected.insert(expected.end(), {0, 0, 0, 1});
      expected.insert(expected.end(), units[i].begin() + long(at + 2), units[i].begin() + long(at + 2 + n));
      at += 2 + n;
    }
    CHECK(r[i].data == expected);
  }
  // Seeking on composition times shifted by the edit (300000 µs is sample 3, a sync sample).
  x->seek_to(150000, SeekMode::kNextSync);
  CHECK_EQ(next_time(*x), int64_t(300000));
  x->seek_to(250000, SeekMode::kPreviousSync);
  CHECK_EQ(next_time(*x), int64_t(0));
  // Closest sample 2 (200000), then the closest sync by decoding time: sample 3.
  x->seek_to(160000, SeekMode::kClosestSync);
  CHECK_EQ(next_time(*x), int64_t(300000));
  x->seek_to(350000, SeekMode::kNextSync);  // after the last sync sample
  CHECK(x->current(nullptr, nullptr) == Extractor::Status::kEndOfStream);
}

// MediaCodec's decoders fed from the extractor: the first picture is FFmpeg's (as in
// tests/unit/test_media_codec.cpp), the audio track gives its 10240 samples.
TEST(media_extractor_decode) {
  if (skip_without("video/avc") || skip_without("audio/mp4a-latm")) return;
  auto x = open(read_file("testsrc2-sine440.mp4"));
  CHECK(x != nullptr);
  if (!x) return;
  for (size_t track : {size_t(0), size_t(1)}) {
    const Format& f = x->container().tracks[track].format;
    bridge::media::CodecConfig config;
    config.mime = text(f, "mime");
    config.width = int32_t(number(f, "width"));
    config.height = int32_t(number(f, "height"));
    config.sample_rate = int32_t(number(f, "sample-rate"));
    config.channels = int32_t(number(f, "channel-count"));
    config.csd0 = bytes(f, "csd-0");
    config.csd1 = bytes(f, "csd-1");
    std::string error;
    auto decoder = bridge::media::Decoder::create(config, &error);
    CHECK(decoder != nullptr);
    if (!decoder) return;
    CHECK(x->select_track(track));
    std::deque<bridge::media::DecodedBuffer> out;
    for (const Read& r : drain(*x)) CHECK(decoder->queue(r.data, r.sample.time_us, r.sample.sync ? 1 : 0, out, &error));
    CHECK(decoder->queue({}, 0, bridge::media::kFlagEndOfStream, out, &error));
    CHECK(x->unselect_track(track));
    std::vector<std::vector<uint8_t>> pictures;
    size_t pcm = 0;
    for (const auto& b : out) {
      if (b.format_change || b.eos) continue;
      pictures.push_back(b.data);
      pcm += b.data.size() / 2;
    }
    if (track == 0) {
      CHECK_EQ(pictures.size(), size_t(5));
      if (!pictures.empty()) CHECK_EQ(crc32(pictures[0].data(), pictures[0].size()), 0x26f85dc8u);
    } else {
      CHECK_EQ(pcm, size_t(10240));
    }
  }
}

// MediaPlayer's and SoundPool's decoding (media_decoder.h) of AAC files: an M4A, an MP4's audio
// track, an ADTS stream; the same 10240 samples of 44.1 kHz mono.
TEST(media_decoder_aac_files) {
  if (skip_without("audio/mp4a-latm")) return;
  for (const char* name : {"sine440-mono-44k.m4a", "testsrc2-sine440.mp4", "sine440-mono-44k.aac"}) {
    bridge::media::DecodedAudio audio;
    std::string error;
    std::vector<uint8_t> file = read_file(name);
    bool ok = bridge::media::decode(file, audio, &error);
    if (!ok) std::printf("  %s : %s\n", name, error.c_str());
    CHECK(ok);
    CHECK_EQ(audio.mime, std::string("audio/mp4a-latm"));
    CHECK_EQ(audio.sample_rate, uint32_t(44100));
    CHECK_EQ(audio.channels, uint32_t(1));
    CHECK_EQ(audio.frames(), size_t(10240));
  }
  // An MP4 without an audio track: refused (ERROR_UNSUPPORTED for MediaPlayer).
  std::vector<std::vector<uint8_t>> units;
  std::vector<uint8_t> sps, pps;
  bridge::media::DecodedAudio audio;
  std::string error;
  CHECK(!bridge::media::decode(mux_synthetic(units, sps, pps), audio, &error));
  CHECK_EQ(error, std::string("aucune piste audio"));
}
