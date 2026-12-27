// The silence an AAC encoder adds, taken off (framework-bridge/media_gapless.h): the encoder-delay and
// encoder-padding MPEG4Extractor finds in an edit list or in iTunes' iTunSMPB comment, and the cut
// CCodec makes with them, by MediaCodec, MediaPlayer's decoder and libmediandk.
//
// Sample (tests/e2e/data/media), made once with FFmpeg 9.0.2, half a second (22050 samples) of a
// 440 Hz sine of amplitude 4096/32768:
//   ffmpeg -f lavfi -i "sine=frequency=440:duration=0.5:sample_rate=44100" -c:a aac -b:a 48k
//          -bitexact -f mp4 sine440-delay.m4a
// ffprobe -show_packets: 23 packets, the first at -1024 with skip_samples=1024, the last with
// discard_padding=478: 23 * 1024 = 23552 = 1024 + 22050 + 478. Its elst: media_time 1024, 22050
// long; its mdhd: 23074 long, without those 478 samples, and MPEG4Extractor works the padding out
// from it, so that a phone plays them: 22528 samples. What the file would need to have them cut (a
// mdhd of 23552, or a comment) is patched in by the tests; the moov is last, nothing moves.
#include <random>

#include "framework-bridge/media_decoder.h"
#include "framework-bridge/media_gapless.h"
#include "media_test.h"

using namespace media_test;
using bridge::media::Gapless;

namespace {

constexpr char kFile[] = "sine440-delay.m4a";

// Bytes inserted at the end of the box at each of `boxes` (outermost first, each the end of the former).
Bytes grow(Bytes file, std::initializer_list<size_t> boxes, const Bytes& more) {
  const size_t last = *(boxes.end() - 1);
  file.insert(file.begin() + long(last + be32_at(file, last)), more.begin(), more.end());
  for (size_t at : boxes) set_be32(file, at, be32_at(file, at) + uint32_t(more.size()));
  return file;
}
Bytes comment(const std::string& mean, const std::string& name, const std::string& data) {
  return box("----", box("mean", be(0, 4) + ascii(mean)) + box("name", be(0, 4) + ascii(name)) + box("data", be(1, 8) + ascii(data)));
}
Bytes itunes(const std::string& data) { return comment("com.apple.iTunes", "iTunSMPB", data); }
Bytes with_ilst(const Bytes& file, const Bytes& items) {
  return grow(file, {find_box(file, "moov"), find_box(file, "udta"), find_box(file, "meta"), find_box(file, "ilst")}, items);
}
// The edts becomes a box nobody reads.
Bytes without_elst(Bytes file) {
  const Bytes skip = ascii("free");
  std::copy(skip.begin(), skip.end(), file.begin() + long(find_box(file, "edts") + 4));
  return file;
}
// mdhd version 0: its duration is 24 bytes into the box.
Bytes with_mdhd(Bytes file, uint32_t duration) {
  CHECK_EQ(be32_at(file, find_box(file, "mdhd") + 24), 23074u);
  set_be32(file, find_box(file, "mdhd") + 24, duration);
  return file;
}
std::pair<int64_t, int64_t> delays(const Bytes& file) {
  auto x = open(file);
  if (!x) return {-1, -1};
  const Format& f = x->container().tracks[0].format;
  return {number(f, "encoder-delay"), number(f, "encoder-padding")};
}
using Pair = std::pair<int64_t, int64_t>;

Bytes frames(int first, int count, int channels) {
  Bytes b;
  for (int i = first; i < first + count; ++i) {
    for (int c = 0; c < channels; ++c) b = b + Bytes{uint8_t(i), uint8_t(i >> 8)};
  }
  return b;
}

}  // namespace

