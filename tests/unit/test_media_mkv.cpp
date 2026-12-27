// Matroska and WebM (framework-bridge/media_matroska.h), by MediaExtractor, MediaCodec, MediaPlayer's
// decoder and libmediandk.
//
// Samples (tests/e2e/data/media), made once with FFmpeg 9.0.2 from those of the other tests:
//   ffmpeg -i testsrc2-sine440.mp4 -map 0 -c copy -cluster_time_limit 200 -bitexact testsrc2-sine440.mkv
//   ffmpeg -f lavfi -i "testsrc2=s=80x60:r=10:d=0.6" -f lavfi -i "aevalsrc=0.125*sin(880*PI*t):s=48000:d=0.6"
//          -vf format=yuv420p10le,setparams=range=limited:color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc
//          -c:v libvpx-vp9 -b:v 40k -g 3 -c:a libopus -b:a 24k -metadata:s:a language=fra -bitexact testsrc2-vp9-opus.webm
//   ffmpeg -f lavfi -i "testsrc2=s=80x60:r=10:d=0.3" -c:v libx265 -x265-params log-level=none -bitexact testsrc2-hevc.mkv
//   ffmpeg -i sine440-opus.opus -c copy -cluster_time_limit 100 -bitexact sine440-opus.webm
//   ffmpeg -i sine440-vorbis.ogg -c copy -live 1 -cluster_time_limit 100 -bitexact sine440-vorbis-live.webm
//   ffmpeg -i sine440-s16.flac -c copy -bitexact sine440-flac.mka
//   ffmpeg -i sine440-cbr48.mp3 -c copy -bitexact sine440-mp3.mka
// Their packets are ffprobe's (-show_entries packet=pts_time,size,flags); it takes the codec's delay off
// Opus's times, which MatroskaExtractor does not. The other files are made here, element by element; what
// is expected of them is read in MatroskaExtractor.cpp and Utils.cpp (android-17.0.0_r1).
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_decoder.h"
#include "framework-bridge/media_matroska.h"
#include "media_test.h"

using namespace media_test;

namespace {

// --- A writer of EBML -------------------------------------------------------------------------------

Bytes id_bytes(uint32_t id) { return be(id, id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1); }
Bytes vint(uint64_t v, int bytes) {
  Bytes b = be(v, bytes);
  b[0] = uint8_t(b[0] | 0x80 >> (bytes - 1));
  return b;
}
Bytes sized(uint32_t id, uint64_t size) { return id_bytes(id) + (size < 127 ? vint(size, 1) : vint(size, 8)); }
Bytes el(uint32_t id, const Bytes& body) { return sized(id, body.size()) + body; }
Bytes un(uint32_t id, uint64_t v) {
  int bytes = 1;
  while (bytes < 8 && v >> (8 * bytes)) ++bytes;
  return el(id, be(v, bytes));
}
Bytes str(uint32_t id, const std::string& s) { return el(id, ascii(s)); }
Bytes real(uint32_t id, double v) { return el(id, be(std::bit_cast<uint64_t>(v), 8)); }
Bytes unknown(uint32_t id, const Bytes& body) { return id_bytes(id) + Bytes{0xff} + body; }

constexpr uint32_t kSegment = 0x18538067, kInfo = 0x1549a966, kTracks = 0x1654ae6b, kTrack = 0xae, kCluster = 0x1f43b675, kCues = 0x1c53bb6b,
                   kSeekHead = 0x114d9b74, kVoid = 0xec, kVideo = 0xe0, kAudio = 0xe1, kPrivate = 0x63a2;

Bytes ebml(const std::string& type = "matroska") { return el(0x1a45dfa3, un(0x4286, 1) + str(0x4282, type)); }
Bytes info(double ms = 1000) { return el(kInfo, un(0x2ad7b1, 1000000) + real(0x4489, ms)); }
Bytes track(int number, int type, const std::string& codec, const Bytes& more = {}) {
  return el(kTrack, un(0xd7, uint64_t(number)) + un(0x83, uint64_t(type)) + str(0x86, codec) + more);
}
Bytes sound(double rate, int channels, int bits) { return el(kAudio, real(0xb5, rate) + un(0x9f, uint64_t(channels)) + un(0x6264, uint64_t(bits))); }
Bytes pcm_track(int number = 1, const Bytes& more = {}) { return track(number, 2, "A_PCM/INT/LIT", sound(8000, 1, 16) + more); }
Bytes picture(int width = 64, int height = 48, const Bytes& more = {}) {
  return el(kVideo, un(0xb0, uint64_t(width)) + un(0xba, uint64_t(height)) + more);
}
Bytes block_body(int number, int time, uint8_t flags, const Bytes& data) { return vint(uint64_t(number), 1) + be(uint16_t(time), 2) + Bytes{flags} + data; }
Bytes simple(int number, int time, const Bytes& data, uint8_t flags = 0x80) { return el(0xa3, block_body(number, time, flags, data)); }
Bytes group(int number, int time, const Bytes& data, const Bytes& more = {}) { return el(0xa0, el(0xa1, block_body(number, time, 0, data)) + more); }
Bytes cluster(uint64_t time, const Bytes& blocks) { return el(kCluster, un(0xe7, time) + blocks); }
Bytes file(const Bytes& tracks, const Bytes& clusters, double ms = 1000) {
  return ebml() + el(kSegment, info(ms) + el(kTracks, tracks) + clusters);
}

// One with a SeekHead and Cues behind the clusters: (time, track, cluster, block).
struct Cue {
  uint64_t time;
  int track;
  size_t cluster;
  uint64_t block;
};
Bytes cued_file(const Bytes& tracks, const std::vector<Bytes>& clusters, const std::vector<Cue>& cues, bool with_seek_head = true) {
  // Of a constant size.
  const auto seek_head = [](uint64_t at) { return el(kSeekHead, el(0x4dbb, un(0x53ab, kCues) + el(0x53ac, be(at, 8)))); };
  const Bytes head = info() + el(kTracks, tracks);
  size_t at = (with_seek_head ? seek_head(0).size() : 0) + head.size();
  std::vector<size_t> positions;
  Bytes all;
  for (const Bytes& c : clusters) {
    positions.push_back(at + all.size());
    all = all + c;
  }
  Bytes points;
  for (const Cue& c : cues) {
    points = points + el(0xbb, un(0xb3, c.time) + el(0xb7, un(0xf7, uint64_t(c.track)) + un(0xf1, positions[c.cluster]) +
                                                              (c.block == 1 ? Bytes() : un(0x5378, c.block))));
  }
  return ebml() + el(kSegment, (with_seek_head ? seek_head(at + all.size()) : Bytes()) + head + all + el(kCues, points));
}

std::unique_ptr<Extractor> selected(Bytes bytes, std::vector<size_t> tracks = {0}) {
  auto x = open(std::move(bytes));
  if (!x) throw test::Failure("fichier refusé");
  for (size_t t : tracks) CHECK(x->select_track(t));
  return x;
}
size_t track_count(Bytes bytes) {
  auto x = open(std::move(bytes));
  return x ? x->track_count() : 99;
}
std::vector<int64_t> times(const std::vector<Got>& got) {
  std::vector<int64_t> t;
  for (const Got& g : got) t.push_back(g.time_us);
  return t;
}
std::vector<Got> read_all(Bytes bytes, std::vector<size_t> tracks = {0}) { return drain(*selected(std::move(bytes), std::move(tracks))); }
const Format& format_of(const Extractor& x, size_t i = 0) { return x.container().tracks[i].format; }

using Times = std::vector<int64_t>;

struct Packet {
  int ms;
  size_t size;
  bool key = true;
};
void check_packets(const std::vector<Got>& got, const std::vector<Packet>& want, size_t more = 0) {
  CHECK_EQ(got.size(), want.size());
  for (size_t i = 0; i < want.size(); ++i) {
    CHECK_EQ(got[i].time_us, int64_t(want[i].ms) * 1000);
    CHECK_EQ(got[i].bytes.size(), want[i].size + more);
    CHECK_EQ(got[i].sync, want[i].key);
  }
}

}  // namespace

// --- Files of FFmpeg --------------------------------------------------------------------------------

