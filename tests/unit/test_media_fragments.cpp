// Fragmented MP4 (framework-bridge/media_fragments.h): the moof boxes MPEG4Extractor reads, by
// MediaExtractor, MediaCodec, MediaPlayer's decoder and libmediandk.
//
// Samples (tests/e2e/data/media), made once with FFmpeg 9.0.2 from two others, the same packets:
//   ffmpeg -i sine440-delay.m4a -c copy -bitexact -movflags empty_moov+default_base_moof+global_sidx
//          -frag_duration 100000 -f mp4 sine440-frag-sidx.m4a
//   ffmpeg -i testsrc2-sine440.mp4 -c copy -bitexact -movflags empty_moov -frag_duration 200000 -f mp4
//          testsrc2-sine440-frag.mp4
// The first has five fragments of 5, 5, 5, 5 and 3 AAC frames, a sidx in front of them, defaults in
// each tfhd, and offsets from the moof; the second three fragments of two tracks (the last without
// sound), offsets from the tfhd's base, and no sidx. Their packets' sizes and times are ffprobe's
// (-show_entries packet=stream_index,pts,size,pos,flags). What a seek leads to was worked out from the
// sidx's bytes by AOSP's formulas, apart from this code. The other fragments are made by the test.
#include <array>
#include <random>

#include "framework-bridge/media_decoder.h"
#include "framework-bridge/media_fragments.h"
#include "media_test.h"

using namespace media_test;

namespace {

constexpr char kSound[] = "sine440-frag-sidx.m4a", kBoth[] = "testsrc2-sine440-frag.mp4";
constexpr int kSoundSizes[] = {194, 206, 131, 121, 135, 152, 128, 105, 156, 121, 150, 172, 169, 101, 142, 135, 132, 142, 130, 142, 150, 115, 154};
constexpr uint32_t kPreviousEnd = 5 * 1024;

// The ftyp and the moov of the sound file, its trex with that default duration.
Bytes moov(uint32_t trex_duration = 0) {
  const Bytes file = read_file(kSound);
  Bytes head(file.begin(), file.begin() + long(find_box(file, "sidx")));
  set_be32(head, find_box(head, "trex") + 20, trex_duration);
  return head;
}
Bytes tfhd(uint32_t flags, const Bytes& rest = {}, uint32_t track = 1) { return box("tfhd", be(flags, 4) + be(track, 4) + rest); }
Bytes trun(uint32_t flags, uint32_t count, const Bytes& rest = {}) { return box("trun", be(flags, 4) + be(count, 4) + rest); }
Bytes moof(const Bytes& traf) { return box("moof", box("mfhd", be(0, 8)) + box("traf", traf)); }
Bytes counting(size_t n) {
  Bytes b;
  for (size_t i = 0; i < n; ++i) b.push_back(uint8_t(i));
  return b;
}

// Whether the track is there and its first fragment read; then its samples.
struct Read {
  bool selected = false, error = false;
  std::vector<Got> samples;
};
Read read(const Bytes& file) {
  Read r;
  auto x = open(file);
  if (!x) throw test::Failure("fichier refusé");
  r.selected = x->select_track(0);
  if (!r.selected) return r;
  r.samples = drain(*x);
  const Sample* s = nullptr;
  r.error = x->current(nullptr, &s) == Extractor::Status::kError;
  return r;
}
std::vector<int64_t> times(const Read& r) {
  std::vector<int64_t> t;
  for (const Got& g : r.samples) t.push_back(g.time_us);
  return t;
}
int64_t us(int64_t ticks) { return ticks * 1000000 / 44100; }

}  // namespace