// SkipCutBuffer on numbered frames, and what CCodec does around it.
TEST(media_gapless_cut) {
  for (int channels : {1, 2, 6}) {
    Gapless cut(5, 3, 44100, channels);
    for (int turn = 0; turn < 2; ++turn) {
      Bytes all, b;
      size_t emptied = 0;
      for (int i = 0; i < 20; i += 4) {
        b = frames(i, 4, channels);
        cut.submit(b);
        emptied += b.empty();
        all = all + b;
      }
      CHECK(all == frames(5, 12, channels));
      CHECK_EQ(emptied, size_t(2));  // 4 skipped, then 1 and the 3 kept back
      cut.clear();  // the last three are lost and the first five skipped again
    }
  }
  // Nothing to cut, and numbers the buffer refuses (its sizes are bytes in an int): all passes.
  for (const auto& [delay, padding] : std::vector<std::pair<std::optional<int32_t>, std::optional<int32_t>>>{
           {std::nullopt, std::nullopt}, {0, 0}, {-1, 0}, {0, -1}, {INT32_MAX, 0}, {0, INT32_MAX}, {INT32_MAX / 4 + 1, 1}, {1, INT32_MAX / 4}}) {
    Gapless cut(delay, padding, 44100, 2);
    Bytes b = frames(0, 10, 2);
    cut.submit(b);
    CHECK(b == frames(0, 10, 2));
  }
  Gapless silent(0, 0, 44100, 0);
  Bytes odd = {1, 2, 3};
  silent.submit(odd);
  CHECK_EQ(odd.size(), size_t(3));
  // HE-AAC: configured at 22050 Hz, it comes out at 44100: twice as many samples.
  Gapless doubled(5, 3, 22050, 1);
  doubled.set_format(44100, 1);
  Bytes b = frames(0, 100, 1);
  doubled.submit(b);
  CHECK(b == frames(10, 84, 1));
  doubled.set_format(44100, 1);  // the same: goes on
  b = frames(100, 10, 1);
  doubled.submit(b);
  CHECK(b == frames(94, 10, 1));
}

TEST(media_gapless_edit_list) {
  const Bytes file = read_file(kFile);
  auto x = open(file);
  CHECK(x != nullptr);
  const Format& f = x->container().tracks[0].format;
  CHECK_EQ(number(f, "encoder-delay"), int64_t(1024));
  CHECK_EQ(number(f, "encoder-padding"), int64_t(0));
  // The tkhd's, and the mvhd's: without the delay, as MediaPlayer gives it.
  CHECK_EQ(number(f, "durationUs"), int64_t(500000));
  CHECK_EQ(x->container().duration_us(), int64_t(500000));
  // The list shifts the times: ffprobe's pts, from -1024.
  CHECK(x->select_track(0));
  const auto all = drain(*x);
  CHECK_EQ(all.size(), size_t(23));
  for (int64_t i = 0; i < 23; ++i) CHECK_EQ(all[size_t(i)].time_us, (i - 1) * 1024 * 1000000 / 44100);
  CHECK_EQ(all[0].time_us, int64_t(-23219));
  // 250 ms is sample 11025: between those of 10240 (232199) and 11264 (255419).
  CHECK_EQ(seek(*x, 250000, SeekMode::kPreviousSync), int64_t(232199));
  CHECK_EQ(seek(*x, 250000, SeekMode::kNextSync), int64_t(255419));
  CHECK_EQ(seek(*x, 250000, SeekMode::kClosestSync), int64_t(255419));

  // A mdhd that counts all 23552 samples: the padding is known.
  CHECK(delays(with_mdhd(file, 23552)) == Pair(1024, 478));
  // Shorter than the edit, or unknown: none, and no key.
  CHECK(delays(with_mdhd(file, 2000)) == Pair(1024, 0));
  CHECK(delays(with_mdhd(file, 0)) == Pair(kNone, kNone));
  CHECK(delays(without_elst(file)) == Pair(kNone, kNone));
}

TEST(media_gapless_itunes) {
  const Bytes file = read_file(kFile), bare = without_elst(file);
  const std::string tag = " 00000000 00000840 000001CA 00000000003F31F6 00000000 00000000 00000000 00000000";
  CHECK(delays(with_ilst(bare, itunes(tag))) == Pair(2112, 458));
  CHECK(delays(with_ilst(file, itunes(tag))) == Pair(1024, 0));  // the edit list is read last
  // Two numbers after the first are enough; the last comment wins; others are looked over.
  CHECK(delays(with_ilst(bare, itunes(" 0 400 1de"))) == Pair(1024, 478));
  CHECK(delays(with_ilst(bare, itunes("0 400"))) == Pair(kNone, kNone));
  CHECK(delays(with_ilst(bare, itunes(""))) == Pair(kNone, kNone));
  CHECK(delays(with_ilst(bare, itunes("zut"))) == Pair(kNone, kNone));
  CHECK(delays(with_ilst(bare, itunes(tag) + itunes(" 0 400 1de 0"))) == Pair(1024, 478));
  CHECK(delays(with_ilst(bare, comment("com.apple.iTunes", "iTunNORM", tag))) == Pair(kNone, kNone));
  CHECK(delays(with_ilst(bare, comment("org.exemple", "iTunSMPB", tag))) == Pair(kNone, kNone));
  CHECK(delays(with_ilst(bare, box("\251nam", box("data", be(1, 8) + ascii("Sinus"))) + itunes(tag))) == Pair(2112, 458));
  // 32 bits, whatever they say.
  CHECK(delays(with_ilst(bare, itunes(" 0 FFFFFFFF 80000000 0"))) == Pair(-1, INT32_MIN));
  // Too short for its header: malformed. A comment before any track has nobody to go to.
  CHECK(delays(with_ilst(bare, box("----", box("mean", {0, 0})))) == Pair(-1, -1));
  CHECK(delays(with_ilst(bare, box("----", box("data", Bytes(7))))) == Pair(-1, -1));
  const size_t moov = find_box(bare, "moov"), trak = find_box(bare, "trak"), udta = find_box(bare, "udta");
  const Bytes tagged = with_ilst(bare, itunes(tag));
  Bytes swapped(tagged.begin(), tagged.begin() + long(trak));
  swapped.insert(swapped.end(), tagged.begin() + long(udta), tagged.end());
  swapped.insert(swapped.end(), tagged.begin() + long(trak), tagged.begin() + long(udta));
  CHECK_EQ(be32_at(swapped, moov) + moov, swapped.size());
  CHECK(delays(swapped) == Pair(-1, -1));
}