TEST(media_mkv_avc_aac) {
  auto x = selected(read_file("testsrc2-sine440.mkv"));
  const Container& c = x->container();
  CHECK_EQ(c.extractor, std::string("MatroskaExtractor"));
  CHECK_EQ(text(c.format, "mime"), std::string("video/x-matroska"));
  CHECK_EQ(c.tracks.size(), size_t(2));
  auto mp4 = open(read_file("testsrc2-sine440.mp4"));
  const Format &video = format_of(*x), &audio = format_of(*x, 1);
  CHECK_EQ(text(video, "mime"), std::string("video/avc"));
  CHECK_EQ(number(video, "width"), int64_t(80));
  CHECK_EQ(number(video, "height"), int64_t(60));
  CHECK_EQ(number(video, "durationUs"), int64_t(500000));
  CHECK_EQ(number(video, "track-id"), int64_t(1));
  CHECK_EQ(text(video, "language"), std::string("und"));
  CHECK_EQ(number(video, "max-input-size"), int64_t(kNone));
  CHECK_EQ(number(video, "frame-rate"), int64_t(kNone));
  // The configuration and the samples are the MP4's.
  for (const char* key : {"csd-0", "csd-1"}) CHECK(!buffer(video, key).empty() && buffer(video, key) == buffer(format_of(*mp4), key));
  for (const char* key : {"profile", "level"}) CHECK_EQ(number(video, key), number(format_of(*mp4), key));
  CHECK_EQ(text(audio, "mime"), std::string("audio/mp4a-latm"));
  CHECK(buffer(audio, "csd-0") == buffer(format_of(*mp4, 1), "csd-0"));
  CHECK_EQ(number(audio, "profile"), int64_t(2));
  CHECK_EQ(number(audio, "bitrate"), int64_t(64000));
  CHECK_EQ(number(audio, "max-bitrate"), int64_t(64000));
  CHECK_EQ(number(audio, "sample-rate"), int64_t(44100));
  CHECK_EQ(number(audio, "channel-count"), int64_t(1));
  CHECK_EQ(number(audio, "track-id"), int64_t(2));

  const auto pictures = drain(*x);
  check_packets(pictures, {{0, 1893}, {100, 114, false}, {200, 90, false}, {300, 68, false}, {400, 65, false}});
  CHECK(mp4->select_track(0));
  const auto same = drain(*mp4);
  for (size_t i = 0; i < 5; ++i) CHECK(pictures[i].bytes == same[i].bytes);
  check_packets(read_all(read_file("testsrc2-sine440.mkv"), {1}),
                {{0, 209}, {23, 203}, {46, 120}, {70, 132}, {93, 150}, {116, 128}, {139, 133}, {163, 121}, {186, 124}, {209, 127}});
  // Both: by time, the first selected on a tie.
  const auto both = read_all(read_file("testsrc2-sine440.mkv"), {0, 1});
  CHECK_EQ(both.size(), size_t(15));
  CHECK(both[0].track == 0 && both[1].track == 1 && both[6].time_us == 100000);
  for (size_t i = 1; i < both.size(); ++i) CHECK(both[i].time_us >= both[i - 1].time_us);

  // One cue, at 0: the pictures go back to it, and the sound is looked for from there, whatever the mode.
  for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
    x = selected(read_file("testsrc2-sine440.mkv"));
    CHECK_EQ(seek(*x, 250000, mode), int64_t(0));
    x = selected(read_file("testsrc2-sine440.mkv"), {1});
    CHECK_EQ(seek(*x, 100000, mode), int64_t(116000));
    CHECK_EQ(seek(*x, 116000, mode), int64_t(116000));
    CHECK_EQ(seek(*x, 0, mode), int64_t(0));
    CHECK_EQ(seek(*x, 209001, mode), int64_t(kNone));
    CHECK_EQ(seek(*x, 46000, mode), int64_t(46000));
    CHECK_EQ(drain(*x).size(), size_t(8));
  }
}

TEST(media_mkv_vp9_opus) {
  auto x = selected(read_file("testsrc2-vp9-opus.webm"));
  CHECK_EQ(text(x->container().format, "mime"), std::string("video/webm"));
  const Format &video = format_of(*x), &audio = format_of(*x, 1);
  CHECK_EQ(text(video, "mime"), std::string("video/x-vnd.on2.vp9"));
  // No CodecPrivate: from the first frame, of profile 2, 10 bits and 4:2:0.
  CHECK(buffer(video, "csd-0") == (Bytes{1, 1, 2, 3, 1, 10, 4, 1, 3}));
  CHECK_EQ(number(video, "profile"), int64_t(0x1000));  // VP9Profile2HDR, for its transfer
  CHECK_EQ(number(video, "level"), int64_t(kNone));
  CHECK_EQ(number(video, "color-standard"), int64_t(6));
  CHECK_EQ(number(video, "color-transfer"), int64_t(6));
  CHECK_EQ(number(video, "color-range"), int64_t(2));
  CHECK(video.find("hdr-static-info") == nullptr);
  CHECK_EQ(number(video, "durationUs"), int64_t(608000));
  CHECK_EQ(text(audio, "mime"), std::string("audio/opus"));
  CHECK_EQ(text(audio, "language"), std::string("fra"));
  CHECK_EQ(buffer(audio, "csd-0").size(), size_t(19));
  CHECK(buffer(audio, "csd-1") == (Bytes{0xa0, 0x2e, 0x63, 0, 0, 0, 0, 0}));     // 6.5 ms
  CHECK(buffer(audio, "csd-2") == (Bytes{0, 0xb4, 0xc4, 0x04, 0, 0, 0, 0}));     // 80 ms
  CHECK_EQ(number(audio, "sample-rate"), int64_t(48000));
  check_packets(drain(*x), {{0, 1350}, {100, 107, false}, {200, 44, false}, {300, 1346}, {400, 53, false}, {500, 100, false}});
  // One cluster, and cues at 0 and 300 ms that give a CueRelativePosition but no CueBlockNumber: the search
  // starts at the first block of the cluster, whose key picture is found.
  for (int64_t time : {299000, 380000, 5000000}) CHECK_EQ(seek(*x, time, SeekMode::kNextSync), int64_t(0));
  CHECK_EQ(drain(*x).size(), size_t(6));
  x = selected(read_file("testsrc2-vp9-opus.webm"), {1});
  CHECK_EQ(drain(*x).size(), size_t(31));
  CHECK_EQ(seek(*x, 250000, SeekMode::kPreviousSync), int64_t(261000));
  CHECK_EQ(seek(*x, 400000, SeekMode::kPreviousSync), int64_t(401000));

  const Decoded d = play_file(read_file("testsrc2-vp9-opus.webm"), 1);
  CHECK(d.ok);
  CHECK_EQ(d.pcm.size(), size_t(31 * 960 - 312));
  CHECK(std::fabs(fit_sine(d.pcm, 48000, 1, 0, 2000, 28000).amplitude - 4096) < 60);
}

TEST(media_mkv_hevc) {
  auto x = selected(read_file("testsrc2-hevc.mkv"));
  const Format& f = format_of(*x);
  CHECK_EQ(text(f, "mime"), std::string("video/hevc"));
  CHECK_EQ(number(f, "profile"), int64_t(1));
  CHECK_EQ(number(f, "level"), int64_t(1));  // main tier, level 1
  const Bytes csd = buffer(f, "csd-0");
  CHECK(csd.size() > 100 && be32_at(csd, 0) == 1 && (csd[4] >> 1 & 0x3f) == 32);  // a VPS first
  const auto got = drain(*x);
  check_packets(got, {{0, 897}, {200, 87, false}, {100, 49, false}});
  for (const Got& g : got) CHECK_EQ(be32_at(g.bytes, 0), 1u);
}