TEST(media_fragments_sound) {
  auto x = open(read_file(kSound));
  CHECK(x != nullptr);
  CHECK_EQ(text(x->container().format, "mime"), std::string("audio/mp4"));
  CHECK_EQ(x->track_count(), size_t(1));
  const Format& f = x->container().tracks[0].format;
  CHECK_EQ(text(f, "mime"), std::string("audio/mp4a-latm"));
  CHECK_EQ(number(f, "max-input-size"), int64_t(131072 + 13107));  // no size in the moov: 128 KiB and a tenth
  CHECK_EQ(number(f, "durationUs"), us(23074));  // the sidx's: 4 * 5120 + 2594
  CHECK_EQ(number(f, "encoder-delay"), int64_t(kNone));
  CHECK_EQ(x->container().duration_us(), us(23074));

  // The packets of the file it was made from.
  auto y = open(read_file("sine440-delay.m4a"));
  CHECK(x->select_track(0) && y->select_track(0));
  const auto got = drain(*x), whole = drain(*y);
  CHECK_EQ(got.size(), size_t(23));
  CHECK_EQ(whole.size(), size_t(23));
  for (size_t i = 0; i < 23; ++i) {
    CHECK_EQ(got[i].bytes.size(), size_t(kSoundSizes[i]));
    CHECK(got[i].bytes == whole[i].bytes);
    CHECK_EQ(got[i].time_us, us(int64_t(i) * 1024));
    CHECK_EQ(got[i].sync, i % 5 == 0);  // the first of each fragment, though all are
  }
  CHECK(x->advance() == Extractor::Status::kEndOfStream);
  CHECK(x->unselect_track(0));
  CHECK(x->select_track(0));  // from the start again
  CHECK_EQ(drain(*x).size(), size_t(23));
}

TEST(media_fragments_seek) {
  auto x = open(read_file(kSound));
  CHECK(x->select_track(0));
  // Four segments of 116099 us and one of 58820. A segment's time comes back in ticks, cut down
  // twice: 116099 us are 5119 ticks, 116077 us.
  const int64_t starts[] = {0, 116077, 232176, 348276, 464376};
  for (int64_t i = 0; i < 5; ++i) {
    CHECK_EQ(uint32_t(uint64_t(i * 116099) * 44100 / 1000000) * int64_t(1000000) / 44100, starts[i]);
  }
  struct Case {
    int64_t time, previous, next, closest;
  };
  for (const Case& c : {
           Case{0, 0, 0, 0},
           Case{1, starts[0], starts[1], starts[0]},
           Case{58049, starts[0], starts[1], starts[0]},
           Case{58050, starts[0], starts[1], starts[1]},
           Case{116098, starts[0], starts[1], starts[1]},
           Case{116099, starts[1], starts[1], starts[1]},  // the very start of the second
           Case{250000, starts[2], starts[3], starts[2]},
           Case{464396, starts[4], starts[4], starts[4]},
           Case{470000, starts[4], kNone, starts[4]},  // after the last segment: the mfra, no sample
           Case{523000, starts[4], kNone, kNone},
           Case{5000000, kNone, kNone, kNone},
       }) {
    CHECK_EQ(seek(*x, c.time, SeekMode::kPreviousSync), c.previous);
    CHECK_EQ(seek(*x, c.time, SeekMode::kNextSync), c.next);
    CHECK_EQ(seek(*x, c.time, SeekMode::kClosestSync), c.closest);
  }
  CHECK(x->current(nullptr, nullptr) == Extractor::Status::kEndOfStream);
  // From the third segment to the end: the last thirteen packets.
  CHECK_EQ(seek(*x, 250000, SeekMode::kPreviousSync), starts[2]);
  const auto rest = drain(*x);
  CHECK_EQ(rest.size(), size_t(13));
  for (size_t i = 0; i < rest.size(); ++i) CHECK_EQ(rest[i].bytes.size(), size_t(kSoundSizes[10 + i]));

  // Without the mfra the last segment ends with the file: nothing to read there, an error.
  Bytes cut = read_file(kSound);
  cut.resize(find_box(cut, "mfra"));
  x = open(cut);
  CHECK(x->select_track(0));
  x->seek_to(5000000, SeekMode::kPreviousSync);
  CHECK(x->current(nullptr, nullptr) == Extractor::Status::kError);
  CHECK_EQ(seek(*x, 0, SeekMode::kPreviousSync), int64_t(0));  // another seek goes on
  // Without a sidx every seek goes to the start.
  Bytes bare = read_file(kSound);
  const Bytes skip = ascii("free");
  std::copy(skip.begin(), skip.end(), bare.begin() + long(find_box(bare, "sidx") + 4));
  x = open(bare);
  CHECK_EQ(number(x->container().tracks[0].format, "durationUs"), int64_t(kNone));
  CHECK_EQ(x->container().duration_us(), int64_t(-1));
  CHECK(x->select_track(0));
  for (int64_t time : {int64_t(0), int64_t(250000), int64_t(5000000), INT64_MAX}) {
    for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) CHECK_EQ(seek(*x, time, mode), int64_t(0));
  }
}