// The sound: the sine from its first sample, and nothing after its last when the padding is known.
TEST(media_gapless_aac) {
  if (skip_without("audio/mp4a-latm")) return;
  const Bytes file = read_file(kFile);
  struct Case {
    const char* name;
    Bytes bytes;
    size_t samples;
    int early;  // samples of the encoder's delay left before the sine
  };
  const Case cases[] = {
      {"elst", file, 23552 - 1024, 0},
      {"elst et mdhd entier", with_mdhd(file, 23552), 22050, 0},
      {"iTunSMPB", with_ilst(without_elst(file), itunes(" 00000000 00000400 000001DE 0000000000005622")), 22050, 0},
      {"sans indication", without_elst(file), 23552, 1024},
  };
  Decoded whole = play_file(without_elst(file));
  for (const Case& c : cases) {
    const Decoded d = play_file(c.bytes);
    CHECK(d.ok && d.ended);
    CHECK_EQ(d.pcm.size(), c.samples);
    CHECK_EQ(d.buffers, 23);  // the emptied first one goes out too
    CHECK_EQ(d.empty, c.early ? 0 : 1);
    // The very samples of the uncut sound.
    CHECK(std::equal(d.pcm.begin(), d.pcm.end(), whole.pcm.begin() + (1024 - c.early)));
    const Fit fit = fit_sine(d.pcm, 44100, 1, 0, c.early + 600, c.early + 21450);
    std::printf("  %s : amplitude %.0f, retard %.3f, reste %.4f\n", c.name, fit.amplitude, fit.late, fit.residue);
    // What FFmpeg's decoder makes of the file, which cuts it too (22050 samples), measured apart from
    // this code: 4050.8, 0.307 and 0.0804 (48 kb/s is little).
    CHECK(std::fabs(fit.amplitude - 4050.8) < 2);
    CHECK(std::fabs(std::remainder(fit.late - c.early - 0.307, 44100 / 440.0)) < 0.02);
    CHECK(std::fabs(fit.residue - 0.0804) < 0.001);
    // The first and last periods (100 samples) are as loud as the others: no silence there.
    if (c.early) continue;
    const auto loudest = [&](size_t from) {
      int peak = 0;
      for (size_t i = from; i < from + 100; ++i) peak = std::max(peak, std::abs(int(d.pcm[i])));
      return peak;
    };
    CHECK(loudest(0) > 3000);
    CHECK(loudest(22050 - 100) > 3000);
    // What MediaPlayer plays.
    bridge::media::DecodedAudio sound;
    std::string error;
    CHECK(bridge::media::decode(c.bytes, sound, &error));
    CHECK(sound.pcm == d.pcm);
    CHECK(sound.duration_us == open(c.bytes)->container().duration_us());
  }

  // After a flush the delay is dropped again, wherever the sound goes on from, as on a phone.
  auto x = open(file);
  CHECK(x->select_track(0));
  auto decoder = Decoder::create(config_of(x->container().tracks[0].format), nullptr);
  CHECK(decoder->initial_format().encoder_delay == 1024);
  CHECK(decoder->initial_format().encoder_padding == 0);
  CHECK_EQ(play(*x, *decoder).pcm.size(), size_t(22528));
  decoder->flush();
  x->seek_to(250000, SeekMode::kClosestSync);
  const Decoded rest = play(*x, *decoder);
  CHECK_EQ(rest.pcm.size(), size_t(23552 - 12 * 1024 - 1024));
  CHECK_EQ(rest.times[0], int64_t(255419));

  // A delay longer than the sound leaves nothing, a hostile one is not taken.
  CHECK_EQ(play_file(with_ilst(without_elst(file), itunes(" 0 100000 0 0"))).pcm.size(), size_t(0));
  CHECK_EQ(play_file(with_ilst(without_elst(file), itunes(" 0 0 100000 0"))).pcm.size(), size_t(0));
  CHECK_EQ(play_file(with_ilst(without_elst(file), itunes(" 0 FFFFFFFF 7FFFFFFF 0"))).pcm.size(), size_t(23552));
}