TEST(media_mkv_opus) {
  // The packets of the Ogg they come from, but for the times: of the blocks, in milliseconds.
  const auto ogg = read_all(read_file("sine440-opus.opus"));
  auto x = selected(read_file("sine440-opus.webm"));
  const auto got = drain(*x);
  CHECK_EQ(got.size(), size_t(26));
  for (size_t i = 0; i < 26; ++i) {
    CHECK(got[i].bytes == ogg[i].bytes);
    CHECK_EQ(got[i].time_us, i == 0 ? int64_t(0) : int64_t(i) * 20000 + 1000);
  }
  CHECK(buffer(format_of(*x), "csd-0") == buffer(ogg.empty() ? Format() : format_of(*selected(read_file("sine440-opus.opus"))), "csd-0"));
  CHECK_EQ(number(format_of(*x), "durationUs"), int64_t(508000));
  // Sound alone: the cues are not used, and the pre-roll only decides whether to go back to the start.
  for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
    CHECK_EQ(seek(*x, 250000, mode), int64_t(261000));
    CHECK_EQ(seek(*x, 80000, mode), int64_t(0));
    CHECK_EQ(seek(*x, 81000, mode), int64_t(81000));
    CHECK_EQ(seek(*x, 502000, mode), int64_t(kNone));
  }
  const Decoded d = play_file(read_file("sine440-opus.webm")), whole = play_file(read_file("sine440-opus.opus"));
  CHECK(d.ok && d.pcm == whole.pcm);
  CHECK_EQ(d.pcm.size(), size_t(24648));
}

TEST(media_mkv_vorbis_live) {
  // Neither duration nor cues.
  const auto ogg = read_all(read_file("sine440-vorbis.ogg"));
  auto x = selected(read_file("sine440-vorbis-live.webm"));
  const Format f = format_of(*x), g = format_of(*selected(read_file("sine440-vorbis.ogg")));
  CHECK(buffer(f, "csd-0") == buffer(g, "csd-0"));
  CHECK(buffer(f, "csd-1") == buffer(g, "csd-1"));
  CHECK_EQ(number(f, "durationUs"), int64_t(0));  // (-1 + 500) / 1000
  CHECK_EQ(number(f, "bits-per-sample"), int64_t(32));  // FFmpeg's BitDepth
  const auto got = drain(*x);
  CHECK_EQ(got.size(), ogg.size());
  for (size_t i = 0; i < got.size(); ++i) {
    CHECK(Bytes(got[i].bytes.begin(), got[i].bytes.end() - 4) == Bytes(ogg[i].bytes.begin(), ogg[i].bytes.end() - 4));
    CHECK_EQ(be32_at(got[i].bytes, got[i].bytes.size() - 4), 0xffffffffu);
  }
  CHECK_EQ(got[3].time_us, int64_t(39000));
  // Clusters at 0, 86, 179, 271...: the first block from the time on.
  CHECK_EQ(seek(*x, 250000, SeekMode::kPreviousSync), int64_t(271000));
  CHECK_EQ(seek(*x, 1, SeekMode::kPreviousSync), int64_t(3000));
  CHECK_EQ(seek(*x, 481000, SeekMode::kPreviousSync), int64_t(kNone));
  // On the first block of a cluster: that block comes twice, as from MatroskaExtractor.
  CHECK_EQ(seek(*x, 86000, SeekMode::kPreviousSync), int64_t(86000));
  auto rest = drain(*x);
  CHECK(rest[0].time_us == 86000 && rest[1].time_us == 86000 && rest[2].time_us == 109000);
  CHECK(rest[0].bytes == rest[1].bytes);
  // The end is not cut: nothing says where it is.
  const Decoded d = play_file(read_file("sine440-vorbis-live.webm"));
  CHECK(d.ok);
  CHECK(d.pcm.size() >= 22050);

  // With a duration, the samples left behind each packet. In whole milliseconds: the last packet starts at the
  // sample 21056 (ffprobe on the Ogg), at 480 ms by its block, and 20 ms of it are kept.
  Bytes blocks;
  for (size_t i = 0; i < got.size(); ++i) blocks = blocks + simple(1, int(got[i].time_us / 1000), Bytes(got[i].bytes.begin(), got[i].bytes.end() - 4));
  const Bytes csd0 = buffer(f, "csd-0"), csd1 = buffer(f, "csd-1");
  const Bytes comment = Bytes{3} + ascii("vorbis") + Bytes(9);
  const Bytes headers = Bytes{2, uint8_t(csd0.size()), uint8_t(comment.size())} + csd0 + comment + csd1;
  const Bytes timed = file(track(1, 2, "A_VORBIS", el(kPrivate, headers) + sound(44100, 1, 0)), cluster(0, blocks), 500);
  const auto counted = read_all(timed);
  CHECK_EQ(be32_at(counted[0].bytes, counted[0].bytes.size() - 4), uint32_t(0x22560000));                      // 22050
  CHECK_EQ(be32_at(counted[3].bytes, counted[3].bytes.size() - 4), uint32_t(0x6a4f0000));                      // 461 ms: 20330
  const Decoded cut = play_file(timed);
  CHECK_EQ(cut.pcm.size(), size_t(21056 + 882));
  const Fit fit = fit_sine(cut.pcm, 44100, 1, 0, 1000, 21000);
  std::printf("  amplitude %.1f, reste %.4f\n", fit.amplitude, fit.residue);
  CHECK(std::fabs(fit.amplitude - 4096) < 60);
}

TEST(media_mkv_flac_mp3) {
  auto x = selected(read_file("sine440-flac.mka"));
  const Format& f = format_of(*x);
  CHECK_EQ(text(f, "mime"), std::string("audio/flac"));
  CHECK_EQ(number(f, "max-input-size"), int64_t(2276));  // STREAMINFO's largest frame
  CHECK_EQ(number(f, "bits-per-sample"), int64_t(16));
  CHECK_EQ(buffer(f, "csd-0").size(), size_t(42));
  check_packets(drain(*x), {{0, 2272}, {93, 2276}, {186, 2274}, {279, 1551}});
  const Decoded d = play_file(read_file("sine440-flac.mka"));
  CHECK_EQ(d.pcm.size(), size_t(14994 * 2));
  CHECK(d.pcm == play_file(read_file("sine440-s16.flac")).pcm);

  // MP3: the frames again, cut by their headers; they count their own time, and are no sync samples.
  x = selected(read_file("sine440-mp3.mka"));
  CHECK_EQ(text(format_of(*x), "mime"), std::string("audio/mpeg"));
  const auto got = drain(*x), mp3 = read_all(read_file("sine440-cbr48.mp3"));
  CHECK_EQ(got.size(), size_t(21));
  int64_t time = 0;
  for (size_t i = 0; i < got.size(); ++i) {
    CHECK(got[i].bytes == mp3[i].bytes);
    CHECK_EQ(got[i].time_us, time);
    CHECK(!got[i].sync);
    time += int64_t(got[i].bytes.size()) * 8000 / 48;
  }
  // A seek starts again from the time of the block.
  CHECK_EQ(seek(*x, 100000, SeekMode::kPreviousSync), int64_t(104000));
  CHECK(drain(*x)[1].time_us == 104000 + 156 * 8000 / 48);
  const Decoded sound = play_file(read_file("sine440-mp3.mka"));
  CHECK_EQ(sound.pcm.size(), play_file(read_file("sine440-cbr48.mp3")).pcm.size());
}

// --- Blocks -----------------------------------------------------------------------------------------