TEST(media_fragments_two_tracks) {
  auto x = open(read_file(kBoth));
  CHECK(x != nullptr);
  CHECK_EQ(text(x->container().format, "mime"), std::string("video/mp4"));
  CHECK_EQ(x->track_count(), size_t(2));
  CHECK_EQ(number(x->container().tracks[0].format, "max-input-size"), int64_t(5 * 4 * 192 + 384));  // 80x60: macroblocks * 192
  CHECK_EQ(number(x->container().tracks[0].format, "frame-count"), int64_t(kNone));
  CHECK(x->select_track(0) && x->select_track(1));
  const auto got = drain(*x);
  auto y = open(read_file("testsrc2-sine440.mp4"));
  CHECK(y->select_track(0) && y->select_track(1));
  const auto whole = drain(*y);
  CHECK_EQ(got.size(), size_t(15));
  CHECK_EQ(whole.size(), size_t(15));
  int pictures = 0;
  for (size_t i = 0; i < 15; ++i) {
    CHECK_EQ(got[i].track, whole[i].track);
    CHECK_EQ(got[i].time_us, whole[i].time_us);
    CHECK(got[i].bytes == whole[i].bytes);  // Annex B for the pictures
    // Fragments of 2, 2 and 1 pictures, of 9 and 1 frames of sound: the first of each is sync.
    if (got[i].track == 0) CHECK_EQ(got[i].sync, pictures++ % 2 == 0);
  }
  for (int64_t time : {int64_t(0), int64_t(250000)}) {
    CHECK_EQ(seek(*x, time, SeekMode::kClosestSync), int64_t(0));
    CHECK_EQ(drain(*x).size(), size_t(15));
  }
}