TEST(media_gapless_ndk) {
  if (skip_without("audio/mp4a-latm")) return;
  NdkProcess process;
  process.write("a.m4a", with_mdhd(read_file(kFile), 23552));
  std::string format;
  const Decoded d = ndk_play("a.m4a", &format);
  CHECK(format.find("encoder-delay: int32(1024), encoder-padding: int32(478)") != std::string::npos);
  CHECK(d.ended);
  CHECK_EQ(d.pcm.size(), size_t(22050));
  CHECK_EQ(d.delay, 1024);
  CHECK_EQ(d.padding, 478);
  CHECK_EQ(d.times[0], int64_t(-23219));
}

// Cut anywhere, or with bytes of its moov changed: an error or an extractor, nothing else.
TEST(media_gapless_broken_files) {
  const auto start = std::chrono::steady_clock::now();
  const Bytes file = with_ilst(read_file(kFile), itunes(" 0 400 1DE 0"));
  const size_t moov = find_box(file, "moov");
  for (size_t size = 0; size < file.size(); size += size < moov ? 97 : 1) CHECK(open(Bytes(file.begin(), file.begin() + long(size))) == nullptr);
  std::mt19937 random(440);
  int opened = 0;
  for (int round = 0; round < 20000; ++round) {
    Bytes b = file;
    for (int i = 0; i < 1 + round % 4; ++i) b[moov + random() % (b.size() - moov)] = uint8_t(random());
    auto x = open(std::move(b));
    if (!x || x->track_count() == 0) continue;
    opened++;
    x->select_track(0);
    CHECK(drain(*x).size() <= 100000);
  }
  std::printf("  %d fichiers abîmés ouverts, %lld ms\n", opened, static_cast<long long>(ms_since(start)));
  CHECK(opened > 2000);
  CHECK(ms_since(start) < 30000);
}

// Millions of samples of no byte, two in each byte of a table or 10000 in a moof of 56: what
// MediaPlayer.prepare makes of them. Without a limit, 16 millions took it 3.6 s and over a gigabyte.
TEST(media_mp4_empty_samples) {
  if (skip_without("audio/mp4a-latm")) return;
  using bridge::media::kMaxEmptySamples;
  const Bytes file = read_file(kFile), fragmented = read_file("sine440-frag-sidx.m4a");
  bridge::media::DecodedAudio sound;
  std::string error;
  CHECK(bridge::media::decode(fragmented, sound, &error));
  const size_t samples = sound.pcm.size();
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t count : {1000u, kMaxEmptySamples, kMaxEmptySamples + 1, 16000000u}) {
    const Bytes sizes = box("stz2", be(0, 4) + be(4, 4) + be(count, 4) + Bytes((count + 1) / 2));
    const Bytes chunks = box("stsc", be(0, 4) + be(1, 4) + be(1, 4) + be(count, 4) + be(1, 4));
    const Bytes many = grow(file, {find_box(file, "moov"), find_box(file, "trak"), find_box(file, "mdia"), find_box(file, "minf"), find_box(file, "stbl")},
                            sizes + chunks);
    auto x = open(many);
    CHECK(x != nullptr);
    CHECK_EQ(x->container().tracks[0].samples.size(), size_t(std::min(count, kMaxEmptySamples)));
    CHECK(bridge::media::decode(many, sound, &error));
    CHECK_EQ(sound.pcm.size(), size_t(0));
  }
  const Bytes tfhd = box("tfhd", be(0x000018, 4) + be(1, 4) + be(1024, 4) + be(0, 4));
  const Bytes moof = box("moof", box("traf", tfhd + box("trun", be(0, 4) + be(10000, 4))));
  CHECK_EQ(moof.size(), size_t(56));
  Bytes many = fragmented;
  for (int i = 0; i < 2000; ++i) many.insert(many.end(), moof.begin(), moof.end());
  auto x = open(many);
  CHECK(x != nullptr);
  CHECK(x->select_track(0));
  CHECK(x->advance() == Extractor::Status::kOk);
  CHECK(bridge::media::decode(many, sound, &error));
  CHECK_EQ(sound.pcm.size(), samples);
  std::printf("  %lld ms\n", static_cast<long long>(ms_since(start)));
  CHECK(ms_since(start) < 10000);
}