TEST(media_mkv_blocks) {
  const Bytes a = ascii("aaaa"), b = ascii("bb"), c = ascii("cccccc");
  const auto blocks = [](const Bytes& bytes) { return read_all(file(pcm_track(), cluster(0, bytes))); };
  // The laces: every frame at the time of the block.
  const Bytes xiph = simple(1, 5, Bytes{2, 4, 2} + a + b + c, 0x82), fixed = simple(1, 5, Bytes{2} + a + a + a, 0x84);
  auto got = blocks(xiph);
  CHECK_EQ(got.size(), size_t(3));
  CHECK(got[0].bytes == a && got[1].bytes == b && got[2].bytes == c);
  CHECK(times(got) == (Times{5000, 5000, 5000}));
  got = blocks(fixed);
  CHECK(got.size() == 3 && got[2].bytes == a);
  // EBML: 4, then two less, then what is left; and the example of RFC 9559 (800, 500, 1000).
  got = blocks(simple(1, 5, Bytes{2, 0x84, 0x80 | (63 - 2)} + a + b + c, 0x86));
  CHECK(got.size() == 3 && got[0].bytes == a && got[1].bytes == b && got[2].bytes == c);
  got = blocks(simple(1, 0, Bytes{2, 0x43, 0x20, 0x5e, 0xd3} + Bytes(800, 1) + Bytes(500, 2) + Bytes(1000, 3), 0x86));
  CHECK(got.size() == 3 && got[0].bytes == Bytes(800, 1) && got[1].bytes == Bytes(500, 2) && got[2].bytes == Bytes(1000, 3));
  // Xiph sizes of 255 and more.
  got = blocks(simple(1, 0, Bytes{2, 255, 0, 255, 45} + Bytes(255, 1) + Bytes(300, 2) + Bytes(9, 3), 0x82));
  CHECK(got.size() == 3 && got[0].bytes.size() == 255 && got[1].bytes == Bytes(300, 2) && got[2].bytes.size() == 9);
  // A lace of one.
  got = blocks(simple(1, 0, Bytes{0} + a, 0x82));
  CHECK(got.size() == 1 && got[0].bytes == a);
  // Broken ones end the track; the block before them is given.
  for (const Bytes& bad : std::vector<Bytes>{
           simple(1, 6, Bytes{2, 4, 200} + a, 0x82), simple(1, 6, Bytes{2, 255, 255}, 0x82), simple(1, 6, Bytes{2} + a + ascii("b"), 0x84),
           simple(1, 6, Bytes{2, 0x84, 0x80} + a, 0x86), simple(1, 6, Bytes{1, 0x80} + a, 0x86), simple(1, 6, Bytes{1, 0} + a, 0x86),
           simple(1, 6, Bytes{2, 0x81, 0x01, 0, 0, 0, 0, 0, 0, 0} + a, 0x86), simple(1, 6, Bytes{255}, 0x84), simple(1, 6, {}, 0x82), simple(1, 6, {}),
           el(0xa3, {0x81, 0}), el(0xa3, {0, 0, 0, 0, 1}), sized(0xa3, 1000) + Bytes(20, 1), unknown(0xa3, a), Bytes{0xa3}, Bytes{0x08, 0x81, 1}}) {
    got = blocks(simple(1, 0, a) + bad + simple(1, 9, a));
    CHECK_EQ(got.size(), size_t(1));
  }

  // Groups: a key block refers to no other one. Unknown elements are passed over.
  got = blocks(group(1, 0, a, un(0x9b, 10)) + el(kVoid, Bytes(300)) + group(1, 1, b, el(0xfb, {0xff})) + el(0xa0, un(0x9b, 1)) + el(0x5854, c) + simple(1, 2, c, 0));
  CHECK_EQ(got.size(), size_t(3));
  CHECK(got[0].sync && !got[1].sync && !got[2].sync);
  // Times: relative to the cluster's, negative too, in the Info's ticks.
  const Bytes tracks = el(kTracks, pcm_track());
  got = read_all(ebml() + el(kSegment, el(kInfo, un(0x2ad7b1, 1000)) + tracks + cluster(5000, simple(1, -1000, a) + simple(1, 32767, a) + simple(1, -32768, a))));
  CHECK(times(got) == (Times{4000, 37767, -27767}));  // -27768000 + 500, cut towards zero
  got = read_all(ebml() + el(kSegment, el(kInfo, un(0x2ad7b1, 333)) + tracks + cluster(1, simple(1, 0, a) + simple(1, 1, a) + simple(1, 4, a))));
  CHECK(times(got) == (Times{0, 1, 2}));  // 333, 666, 1665 ns: (ns + 500) / 1000
  got = read_all(ebml() + el(kSegment, info() + tracks + cluster(UINT64_MAX >> 1, simple(1, 0, a))));
  CHECK(times(got) == (Times{INT64_MAX / 1000 + 1}));  // rounded

  // Clusters: without blocks, without a time, with elements between them, of unknown size.
  const Bytes one = simple(1, 0, a);
  CHECK(times(read_all(file(pcm_track(), cluster(1, {}) + el(kVoid, Bytes(9)) + cluster(2, one) + el(0x1254c367, a) + cluster(3, one)))) == (Times{2000, 3000}));
  CHECK(times(read_all(file(pcm_track(), cluster(2, one) + el(kCluster, one) + cluster(3, one)))) == (Times{2000}));
  const Bytes open_ended = unknown(kCluster, un(0xe7, 1) + one) + unknown(kCluster, un(0xe7, 2) + one) + el(kCues, {}) + cluster(3, one);
  CHECK(times(read_all(file(pcm_track(), open_ended))) == (Times{1000, 2000, 3000}));
  CHECK(times(read_all(ebml() + unknown(kSegment, info() + tracks + open_ended))) == (Times{1000, 2000, 3000}));
  // Longer than the file: up to its end.
  CHECK(times(read_all(ebml() + sized(kSegment, 1u << 30) + info() + tracks + sized(kCluster, 1u << 20) + un(0xe7, 7) + one + one)) == (Times{7000, 7000}));

  // A thousand blocks of another track, and the sound is over.
  const auto far = [&](size_t others) {
    Bytes bytes = simple(1, 0, a);
    for (size_t i = 0; i < others; ++i) {
      const Bytes other = simple(2, 1, b);
      bytes.insert(bytes.end(), other.begin(), other.end());
    }
    return read_all(file(pcm_track() + pcm_track(2), cluster(0, bytes + simple(1, 2, a)))).size();
  };
  CHECK_EQ(far(999), size_t(2));
  CHECK_EQ(far(1000), size_t(1));
}

TEST(media_mkv_frames) {
  const auto frames = [](const Bytes& tracks, const Bytes& blocks) { return read_all(file(tracks, cluster(0, blocks))); };
  // The header stripped from every frame of a lace; no other compression is undone.
  const auto packed = [](int algorithm, const Bytes& settings) {
    return el(0x6d80, el(0x6240, el(0x5034, un(0x4254, uint64_t(algorithm)) + el(0x4255, settings))));
  };
  auto got = frames(pcm_track(1, packed(3, {7, 8})), simple(1, 0, Bytes{1} + ascii("abcd"), 0x84));
  CHECK(got.size() == 2 && got[0].bytes == (Bytes{7, 8, 'a', 'b'}) && got[1].bytes == (Bytes{7, 8, 'c', 'd'}));
  got = frames(pcm_track(1, packed(0, {7, 8})), simple(1, 0, ascii("abcd")));
  CHECK(got.size() == 1 && got[0].bytes == ascii("abcd"));

  // Big-endian samples of 16 bits, and those of 24 as they are.
  const auto pcm = [](int bits) { return track(1, 2, "A_PCM/INT/BIG", sound(8000, 1, bits)); };
  got = frames(pcm(16), simple(1, 0, {1, 2, 3, 4, 5}));
  CHECK(got[0].bytes == (Bytes{2, 1, 4, 3, 5}));
  got = frames(pcm(24), simple(1, 0, {1, 2, 3}));
  CHECK(got[0].bytes == (Bytes{1, 2, 3}));

  // H.264 behind lengths of 1, 2 and 4 bytes; an empty unit, or bytes left over, are an error.
  const Bytes avcc = {1, 66, 0, 10, 0xfc, 0xe1, 0, 4, 0x67, 66, 0, 10, 1, 0, 2, 0x68, 1};
  const auto avc = [&](int length_size) {
    Bytes c = avcc;
    c[4] = uint8_t(0xfc | (length_size - 1));
    return track(1, 1, "V_MPEG4/ISO/AVC", el(kPrivate, c) + picture());
  };
  const Bytes units = {0, 0, 0, 1, 9, 9, 0, 0, 0, 1, 5};
  CHECK(frames(avc(1), simple(1, 0, {2, 9, 9, 1, 5}))[0].bytes == units);
  CHECK(frames(avc(2), simple(1, 0, {0, 2, 9, 9, 0, 1, 5}))[0].bytes == units);
  CHECK(frames(avc(4), simple(1, 0, {0, 0, 0, 2, 9, 9, 0, 0, 0, 1, 5}))[0].bytes == units);
  for (const Bytes& bad : std::vector<Bytes>{{0, 0}, {0, 2, 9}, {0, 1, 9, 0}, {0, 1, 9, 0, 0}, {255, 255, 1}}) {
    auto x = selected(file(avc(2), cluster(0, simple(1, 0, {0, 1, 5}) + simple(1, 1, bad) + simple(1, 2, {0, 1, 5}))));
    CHECK(x->advance() == Extractor::Status::kError);
    CHECK_EQ(seek(*x, 0, SeekMode::kPreviousSync), int64_t(0));
  }
  // An avcC too short for the size: the track cannot start, and its format cannot be had.
  auto x = open(file(track(1, 1, "V_MPEG4/ISO/AVC", el(kPrivate, {1, 2, 3}) + picture()), {}));
  CHECK_EQ(x->track_count(), size_t(1));
  CHECK(!x->container().tracks[0].format_valid);
  CHECK(!x->select_track(0));

  // MP3 frames across those of the file, behind what is not MP3.
  const auto mp3 = read_all(read_file("sine440-cbr48.mp3"));
  Bytes stream = Bytes(11, 0x55);
  for (size_t i = 0; i < 6; ++i) stream = stream + mp3[i].bytes;
  const auto cut = [&](size_t size) {
    Bytes blocks;
    for (size_t at = 0; at < stream.size(); at += size) {
      blocks = blocks + simple(1, int(at / 10), Bytes(stream.begin() + long(at), stream.begin() + long(std::min(stream.size(), at + size))));
    }
    return file(track(1, 2, "A_MPEG/L3", sound(44100, 1, 0)), cluster(0, blocks));
  };
  // Where a cut leaves less than 4 bytes of a header, these are lost (mp3FrameRead).
  for (size_t size : {5000, 400, 90, 55}) {
    got = read_all(cut(size));
    CHECK_EQ(got.size(), size_t(6));
    for (size_t i = 0; i < 6; ++i) CHECK(got[i].bytes == mp3[i].bytes);
  }
  CHECK(!open(file(track(1, 2, "A_MPEG/L3", sound(44100, 1, 0)), cluster(0, simple(1, 0, Bytes(500)))))->select_track(0));
}