// The boxes FFmpeg does not write that way.
TEST(media_fragments_boxes) {
  const Bytes data = counting(200);
  const auto file = [&](const Bytes& traf, uint32_t trex = 1024) { return moov(trex) + moof(traf) + box("mdat", data); };
  // Where the mdat's bytes are from the moof, for the traf given.
  const auto at = [](const Bytes& traf) { return uint32_t(moof(traf).size() + 8); };

  // Two runs: the second goes on where the first ended; sizes of their own, durations of the trex.
  Bytes traf = tfhd(0x20000) + trun(0x201, 2, be(0, 4) + be(10, 4) + be(20, 4)) + trun(0x200, 1, be(30, 4));
  set_be32(traf, 16 + 16, at(traf));
  Read r = read(file(traf));
  CHECK_EQ(times(r), (std::vector<int64_t>{0, us(1024), us(2048)}));
  CHECK(r.samples[0].bytes == Bytes(data.begin(), data.begin() + 10));
  CHECK(r.samples[1].bytes == Bytes(data.begin() + 10, data.begin() + 30));
  CHECK(r.samples[2].bytes == Bytes(data.begin() + 30, data.begin() + 60));
  CHECK(r.samples[0].sync && !r.samples[1].sync && !r.samples[2].sync);
  CHECK(!r.error);

  // All four of a sample's fields, the first's flags apart; composition offsets below zero and above.
  traf = tfhd(0x20000) + trun(0x01000000 | 0xB01, 2, be(0, 4) + be(100, 4) + be(5, 4) + be(uint32_t(-50), 4) + be(200, 4) + be(6, 4) + be(300, 4));
  set_be32(traf, 16 + 16, at(traf));
  r = read(file(traf, 0));
  CHECK_EQ(times(r), (std::vector<int64_t>{-us(50), us(400)}));
  CHECK_EQ(r.samples[1].bytes[0], uint8_t(5));

  // The tfhd's defaults, before the trex's; they hold for the next fragment, whose tfhd has none.
  const auto defaults = [&](const Bytes& head, uint32_t offset) { return head + trun(0x1, 3, be(offset, 4)); };
  const Bytes given = tfhd(0x20038, be(441, 4) + be(7, 4) + be(0, 4)), none = tfhd(0x20000);
  const Bytes first = moof(defaults(given, at(defaults(given, 0)))) + box("mdat", data);
  r = read(moov(1024) + first + moof(defaults(none, at(defaults(none, 0)))) + box("mdat", data));
  CHECK_EQ(times(r), (std::vector<int64_t>{0, us(441), us(882), us(1323), us(1323 + 1024), us(1323 + 2048)}));
  for (const Got& g : r.samples) CHECK_EQ(g.bytes.size(), size_t(7));
  CHECK(r.samples[3].sync && r.samples[3].bytes[0] == 0);

  // A base of its own (from the start of the file), and another track's traf looked over. The tfdt
  // is not looked at.
  const Bytes other = box("traf", tfhd(0x20038, be(1, 4) + be(1, 4) + be(0, 4), 2) + trun(0x1, 5, be(0, 4)));
  const Bytes own = tfhd(0x1 | 0x10, be(moov().size() + 3, 8) + be(4, 4)) + box("tfdt", be(0, 4) + be(999999, 4)) + trun(0x1, 1, be(5, 4));
  const Bytes both = moov(10) + box("moof", box("mfhd", be(0, 8)) + other + box("traf", own)) + box("mdat", data);
  r = read(both);
  CHECK_EQ(times(r), (std::vector<int64_t>{0}));
  CHECK(r.samples[0].bytes == Bytes(both.begin() + long(moov().size()) + 8, both.begin() + long(moov().size()) + 12));

  // A box of 64 bits between two fragments; a fragment without the track ends it, whatever follows.
  const Bytes wide = be(1, 4) + ascii("mdat") + be(16 + data.size(), 8) + data;
  const Bytes strange = box("moof", box("mfhd", be(0, 8)) + other);
  CHECK_EQ(read(moov() + first + wide + first).samples.size(), size_t(6));
  CHECK_EQ(read(moov() + first + strange + first).samples.size(), size_t(3));
  // A box to the end of the file hides what is behind it.
  CHECK_EQ(read(moov() + first + be(0, 4) + ascii("free") + first).samples.size(), size_t(3));
  // An mdat first: no fragmented file, and the moov has no samples.
  r = read(moov() + box("mdat", data) + first);
  CHECK(r.selected && r.samples.empty() && !r.error);
  // The moov's end is not the file's: a sidx that is broken stops the reading there.
  CHECK(read(moov() + box("sidx", Bytes(12)) + first).samples.empty());

  // The mehd's duration, in the movie's timescale (1000).
  Bytes head = moov();
  const size_t mvex = find_box(head, "mvex"), whole = find_box(head, "moov");
  const Bytes mehd = box("mehd", be(0, 4) + be(1500, 4));
  head.insert(head.begin() + long(mvex) + 8, mehd.begin(), mehd.end());
  for (size_t b : {mvex, whole}) set_be32(head, b, be32_at(head, b) + uint32_t(mehd.size()));
  const uint32_t scale = be32_at(head, find_box(head, "mvhd") + 20);
  CHECK_EQ(open(head + first)->container().duration_us(), int64_t(1500) * 1000000 / scale);
}