// --- Seeking ----------------------------------------------------------------------------------------

TEST(media_mkv_seek) {
  // Pictures every 100 ms, a key one every 400, and sound at 10 ms behind each; clusters of 300 ms.
  std::vector<Bytes> clusters;
  for (int c = 0; c < 4; ++c) {
    Bytes blocks;
    for (int i = 0; i < 3; ++i) {
      const int n = c * 3 + i;
      blocks = blocks + simple(1, i * 100, {uint8_t(n)}, n % 4 == 0 ? 0x80 : 0) + simple(2, i * 100 + 10, {uint8_t(100 + n)});
    }
    clusters.push_back(cluster(uint64_t(c) * 300, blocks));
  }
  const Bytes tracks = track(1, 1, "V_VP8", picture()) + pcm_track(2);
  // Keys: 0 (cluster 0, block 1), 400 (cluster 1, block 3), 800 (cluster 2, block 5).
  const std::vector<Cue> cues = {{0, 1, 0, 1}, {400, 1, 1, 3}, {800, 1, 2, 5}};
  const Bytes with = cued_file(tracks, clusters, cues), headless = cued_file(tracks, clusters, cues, false);
  Bytes joined;
  for (const Bytes& c : clusters) joined = joined + c;
  Bytes open_ended;
  for (const Bytes& c : clusters) open_ended = open_ended + unknown(kCluster, Bytes(c.begin() + (c[4] == 1 ? 12 : 5), c.end()));
  const Bytes without = file(tracks, joined), live = ebml() + unknown(kSegment, info() + el(kTracks, tracks) + open_ended);
  CHECK(times(read_all(live, {1})) == times(read_all(with, {1})));

  struct Want {
    int64_t time, video, sound, video_without;
  };
  for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
    for (const Want& w : {Want{0, 0, 10, 0}, Want{399, 0, 410, 400}, Want{400, 400, 410, 400}, Want{401, 400, 410, 800}, Want{799, 400, 810, 800},
                          Want{800, 800, 810, 800}, Want{1100, 800, 1110, kNone}, Want{5000, 800, kNone, kNone}}) {
      const auto us = [](int64_t ms) { return ms == kNone ? int64_t(kNone) : ms * 1000; };
      auto x = selected(with);
      CHECK_EQ(seek(*x, w.time * 1000, mode), us(w.video));
      x = selected(with, {1});
      CHECK_EQ(seek(*x, w.time * 1000, mode), us(w.sound));
      // Without a SeekHead the cues are not looked at (nor found behind the clusters).
      for (const Bytes& bytes : {headless, without, live}) {
        x = selected(bytes);
        CHECK_EQ(seek(*x, w.time * 1000, mode), us(w.video_without));
        x = selected(bytes, {1});
        CHECK_EQ(seek(*x, w.time * 1000, mode), us(w.sound));
      }
    }
  }
  // The pre-roll of an Opus track is taken off for all.
  const Bytes opus_head = ascii("OpusHead") + Bytes{1, 1, 0, 0, 0x80, 0xbb, 0, 0, 0, 0, 0};
  const Bytes opus = track(3, 2, "A_OPUS", el(kPrivate, opus_head) + un(0x56aa, 6500000) + un(0x56bb, 80000000) + sound(48000, 1, 0));
  {
    auto y = selected(cued_file(tracks + opus, clusters, cues));
    for (const auto& [time, want] : {std::pair(80, 0), {479, 0}, {480, 400}, {879, 400}, {880, 800}}) {
      CHECK_EQ(seek(*y, time * 1000, SeekMode::kNextSync), int64_t(want) * 1000);
    }
  }
  // It goes on from there, and from the start again.
  auto x = selected(with);
  CHECK_EQ(seek(*x, 850000, SeekMode::kClosestSync), int64_t(800000));
  CHECK(times(drain(*x)) == (Times{800000, 900000, 1000000, 1100000}));
  CHECK_EQ(seek(*x, 0, SeekMode::kClosestSync), int64_t(0));
  CHECK_EQ(drain(*x).size(), size_t(12));
  // A time out of proportion changes nothing: the next sample comes.
  CHECK_EQ(seek(*x, 0, SeekMode::kClosestSync), int64_t(0));
  CHECK_EQ(seek(*x, INT64_MAX, SeekMode::kClosestSync), int64_t(100000));

  // Cues of the sound alone, or of nothing: as without them. Cues that lead nowhere: the end.
  for (const auto& other : std::vector<std::vector<Cue>>{{{0, 2, 0, 2}, {300, 2, 1, 2}}, {}}) {
    x = selected(cued_file(tracks, clusters, other));
    CHECK_EQ(seek(*x, 401000, SeekMode::kPreviousSync), int64_t(800000));
  }
  Bytes astray = cued_file(tracks, clusters, {{400, 1, 1, 3}});
  astray[astray.size() - 5]++;  // CueClusterPosition's last byte
  x = selected(astray);
  CHECK_EQ(seek(*x, 401000, SeekMode::kPreviousSync), int64_t(kNone));
  CHECK_EQ(seek(*x, 0, SeekMode::kPreviousSync), int64_t(0));
  x = selected(cued_file(tracks, clusters, {{400, 1, 1, 100000}}));
  CHECK_EQ(seek(*x, 401000, SeekMode::kPreviousSync), int64_t(800000));  // from the next cluster on
  // A block far into its cluster.
  Bytes long_one = simple(1, 0, {1});
  for (int i = 1; i < 3000; ++i) long_one = long_one + simple(i == 2500 ? 1 : 2, i, {uint8_t(i)});
  x = selected(cued_file(tracks, {cluster(0, long_one)}, {{0, 1, 0, 1}, {2500, 1, 0, 2501}}));
  CHECK_EQ(seek(*x, 2600000, SeekMode::kPreviousSync), int64_t(2500000));
}

// --- Formats ----------------------------------------------------------------------------------------

namespace {
Format one_format(const Bytes& track_entry, const Bytes& first = {}) {
  auto x = open(file(track_entry, cluster(0, first.empty() ? Bytes() : simple(1, 0, first))));
  if (!x || x->track_count() != 1) throw test::Failure("une piste attendue");
  return x->container().tracks[0].format;
}
}  // namespace

TEST(media_mkv_video_formats) {
  const auto video = [](const std::string& codec, const Bytes& codec_private = {}, const Bytes& more = {}) {
    return track(1, 1, codec, (codec_private.empty() ? Bytes() : el(kPrivate, codec_private)) + picture(64, 48, more));
  };
  CHECK_EQ(text(one_format(video("V_VP8")), "mime"), std::string("video/x-vnd.on2.vp8"));
  CHECK_EQ(text(one_format(video("V_MJPEG")), "mime"), std::string("video/x-motion-jpeg"));
  Format f = one_format(video("V_AV1", {0x81, 0x04, 0x4c, 0}));
  CHECK_EQ(text(f, "mime"), std::string("video/av01"));
  CHECK_EQ(number(f, "profile"), int64_t(2));  // AV1ProfileMain10
  CHECK_EQ(number(f, "level"), int64_t(0x10));  // AV1Level3
  CHECK(buffer(f, "csd-0") == (Bytes{0x81, 0x04, 0x4c, 0}));
  f = one_format(video("V_VP9", {1, 1, 0, 2, 1, 31, 3, 1, 8}));
  CHECK_EQ(number(f, "profile"), int64_t(1));
  CHECK_EQ(number(f, "level"), int64_t(0x20));  // VP9Level31
  // A first frame that is not a VP9 key frame: no csd, but the track stays.
  CHECK(one_format(video("V_VP9"), {0x12, 0x34}).find("csd-0") == nullptr);
  CHECK(buffer(one_format(video("V_VP9"), {0x82, 0x49, 0x83, 0x42, 0x20, 0}), "csd-0") == (Bytes{1, 1, 0, 3, 1, 8, 4, 1, 3}));

  // Sizes and what they are shown as.
  f = one_format(video("V_VP8", {}, un(0x54b0, 100) + un(0x54ba, 50)));
  CHECK(number(f, "display-width") == 100 && number(f, "display-height") == 50);
  f = one_format(video("V_VP8", {}, un(0x54b0, 16) + un(0x54ba, 9) + un(0x54b2, 3)));
  CHECK(number(f, "display-width") == 85 && number(f, "display-height") == 48);
  f = one_format(video("V_VP8", {}, un(0x54b0, 1) + un(0x54ba, 1) + un(0x54b2, 1)));
  CHECK(number(f, "display-width") == 64 && number(f, "display-height") == 64);
  CHECK_EQ(number(one_format(video("V_VP8", {}, un(0x54b0, 1) + un(0x54ba, 1) + un(0x54b2, 4))), "display-width"), int64_t(kNone));
  CHECK_EQ(number(one_format(video("V_VP8")), "display-width"), int64_t(kNone));

  // Colours: full range, BT.709; then HDR10's metadata.
  f = one_format(video("V_VP8", {}, el(0x55b0, un(0x55b1, 1) + un(0x55bb, 1) + un(0x55ba, 13) + un(0x55b9, 2))));
  CHECK(number(f, "color-standard") == 1 && number(f, "color-transfer") == 2 && number(f, "color-range") == 1);
  f = one_format(video("V_VP8", {}, el(0x55b0, un(0x55b9, 1))));
  CHECK(number(f, "color-range") == 2 && number(f, "color-standard") == kNone && number(f, "color-transfer") == kNone);
  Bytes points;
  const double coordinates[] = {0.68, 0.32, 0.265, 0.69, 0.15, 0.06, 0.3127, 0.329};
  for (uint32_t i = 0; i < 8; ++i) points = points + real(0x55d1 + i, coordinates[i]);
  const Bytes hdr = el(0x55b0, un(0x55bc, 1000) + un(0x55bd, 400) + un(0x55bb, 9) + un(0x55b1, 9) +
                                   el(0x55d0, points + real(0x55d9, 1000) + real(0x55da, 0.005)));
  f = one_format(video("V_VP9", {1, 1, 2}, hdr));
  const auto le16 = [](std::vector<int> values) {
    Bytes b;
    for (int v : values) b.push_back(uint8_t(v)), b.push_back(uint8_t(v >> 8));
    return b;
  };
  CHECK(buffer(f, "hdr-static-info") == Bytes{0} + le16({34000, 16000, 13250, 34500, 7500, 3000, 15635, 16450, 1000, 50, 1000, 400}));
  CHECK_EQ(number(f, "profile"), int64_t(0x1000));  // for the metadata alone, without a transfer
  CHECK_EQ(number(f, "color-standard"), int64_t(6));

  // H.264 without its avcC: from the parameter sets of the first frame, which then stays as it is.
  const Bytes h264 = read_file("testsrc2-80x60.h264");
  auto x = selected(file(video("V_MPEG4/ISO/AVC"), cluster(0, simple(1, 0, h264))));
  f = format_of(*x);
  auto mp4 = open(read_file("testsrc2-sine440.mp4"));
  CHECK_EQ(number(f, "width"), int64_t(80));
  CHECK_EQ(number(f, "height"), int64_t(60));
  CHECK(buffer(f, "csd-0") == buffer(format_of(*mp4), "csd-0"));
  CHECK(buffer(f, "csd-1") == buffer(format_of(*mp4), "csd-1"));
  CHECK(drain(*x)[0].bytes == h264);
  const Bytes fourcc = Bytes(16) + ascii("H264");
  CHECK_EQ(text(one_format(video("V_MS/VFW/FOURCC", fourcc), h264), "mime"), std::string("video/avc"));
  CHECK_EQ(track_count(file(video("V_MPEG4/ISO/AVC"), cluster(0, simple(1, 0, {1, 2, 3})))), size_t(0));

  // MPEG-4 and MPEG-2, with their configuration or from the first frame.
  const Bytes vos = {0, 0, 1, 0xb0, 0xf3, 0, 0, 1, 0xb5, 9}, vop = {0, 0, 1, 0xb6, 1, 2};
  for (const Format& g : {one_format(video("V_MPEG4/ISO/ASP", vos)), one_format(video("V_MPEG4/ISO/ASP"), vos + vop)}) {
    CHECK_EQ(text(g, "mime"), std::string("video/mp4v-es"));
    CHECK(buffer(g, "csd-0") == vos);
    CHECK(number(g, "profile") == 0x8000 && number(g, "level") == 0x10);  // Advanced Simple, level 3
    CHECK_EQ(number(g, "bitrate"), int64_t(64000));
  }
  CHECK_EQ(text(one_format(video("V_MS/VFW/FOURCC", Bytes(16) + ascii("XVID")), vos + vop), "mime"), std::string("video/xvid"));
  CHECK_EQ(text(one_format(video("V_MS/VFW/FOURCC", Bytes(16) + ascii("DIV3")), vos + vop), "mime"), std::string("video/divx3"));
  const Bytes sequence = {0, 0, 1, 0xb3, 4, 5, 6}, pictures = {0, 0, 1, 0xb8, 1, 2};
  f = one_format(video("V_MPEG2"), Bytes{9, 9} + sequence + pictures);
  CHECK(text(f, "mime") == "video/mpeg2" && buffer(f, "csd-0") == sequence);
  CHECK_EQ(text(one_format(video("V_MPEG1", sequence)), "mime"), std::string("video/mpeg2"));

  // Left out: other codecs, no configuration, no size.
  for (const Bytes& t : {video("V_THEORA"), video("V_MPEGH/ISO/HEVC"), video("V_MPEG2"), video("V_MPEG4/ISO/ASP"), video("V_MS/VFW/FOURCC", Bytes(19)),
                         video("V_MS/VFW/FOURCC", Bytes(16) + ascii("MJPG")), track(1, 1, "V_VP8"), track(1, 17, "S_TEXT/UTF8"), track(1, 2, "V_VP8")}) {
    CHECK_EQ(track_count(file(t, cluster(0, simple(1, 0, {1, 2, 3, 4, 5, 6})))), size_t(0));
  }
}