// An edit list shifts the times of a fragmented file too, and what a seek looks for.
TEST(media_fragments_edit_list) {
  Bytes file = read_file(kSound);
  const Bytes edts = box("edts", box("elst", be(0, 4) + be(1, 4) + be(0, 4) + be(1024, 4) + be(0x10000, 4)));
  const size_t trak = find_box(file, "trak"), mdia = find_box(file, "mdia");
  file.insert(file.begin() + long(mdia), edts.begin(), edts.end());
  for (size_t b : {find_box(file, "moov"), trak}) set_be32(file, b, be32_at(file, b) + uint32_t(edts.size()));
  auto x = open(file);
  CHECK(x != nullptr && x->select_track(0));
  const auto got = drain(*x);
  CHECK_EQ(got.size(), size_t(23));
  CHECK_EQ(got[0].time_us, int64_t(-23219));
  CHECK_EQ(got[1].time_us, int64_t(0));
  // 92879 + 23219 = 116098: still the first segment; a microsecond later, the second.
  CHECK_EQ(seek(*x, 92879, SeekMode::kPreviousSync), int64_t(-23219));
  CHECK_EQ(seek(*x, 92880, SeekMode::kPreviousSync), us(kPreviousEnd - 1 - 1024));
}

// What makes a fragment unreadable: the first one refuses the track, another is an error.
TEST(media_fragments_malformed) {
  const Bytes data = box("mdat", counting(200));
  const Bytes good_traf = tfhd(0x20018, be(1024, 4) + be(4, 4)) + trun(0x1, 2, be(100, 4));
  const Bytes good = moof(good_traf) + data;
  CHECK_EQ(read(moov() + good + good).samples.size(), size_t(4));
  const Bytes head = tfhd(0x20018, be(1024, 4) + be(4, 4));
  std::vector<Bytes> trafs = {
      box("tfhd", be(0, 4)),                                // too short
      tfhd(0x01000000),                                     // a version
      tfhd(0x1, be(0, 4)), tfhd(0x2), tfhd(0x8), tfhd(0x10), tfhd(0x20), tfhd(0x38, be(0, 8)),  // announced, not there
      head + box("trun", be(0, 4)),                         // too short
      head + trun(0x404, 1, be(0, 8)),                      // the first's flags, and everyone's
      head + trun(0x1, 1), head + trun(0x4, 1),             // announced, not there
      head + trun(0x100, 2, be(0, 4)),                      // more samples than the box holds
      head + trun(0x100, 0x40000000, be(0, 4)), head + trun(0xF00, UINT32_MAX, be(0, 16)),
      head + trun(0, 10001), head + trun(0, UINT32_MAX),    // more than kMaxTrunSampleCount
      tfhd(0x20010, be(4, 4)) + trun(0, 1),                 // no duration anywhere
      tfhd(0x20018, be(0, 4) + be(4, 4)) + trun(0, 1),      // a duration of zero
      tfhd(0x1, be(UINT64_MAX, 8)) + trun(0x101, 1, be(1, 4) + be(1, 4)),   // offsets past 64 bits
      tfhd(0x1, be(UINT64_MAX, 8)) + trun(0x301, 1, be(0, 4) + be(1, 4) + be(1, 4)),
      be(4, 4) + ascii("free"),                             // a box smaller than its header
      be(1, 4) + ascii("free") + be(15, 8),
      be(0, 4) + ascii("free"),                             // one to the end of the file, here
  };
  for (const Bytes& traf : trafs) {
    const Read first = read(moov() + moof(traf) + data);
    CHECK(!first.selected);
    const Read second = read(moov() + good + moof(traf) + data);
    CHECK(second.selected && second.error);
    CHECK_EQ(second.samples.size(), size_t(2));
  }
  // Samples that are not in the file, or larger than the format says: errors when their turn comes.
  for (uint32_t size : {100000u, 145000u, UINT32_MAX}) {
    const Bytes traf = tfhd(0x20008, be(1024, 4)) + trun(0x201, 2, be(100, 4) + be(4, 4) + be(size, 4));
    const Read r = read(moov() + moof(traf) + data + box("free", Bytes(150000)));
    CHECK(r.selected);
    CHECK_EQ(r.samples.size(), size == 100000 ? size_t(2) : size_t(1));
    CHECK_EQ(r.error, size != 100000);
    CHECK_EQ(read(moov() + moof(traf) + data).samples.size(), size_t(1));  // not there
  }
  const Bytes past = tfhd(0x20018, be(1024, 4) + be(4, 4)) + trun(0x1, 1, be(0x7fffffff, 4));
  CHECK(read(moov() + moof(past) + data).error);
  // Boxes in boxes in boxes: no deeper than a hundred.
  Bytes deep;
  for (int i = 0; i < 2000; ++i) deep = box("traf", deep);
  CHECK(!read(moov() + box("moof", deep) + data).selected);
  // Runs that say nothing, by the thousand: a million samples and no more.
  Bytes many = tfhd(0x20018, be(1, 4) + be(1, 4));
  const Bytes run = trun(0, 10000);
  for (int i = 0; i < 5000; ++i) many.insert(many.end(), run.begin(), run.end());
  CHECK(!read(moov() + moof(many) + data).selected);
}