TEST(media_mkv_audio_formats) {
  const auto audio = [](const std::string& codec, const Bytes& codec_private = {}, const Bytes& more = sound(48000, 2, 16)) {
    return track(1, 2, codec, (codec_private.empty() ? Bytes() : el(kPrivate, codec_private)) + more);
  };
  Format f = one_format(audio("A_PCM/INT/BIG", {}, sound(22050.7, 2, 16) + str(0x22b59c, "french")));
  CHECK(text(f, "mime") == "audio/raw" && number(f, "pcm-big-endian") == 1 && number(f, "bits-per-sample") == 16);
  CHECK(number(f, "sample-rate") == 22050 && number(f, "channel-count") == 2 && text(f, "language") == "fre");
  CHECK_EQ(number(f, "durationUs"), int64_t(1000000));
  // What Matroska says when the file does not: 8000 Hz, one channel. Without a language, no key.
  f = one_format(audio("A_PCM/INT/LIT", {}, {}));
  CHECK(number(f, "sample-rate") == 8000 && number(f, "channel-count") == 1 && number(f, "bits-per-sample") == 0);
  CHECK(f.find("language") == nullptr);
  CHECK_EQ(text(one_format(audio("A_MPEG/L2")), "mime"), std::string("audio/mpeg-L2"));
  f = one_format(audio("A_FLAC", ascii("fLaC")));
  CHECK_EQ(number(f, "max-input-size"), int64_t(65536));
  // A_MS/ACM: a WAVEFORMATEX, long enough for its format.
  const auto acm = [&](int id, size_t size) {
    Bytes wave(size);
    wave[0] = uint8_t(id), wave[1] = uint8_t(id >> 8);
    wave[12] = 0x34, wave[13] = 0x12;
    return audio("A_MS/ACM", wave);
  };
  CHECK_EQ(text(one_format(acm(1, 18)), "mime"), std::string("audio/raw"));
  CHECK_EQ(text(one_format(acm(0x55, 30)), "mime"), std::string("audio/mpeg"));
  f = one_format(acm(2, 50));
  CHECK(text(f, "mime") == "audio/x-adpcm-ms" && buffer(f, "csd-0") == (Bytes{0x34, 0x12, 0, 0}));
  CHECK_EQ(buffer(one_format(acm(0x161, 28)), "csd-0").size(), size_t(28));
  // An encrypted one: its key's identifier.
  f = one_format(audio("A_PCM/INT/LIT", {}, el(0x6d80, el(0x6240, un(0x5033, 1) + el(0x5035, un(0x47e1, 5) + el(0x47e2, {1, 2, 3}))))));
  CHECK(buffer(f, "crypto-key") == (Bytes{1, 2, 3}));
  // No rate: the format cannot be had.
  CHECK(!open(file(audio("A_PCM/INT/LIT", {}, sound(0, 1, 16)), {}))->container().tracks[0].format_valid);
  for (const Bytes& t : {audio("A_AC3"), audio("A_AAC", {0x12}), audio("A_AAC/MPEG4/LC"), audio("A_VORBIS"), audio("A_VORBIS", {2, 1, 1, 1, 3, 4}),
                         audio("A_VORBIS", {2, 1, 1, 1, 3}), audio("A_VORBIS", {2, 255, 255, 255}), audio("A_MS/ACM", Bytes(17)), acm(2, 49), acm(0x55, 29),
                         acm(0x2000, 60)}) {
    CHECK_EQ(track_count(file(t, {})), size_t(0));
  }
  // The tracks left out are not counted.
  auto x = open(file(track(5, 17, "S_TEXT/UTF8") + track(6, 2, "A_AC3") + pcm_track(7) + pcm_track(9), cluster(0, simple(9, 3, {1, 1}) + simple(7, 4, {2, 2}))));
  CHECK_EQ(x->track_count(), size_t(2));
  CHECK_EQ(number(format_of(*x, 1), "track-id"), int64_t(2));
  CHECK(x->select_track(1));
  CHECK(times(drain(*x)) == (Times{3000}));
}

// --- Broken and hostile files -----------------------------------------------------------------------

TEST(media_mkv_headers) {
  const Bytes body = info() + el(kTracks, pcm_track()) + cluster(0, simple(1, 0, {1, 2}));
  const auto with = [&](const Bytes& header) { return header + el(kSegment, body); };
  CHECK_EQ(track_count(with(ebml())), size_t(1));
  CHECK_EQ(text(open(with(ebml("webm")))->container().format, "mime"), std::string("video/webm"));
  CHECK_EQ(track_count(ebml() + el(kVoid, Bytes(50)) + el(kSegment, body)), size_t(1));
  // Not EBML.
  for (const Bytes& bad : {Bytes{0x1a, 0x45, 0xdf, 0xa3}, el(0x1a45dfa3, {}), el(0x1a45dfa3, un(0x4286, 1)), ebml(""), unknown(0x1a45dfa3, str(0x4282, "webm")),
                           el(0x1a45dfa3, str(0x4282, "webm") + un(0x42f2, 5)), el(0x1a45dfa3, str(0x4282, "webm") + un(0x42f3, 9)),
                           el(0x1a45dfa3, str(0x4282, "webm") + Bytes{0x42, 0x86, 0x84, 1})}) {
    CHECK(!open(with(bad)));
  }
  // EBML, but no Segment that can be read: no track.
  const Bytes tracks = el(kTracks, pcm_track());
  const auto deep = [](int depth) {
    Bytes b;
    for (int i = 0; i < depth; ++i) b = el(kTrack, b);
    return b;
  };
  for (const Bytes& bad : std::vector<Bytes>{
           ebml(), ebml() + Bytes(100), ebml() + el(kSegment, {}), ebml() + el(kSegment, info()), ebml() + el(kSegment, tracks),
           ebml() + el(kSegment, el(kInfo, un(0x2ad7b1, 0)) + tracks), ebml() + el(kSegment, el(kInfo, el(0x4489, {1, 2, 3})) + tracks),
           ebml() + el(kSegment, info() + cluster(0, simple(1, 0, {1})) + tracks), ebml() + el(kSegment, unknown(kInfo, {}) + tracks),
           ebml() + el(kSegment, info() + sized(kTracks, 5000) + pcm_track()), ebml() + el(kSegment, info() + sized(kTracks, uint64_t(1) << 55) + pcm_track()),
           ebml() + el(kSegment, info() + el(kTracks, sized(kTrack, 5000) + pcm_track())), ebml() + el(kSegment, info() + el(kTracks, unknown(kTrack, {}))),
           ebml() + el(kSegment, info() + el(kTracks, track(0, 2, "A_PCM/INT/LIT"))), ebml() + el(kSegment, info() + el(kTracks, el(kTrack, el(0xd7, Bytes(9, 1))))),
           ebml() + el(kSegment, info() + el(kTracks, track(1, 2, "A_PCM/INT/LIT", el(kAudio, sized(0xb5, 100))))),
           ebml() + el(kSegment, info() + el(kTracks, pcm_track(1, el(0x6d80, el(0x6240, el(0x5034, un(0x4254, 3) + el(0x4255, Bytes(1025))))))))}) {
    CHECK_EQ(track_count(bad), size_t(0));
  }
  CHECK_EQ(track_count(ebml() + el(kSegment, info() + el(kTracks, deep(500)))), size_t(0));
}

TEST(media_mkv_hostile) {
  const auto start = std::chrono::steady_clock::now();
  std::mt19937 random(440);
  size_t samples = 0, opened = 0;
  const auto walk = [&](const Bytes& bytes) {
    auto x = open(bytes);
    if (!x) return;
    ++opened;
    for (size_t t = 0; t < std::min<size_t>(x->track_count(), 3); ++t) x->select_track(t);
    samples += drain(*x).size();
    for (int64_t time : {int64_t(0), int64_t(250000), int64_t(1) << (random() % 63), INT64_MAX}) {
      seek(*x, time, SeekMode(random() % 3));
      Got g;
      for (int i = 0; i < 3 && x->advance() == Extractor::Status::kOk; ++i) current(*x);
    }
  };
  std::vector<Bytes> files;
  for (const char* name : {"testsrc2-sine440.mkv", "testsrc2-vp9-opus.webm", "testsrc2-hevc.mkv", "sine440-opus.webm", "sine440-vorbis-live.webm",
                           "sine440-flac.mka", "sine440-mp3.mka"}) {
    files.push_back(read_file(name));
  }
  // Cut everywhere: what is whole is read.
  for (const Bytes& f : files) {
    for (size_t size = 0; size < f.size(); size += size < 1200 ? 1 : 37) walk(Bytes(f.begin(), f.begin() + long(size)));
  }
  // Bytes changed, more of them where the headers are.
  for (int round = 0; round < 6000; ++round) {
    Bytes b = files[random() % files.size()];
    const size_t within = round % 2 ? 800 : b.size();
    for (int i = 0; i < 1 + round % 8; ++i) b[random() % within] = uint8_t(round % 3 ? random() : random() % 2 * 255);
    walk(b);
  }
  // Noise and zeros behind a good header.
  for (int round = 0; round < 60; ++round) {
    Bytes noise(20000);
    if (round % 3) for (uint8_t& v : noise) v = uint8_t(random());
    walk(ebml() + (round % 2 ? unknown(kSegment, info() + el(kTracks, pcm_track()) + unknown(kCluster, un(0xe7, 0) + noise)) : el(kSegment, noise)));
  }
  std::printf("  %zu ouverts, %zu échantillons, %lld ms\n", opened, samples, static_cast<long long>(ms_since(start)));
  CHECK(opened > 3000 && samples > 10000);
  CHECK(ms_since(start) < 40000);

  // Megabytes made to take long: nothing but tiny elements, empty clusters, blocks of another track, one-byte frames behind
  // a header, a thousand tracks to look for, sizes that lie.
  const auto repeated = [](const Bytes& unit, size_t bytes) {
    Bytes out;
    out.reserve(bytes + unit.size());
    while (out.size() < bytes) out.insert(out.end(), unit.begin(), unit.end());
    return out;
  };
  Bytes many;
  for (int i = 0; i < 1000; ++i) many = many + track(1, 1, "V_VP9", picture());
  const Bytes strip = el(0x6d80, el(0x6240, el(0x5034, un(0x4254, 3) + el(0x4255, Bytes(1024, 7)))));
  constexpr size_t kBig = 4 << 20;
  const Bytes emptied = cluster(0, repeated(repeated({kVoid, 0x80}, 8000) + simple(2, 0, {1}), kBig));
  const Bytes point = el(0xb7, un(0xf7, 1) + un(0xf1, 1));
  const Bytes crowded = ebml() + el(kSegment, el(kSeekHead, {}) + el(kCues, el(0xbb, un(0xb3, 1) + repeated(point, kBig))) + info() +
                                                  el(kTracks, pcm_track() + many) + cluster(0, simple(1, 0, {1})));
  const std::pair<const char*, Bytes> slow[] = {
      {"éléments vides", file(pcm_track(), unknown(kCluster, un(0xe7, 0) + repeated({kVoid, 0x80}, kBig)))},
      {"éléments vides de tête", ebml() + el(kSegment, repeated({kVoid, 0x80}, kBig))},
      {"groupes vides", file(pcm_track(), repeated(cluster(0, {}), kBig))},
      {"blocs d'une autre piste", file(pcm_track(), cluster(0, repeated(simple(2, 0, {1}), kBig)))},
      {"en-tête retiré", file(pcm_track(1, strip), cluster(0, repeated(simple(1, 0, {1}), kBig / 8)))},
      {"mille pistes", file(many, cluster(0, repeated(simple(2, 0, {1}), kBig)))},
      {"mille pistes, éléments vides", file(many, emptied)},
      {"mille positions", crowded},
      {"grande image", file(many, cluster(0, simple(1, 0, Bytes(kBig, 1))))},
      {"MP3 sans trame", file(track(1, 2, "A_MPEG/L3", sound(44100, 1, 0)), cluster(0, repeated(simple(1, 0, {0xff}), kBig)))},
      {"index", ebml() + el(kSegment, el(kCues, repeated(el(0xbb, el(0xb7, {})), kBig)) + info() + el(kTracks, pcm_track()))},
      {"pistes sans fin", ebml() + el(kSegment, info() + el(kTracks, repeated(pcm_track(), kBig)))},
  };
  // Numbers of channels and rates out of proportion, to the decoders too.
  bridge::media::DecodedAudio decoded;
  std::string error;
  const Bytes opus_head = ascii("OpusHead") + Bytes{1, 255, 0, 0, 0x80, 0xbb, 0, 0, 0, 0, 0};
  for (const auto& [codec, codec_private] : {std::pair<const char*, Bytes>{"A_PCM/INT/LIT", {}}, {"A_PCM/INT/BIG", {}}, {"A_MPEG/L3", {}}, {"A_OPUS", opus_head},
                                             {"A_OPUS", {}}, {"A_FLAC", ascii("fLaC")}, {"A_AAC", {0x12, 0x10}}}) {
    for (uint64_t channels : {uint64_t(0), uint64_t(255), uint64_t(65537), uint64_t(INT32_MAX), UINT64_MAX}) {
      for (double rate : {1.0, 48000.0, 2147483647.0, 1e300, -1.0, double(NAN)}) {
        for (uint64_t bits : {0, 1, 24, 32, 65535}) {
          const Bytes bytes = file(track(1, 2, codec, (codec_private.empty() ? Bytes() : el(kPrivate, codec_private)) +
                                                          el(kAudio, real(0xb5, rate) + un(0x9f, channels) + un(0x6264, bits))),
                                   cluster(0, simple(1, 0, Bytes(100, 0xfc))));
          walk(bytes);
          bridge::media::decode(bytes, decoded, &error);
          CHECK(decoded.pcm.size() < 100000);
        }
      }
    }
  }
  for (const auto& [name, bytes] : slow) {
    const auto from = std::chrono::steady_clock::now();
    auto x = open(bytes);
    CHECK(x != nullptr);
    if (x->track_count() > 0 && x->select_track(0)) {
      drain(*x);
      seek(*x, 500000, SeekMode::kPreviousSync);
    }
    std::printf("  %s : %lld ms\n", name, static_cast<long long>(ms_since(from)));
    CHECK(ms_since(from) < 5000);
  }
}

// --- What an application hears ------------------------------------------------------------------------

TEST(media_mkv_player) {
  bridge::media::DecodedAudio decoded;
  std::string error;
  struct Case {
    const char *file, *mime;
    int64_t duration;
  };
  for (const Case& c : {Case{"sine440-opus.webm", "audio/opus", 508000}, Case{"sine440-vorbis-live.webm", "audio/vorbis", 0},
                        Case{"sine440-flac.mka", "audio/flac", 340000}, Case{"sine440-mp3.mka", "audio/mpeg", 548000}}) {
    CHECK(bridge::media::decode(read_file(c.file), decoded, &error));
    const Decoded d = play_file(read_file(c.file));
    CHECK(decoded.pcm == d.pcm);
    CHECK_EQ(int32_t(decoded.sample_rate), d.rate);
    CHECK_EQ(decoded.mime, std::string(c.mime));
    CHECK_EQ(decoded.duration_us.value_or(-1), c.duration);
  }
  // PCM of both orders, from a file made here.
  for (const bool big : {false, true}) {
    const Bytes samples = big ? Bytes{1, 2, 3, 4} : Bytes{2, 1, 4, 3};
    CHECK(bridge::media::decode(file(track(1, 2, big ? "A_PCM/INT/BIG" : "A_PCM/INT/LIT", sound(8000, 1, 16)), cluster(0, simple(1, 0, samples))), decoded, &error));
    CHECK(decoded.pcm == (std::vector<int16_t>{0x102, 0x304}));
  }
  CHECK(!bridge::media::decode(ebml(), decoded, &error));
  NdkProcess process;
  process.write("sine440-opus.webm", read_file("sine440-opus.webm"));
  const Decoded d = ndk_play("sine440-opus.webm");
  CHECK(d.ended);
  CHECK(d.pcm == play_file(read_file("sine440-opus.webm")).pcm);
}