TEST(media_fragments_sidx) {
  using bridge::media::parse_sidx;
  using bridge::media::Segment;
  std::vector<Segment> segments;
  uint64_t duration = 0;
  const auto sidx = [](uint8_t version, uint32_t timescale, uint16_t count, const Bytes& entries) {
    return be(uint32_t(version) << 24, 4) + be(1, 4) + be(timescale, 4) + Bytes(version ? 16 : 8) + be(0, 2) + be(count, 2) + entries;
  };
  const Bytes entries = be(0x80000010, 4) + be(1000, 4) + be(0, 4) + be(0x20, 4) + be(500, 4) + be(0, 4);
  for (uint8_t version : {uint8_t(0), uint8_t(1), uint8_t(7)}) {
    segments.clear();
    CHECK(parse_sidx(sidx(version, 1000, 2, entries), segments, &duration));
    CHECK_EQ(duration, uint64_t(1500000));
    CHECK_EQ(segments.size(), size_t(2));
    CHECK_EQ(segments[0].size, 0x10u);
    CHECK_EQ(segments[1].duration_us, 500000u);
  }
  CHECK(!parse_sidx(sidx(0, 0, 0, {}), segments, &duration));
  CHECK(!parse_sidx(sidx(0, 1000, 3, entries), segments, &duration));
  CHECK(!parse_sidx(sidx(0, 1000, 65535, {}), segments, &duration));
  for (size_t size = 0; size < 24; ++size) CHECK(!parse_sidx(Bytes(size, 1), segments, &duration));
}

TEST(media_fragments_decode) {
  if (skip_without("audio/mp4a-latm") || skip_without("video/avc")) return;
  // FFmpeg's empty moov has no edit list: the encoder's delay stays, as on a phone.
  const Decoded d = play_file(read_file(kSound));
  CHECK(d.ok && d.ended);
  CHECK_EQ(d.pcm.size(), size_t(23 * 1024));
  const Decoded whole = play_file(read_file("sine440-delay.m4a"));  // 1024 less
  CHECK(std::equal(whole.pcm.begin(), whole.pcm.end(), d.pcm.begin() + 1024));
  const Decoded both = play_file(read_file(kBoth), 1);
  CHECK(both.pcm == play_file(read_file("testsrc2-sine440.mp4"), 1).pcm);
  CHECK_EQ(both.pcm.size(), size_t(10240));
  const Decoded pictures = play_file(read_file(kBoth), 0);
  CHECK_EQ(pictures.buffers, 5);
  CHECK(pictures.bytes == play_file(read_file("testsrc2-sine440.mp4"), 0).bytes);

  // What MediaPlayer plays; a file cut in its fourth fragment plays to there.
  bridge::media::DecodedAudio sound;
  std::string error;
  CHECK(bridge::media::decode(read_file(kSound), sound, &error));
  CHECK(sound.pcm == d.pcm);
  CHECK(sound.duration_us == us(23074));
  Bytes cut = read_file(kSound);
  cut.resize(3700);  // ffprobe: the packets at 3487 and 3622 (135 and 132 bytes), the latter cut
  sound = {};
  CHECK(bridge::media::decode(cut, sound, &error));
  CHECK_EQ(sound.pcm.size(), size_t(16 * 1024));

  NdkProcess process;
  process.write("a.m4a", read_file(kSound));
  CHECK(ndk_play("a.m4a").pcm == d.pcm);
}

// Cut anywhere, zeros, noise, bytes changed: an error or samples of the file, quickly.
TEST(media_fragments_broken_files) {
  const auto start = std::chrono::steady_clock::now();
  const Bytes file = read_file(kSound);
  const size_t head = find_box(file, "sidx"), first = find_box(file, "moof");
  for (size_t size = head; size < file.size(); size += 3) {
    auto x = open(Bytes(file.begin(), file.begin() + long(size)));
    CHECK(x != nullptr);
    if (!x->select_track(0)) continue;
    size_t whole = 0;
    // As many as are whole.
    static constexpr int kPositions[] = {920,  1114, 1320, 1451, 1572, 1835, 1987, 2115, 2220, 2376, 2625, 2775,
                                         2947, 3116, 3217, 3487, 3622, 3754, 3896, 4026, 4300, 4450, 4565};
    while (whole < 23 && size_t(kPositions[whole] + kSoundSizes[whole]) <= size) whole++;
    if (size >= first + 120) CHECK_EQ(drain(*x).size(), whole);
  }
  CHECK(!read(moov() + box("moof", Bytes(100000))).selected);
  CHECK(!read(moov() + box("moof", box("traf", Bytes(100000)))).selected);
  std::mt19937 random(440);
  Bytes noise(300000);
  for (uint8_t& b : noise) b = uint8_t(random());
  CHECK(read(moov() + box("moof", noise)).samples.empty());
  int opened = 0;
  size_t samples = 0;
  for (int round = 0; round < 20000; ++round) {
    Bytes b = read_file(round % 2 ? kSound : kBoth);
    const size_t from = find_box(b, "mvex");
    // In the boxes rather than the sound.
    for (int i = 0; i < 1 + round % 4; ++i) {
      const size_t near = round % 2 ? std::array<size_t, 4>{692, 792, 1707, 4168}[random() % 4] : std::array<size_t, 3>{1240, 4815, 5308}[random() % 3];
      b[random() % 8 ? near + random() % 120 : from + random() % (b.size() - from)] = uint8_t(random());
    }
    if (round % 9 == 0) b.resize(from + random() % (b.size() - from));
    auto x = open(std::move(b));
    if (!x) continue;
    opened++;
    for (size_t t = 0; t < x->track_count(); ++t) x->select_track(t);
    samples += drain(*x).size();
    for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
      for (int64_t time : {int64_t(random()), int64_t(250000), INT64_MAX}) seek(*x, time, mode);
    }
  }
  std::printf("  %d fichiers abîmés ouverts, %zu échantillons, %lld ms\n", opened, samples, static_cast<long long>(ms_since(start)));
  CHECK(opened > 10000);
  CHECK(ms_since(start) < 30000);
}
