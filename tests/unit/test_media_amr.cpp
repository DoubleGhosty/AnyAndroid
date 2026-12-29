// AMR for MediaExtractor and MediaCodec (framework-bridge/media_amr.h): AMRExtractor, the samr and sawb tracks of
// MP4 and 3GPP, C2SoftAmrDec, and the same by libmediandk. Nothing here needs Media Foundation.
//
// Samples (tests/e2e/data/media), made once with FFmpeg 9.0.2, libopencore-amrnb and libvo-amrwbenc: half a second of
// a 440 Hz sine of amplitude 4096/32768 ($S is sine=frequency=440:duration=0.5:sample_rate=), and one that ends in
// silence, coded with the comfort noise of its discontinuous transmission:
//   ffmpeg -f lavfi -i "${S}8000" -ac 1 -c:a libopencore_amrnb -b:a 12.2k -bitexact sine440-amrnb.amr       (and .3gp)
//   ffmpeg -f lavfi -i "${S}16000" -ac 1 -c:a libvo_amrwbenc -b:a 23.85k -bitexact -f amr sine440-amrwb.awb (and .3gp)
//   ffmpeg -f lavfi -i "sine=frequency=440:sample_rate=8000:duration=0.3,apad=whole_dur=1" -ac 1
//          -c:a libopencore_amrnb -b:a 7.95k -dtx 1 -bitexact amrnb-dtx.amr
// The sound expected in narrow band is that of FFmpeg's libopencore_amrnb decoder (another build of the same origin):
// ffmpeg -c:a libopencore_amrnb -i <file> -f s16le, by its FNV-1a hash (64 bits). In wide band its libopencore_amrwb
// does not give the same samples as AOSP's copy (up to 388 apart here, 2 % of the amplitude): the hash is that of
// AOSP's, which GCC and Clang, at every level of optimisation, make the same whatever the memory held before.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_amr.h"
#include "media_test.h"

using namespace media_test;
using bridge::media::kFlagEndOfStream;

namespace {

uint64_t fnv(const Bytes& bytes) {
  uint64_t h = 0xcbf29ce484222325u;
  for (const uint8_t b : bytes) h = (h ^ b) * 0x100000001b3u;
  return h;
}

std::unique_ptr<Decoder> decoder(bool wide) {
  CodecConfig c;
  c.mime = wide ? "audio/amr-wb" : "audio/3gpp";
  auto d = Decoder::create(c, nullptr);
  if (!d) throw test::Failure("pas de décodeur AMR");
  return d;
}

// A frame of `type`, its bytes given by `fill`.
Bytes frame(bool wide, int type, uint8_t fill = 0) {
  const auto header = uint8_t(type << 3 | 4);
  Bytes b(bridge::media::amr_frame_size(wide, header), fill);
  if (!b.empty()) b[0] = header;
  return b;
}

// A source that says which bytes were read, and counts the readings.
class Watched : public bridge::media::ByteSource {
 public:
  explicit Watched(Bytes b) : bytes_(std::move(b)) {}
  uint64_t size() override { return bytes_.size(); }
  size_t read_at(uint64_t offset, std::span<uint8_t> out) override {
    ++reads;
    if (offset >= bytes_.size()) return 0;
    const size_t n = std::min<size_t>(out.size(), bytes_.size() - size_t(offset));
    std::copy_n(bytes_.begin() + long(offset), n, out.begin());
    return n;
  }
  size_t reads = 0;

 private:
  Bytes bytes_;
};

constexpr uint64_t kNarrowSound = 0xdfe6c3d0e032df77u, kWideSound = 12295114687791503905u;

const Bytes kNarrowMagic = ascii("#!AMR\n"), kWideMagic = ascii("#!AMR-WB\n");

}  // namespace

TEST(media_amr_files) {
  struct Expected {
    const char* name;
    const char* mime;
    const char* file_mime;
    int32_t rate;
    size_t frames, size;
    uint64_t hash;
  };
  for (const Expected& e : {Expected{"sine440-amrnb.amr", "audio/3gpp", "audio/amr", 8000, 26, 32, kNarrowSound},
                            Expected{"sine440-amrwb.awb", "audio/amr-wb", "audio/amr-wb", 16000, 25, 61, kWideSound}}) {
    auto x = open(read_file(e.name));
    CHECK(x != nullptr);
    const Container& c = x->container();
    CHECK_EQ(c.extractor, std::string("AMRExtractor"));
    CHECK_EQ(text(c.format, "mime"), std::string(e.file_mime));
    CHECK_EQ(c.tracks.size(), size_t(1));
    const Format& f = c.tracks[0].format;
    CHECK_EQ(text(f, "mime"), std::string(e.mime));
    CHECK_EQ(number(f, "sample-rate"), int64_t(e.rate));
    CHECK_EQ(number(f, "channel-count"), int64_t(1));
    CHECK_EQ(number(f, "durationUs"), int64_t(e.frames) * 20000);
    CHECK_EQ(c.duration_us(), int64_t(e.frames) * 20000);
    CHECK(x->select_track(0));
    const std::vector<Got> got = drain(*x);
    CHECK_EQ(got.size(), e.frames);
    for (size_t i = 0; i < got.size(); ++i) {
      CHECK_EQ(got[i].time_us, int64_t(i) * 20000);
      CHECK_EQ(got[i].bytes.size(), e.size);
      CHECK(got[i].sync);
    }
    CHECK(x->current(nullptr, nullptr) == Extractor::Status::kEndOfStream);

    const Decoded d = play_file(read_file(e.name));
    CHECK(d.ok && d.ended);
    CHECK_EQ(d.formats, 1);
    CHECK_EQ(d.rate, e.rate);
    CHECK_EQ(d.channels, 1);
    CHECK_EQ(size_t(d.buffers), e.frames);
    CHECK_EQ(d.pcm.size(), e.frames * size_t(e.rate / 50));
    CHECK_EQ(fnv(d.bytes), e.hash);
    const Fit fit = fit_sine(d.pcm, e.rate, 1, 0, e.rate / 10, e.rate * 4 / 10);
    std::printf("  %s : amplitude %.0f, résidu %.3f\n", e.name, fit.amplitude, fit.residue);
    CHECK(std::fabs(fit.amplitude - 4096) < 500);
    CHECK(fit.residue < 0.15);
  }
}

// The same frames in a 3GPP file, whose sample entry's own rate and channels do not count.
TEST(media_amr_3gpp) {
  for (const bool wide : {false, true}) {
    const Bytes file = read_file(wide ? "sine440-amrwb.3gp" : "sine440-amrnb.3gp");
    auto plain = open(read_file(wide ? "sine440-amrwb.awb" : "sine440-amrnb.amr"));
    plain->select_track(0);
    const std::vector<Got> frames = drain(*plain);
    for (const bool lies : {false, true}) {
      Bytes b = file;
      const size_t entry = find_box(b, wide ? "sawb" : "samr");
      if (lies) {
        b[entry + 8 + 17] = 6;                      // channels
        set_be32(b, entry + 8 + 24, 44100u << 16);  // sample rate
      }
      auto x = open(b);
      CHECK(x != nullptr);
      CHECK_EQ(x->container().extractor, std::string("MPEG4Extractor"));
      CHECK_EQ(x->track_count(), size_t(1));
      const Format& f = x->container().tracks[0].format;
      CHECK_EQ(text(f, "mime"), std::string(wide ? "audio/amr-wb" : "audio/3gpp"));
      CHECK_EQ(number(f, "sample-rate"), int64_t(wide ? 16000 : 8000));
      CHECK_EQ(number(f, "channel-count"), int64_t(1));
      CHECK(f.find("csd-0") == nullptr);
      CHECK(x->select_track(0));
      const std::vector<Got> got = drain(*x);
      CHECK_EQ(got.size(), frames.size());
      for (size_t i = 0; i < got.size(); ++i) CHECK(got[i].bytes == frames[i].bytes);
    }
    CHECK_EQ(fnv(play_file(file).bytes), wide ? kWideSound : kNarrowSound);
    // A sample entry that is cut: no track, or no file.
    Bytes cut = file;
    const size_t entry = find_box(cut, wide ? "sawb" : "samr");
    set_be32(cut, entry, 20);
    auto x = open(cut);
    CHECK(!x || x->track_count() == 0);
  }
}

// Comfort noise and frames of a header alone: twenty milliseconds each all the same, and a seek has to walk.
TEST(media_amr_variable_frames) {
  const Bytes file = read_file("amrnb-dtx.amr");
  auto x = open(file);
  CHECK(x != nullptr);
  CHECK_EQ(x->container().duration_us(), int64_t(51 * 20000));
  CHECK(x->select_track(0));
  const std::vector<Got> got = drain(*x);
  CHECK_EQ(got.size(), size_t(51));
  CHECK_EQ(got[0].bytes.size(), size_t(21));
  CHECK_EQ(got[23].bytes.size(), size_t(6));
  CHECK_EQ(got[24].bytes.size(), size_t(1));
  CHECK_EQ(fnv(play_file(file).bytes), uint64_t(0x508f22115dc4b807u));

  for (const int64_t t : {0, 1, 9999, 10000, 19999, 20000, 470000, 489999, 490000, 500001, 1000000}) {
    CHECK_EQ(seek(*x, t, SeekMode::kPreviousSync), t / 20000 * 20000);
    const int64_t next = (t + 19999) / 20000 * 20000, closest = (t + 10000) / 20000 * 20000;
    CHECK_EQ(seek(*x, t, SeekMode::kNextSync), next < 51 * 20000 ? next : kNone);
    CHECK_EQ(seek(*x, t, SeekMode::kClosestSync), closest);
    CHECK(current(*x)->bytes == got[size_t(closest / 20000)].bytes);
  }
  // At the end and past it: the end of the stream, from which a seek comes back.
  for (const int64_t t : {int64_t(1020000), int64_t(60000000), INT64_MAX}) {
    for (const SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
      CHECK_EQ(seek(*x, t, mode), int64_t(kNone));
      CHECK(x->current(nullptr, nullptr) == Extractor::Status::kEndOfStream);
    }
  }
  CHECK_EQ(seek(*x, 40000, SeekMode::kPreviousSync), int64_t(40000));

  // Longer than AOSP's table of offsets (300 times 50 frames).
  Bytes longer = kNarrowMagic;
  const size_t count = 40000;
  for (size_t i = 0; i < count; ++i) longer = std::move(longer) + (i % 3 == 0 ? frame(false, 15) : frame(false, int(i % 8), uint8_t(i)));
  auto source = std::make_shared<Watched>(longer);
  Container c;
  CHECK(bridge::media::open_container(*source, c, nullptr));
  CHECK_EQ(c.duration_us(), int64_t(count) * 20000);
  CHECK(source->reads < longer.size() / 4000 + 20);
  Extractor y(source, std::move(c));
  CHECK(y.select_track(0));
  for (const size_t at : {size_t(0), size_t(49), size_t(50), size_t(14999), size_t(15050), size_t(39998), count - 1}) {
    source->reads = 0;
    CHECK_EQ(seek(y, int64_t(at) * 20000, SeekMode::kPreviousSync), int64_t(at) * 20000);
    CHECK(source->reads <= 60);
    CHECK_EQ(int(current(y)->bytes[0] >> 3), at % 3 == 0 ? 15 : int(at % 8));
  }
}

TEST(media_amr_extractor_hostile) {
  using Status = Extractor::Status;
  // The head: nine bytes are read, even of a narrow band file.
  CHECK(open(kNarrowMagic) == nullptr);
  CHECK(open(kNarrowMagic + Bytes(2)) == nullptr);
  CHECK(open(ascii("#!AMR_WB\n") + frame(true, 0)) == nullptr);
  // No frame at all: a track without sound.
  auto empty = open(kWideMagic);
  CHECK(empty != nullptr);
  CHECK_EQ(empty->container().tracks[0].format.find("durationUs")->number, int64_t(0));
  CHECK(empty->select_track(0));
  CHECK(empty->current(nullptr, nullptr) == Status::kEndOfStream);
  CHECK_EQ(seek(*empty, 100000, SeekMode::kClosestSync), int64_t(kNone));

  for (const bool wide : {false, true}) {
    const Bytes magic = wide ? kWideMagic : kNarrowMagic;
    for (int type = 0; type < 16; ++type) {
      const Bytes one = frame(wide, type);
      const bool exists = wide ? type < 10 || type > 13 : type < 12 || type == 15;
      CHECK_EQ(!one.empty(), exists);
      Bytes file = magic + frame(wide, 0) + (exists ? one : Bytes{uint8_t(type << 3 | 4)}) + frame(wide, 1);
      auto x = open(file);
      CHECK_EQ(x != nullptr, exists);
      if (!x) continue;
      CHECK(x->select_track(0));
      CHECK_EQ(drain(*x).size(), size_t(3));
      // A last frame that is cut counts in the duration, and ends the stream.
      file.pop_back();
      auto cut = open(file);
      CHECK_EQ(cut->container().duration_us(), int64_t(60000));
      CHECK(cut->select_track(0));
      CHECK_EQ(drain(*cut).size(), size_t(2));
      CHECK(cut->current(nullptr, nullptr) == Status::kEndOfStream);
    }
    // Bits of padding that are set: seen when the frame is read, not when the file is opened.
    for (const uint8_t bits : {0x80, 0x01, 0x02}) {
      Bytes bad = frame(wide, 2);
      bad[0] |= bits;
      auto x = open(magic + frame(wide, 0) + bad + frame(wide, 1));
      CHECK(x != nullptr);
      CHECK(x->select_track(0));
      CHECK(x->current(nullptr, nullptr) == Status::kOk);
      CHECK(x->advance() == Status::kError);
      CHECK(x->current(nullptr, nullptr) == Status::kError);
      CHECK_EQ(seek(*x, 40000, SeekMode::kPreviousSync), int64_t(40000));
    }
  }

  // Bytes at random after the head, and good files with bytes changed: an end, always, and no frame past the file's.
  std::mt19937 random(17);
  int opened = 0;
  for (int round = 0; round < 3000; ++round) {
    const bool wide = random() & 1;
    Bytes file = round % 2 ? read_file(wide ? "sine440-amrwb.awb" : "amrnb-dtx.amr") : wide ? kWideMagic : kNarrowMagic;
    if (round % 2) {
      for (int i = 0; i < 3; ++i) file[9 + random() % (file.size() - 9)] = uint8_t(random());
      file.resize(9 + random() % (file.size() - 8));
    } else {
      for (size_t n = random() % 200; n > 0; --n) file.push_back(uint8_t(random() & 0x7c));
    }
    const size_t size = file.size();
    auto x = open(std::move(file));
    if (!x) continue;
    ++opened;
    CHECK(x->select_track(0));
    size_t frames = 0;
    const Sample* s = nullptr;
    while (x->current(nullptr, &s) == Status::kOk) {
      CHECK(s->size > 0 && s->offset + s->size <= size);
      CHECK(++frames <= size);
      if (x->advance() != Status::kOk) break;
    }
    x->seek_to(int64_t(random() % 4000000), SeekMode(random() % 3));
    if (x->current(nullptr, &s) == Status::kOk) CHECK(s->offset + s->size <= size);
  }
  CHECK(opened > 100);
}

TEST(media_amr_decoder_frames) {
  for (const bool wide : {false, true}) {
    const size_t bytes = wide ? 640 : 320;
    // Whatever the configuration says, one channel at one rate.
    CodecConfig config;
    config.mime = wide ? "audio/amr-wb" : "audio/3gpp";
    config.sample_rate = 44100, config.channels = 2;
    auto d = Decoder::create(config, nullptr);
    CHECK(d != nullptr);
    CHECK_EQ(d->initial_format().sample_rate, wide ? 16000 : 8000);
    CHECK_EQ(d->initial_format().channels, 1);
    CHECK_EQ(bridge::media::input_buffer_size(config, 0), 8192);

    auto file = open(read_file(wide ? "sine440-amrwb.awb" : "sine440-amrnb.amr"));
    file->select_track(0);
    const std::vector<Got> frames = drain(*file);
    Bytes together;
    for (const Got& g : frames) together = std::move(together) + g.bytes;
    std::deque<DecodedBuffer> out;
    std::string error;
    // Several frames in a buffer, and the start of one: a single buffer comes out, at its time, with the end.
    CHECK(d->queue(together + Bytes(frames[0].bytes.begin(), frames[0].bytes.end() - 1), 1234, kFlagEndOfStream, out, &error));
    CHECK_EQ(out.size(), size_t(2));
    CHECK(out[0].format_change);
    CHECK_EQ(out[1].pts_us, int64_t(1234));
    CHECK(out[1].eos);
    CHECK_EQ(out[1].data.size(), frames.size() * bytes);
    CHECK_EQ(fnv(out[1].data), wide ? kWideSound : kNarrowSound);
    // What follows the end is ignored; a flush starts from silence again, and announces no format.
    out.clear();
    CHECK(d->queue(frames[0].bytes, 0, 0, out, &error));
    CHECK(out.empty());
    d->flush();
    CHECK(d->queue({}, 0, 0, out, &error));
    CHECK(out.empty());
    CHECK(d->queue(together, 0, 0, out, &error));
    CHECK_EQ(out.size(), size_t(1));
    if (!wide) CHECK_EQ(fnv(out[0].data), kNarrowSound);

    // Comfort noise, a lost frame and none: silence in wide band; in narrow band the decoder makes something of them.
    for (int type = 8; type < 16; ++type) {
      d->flush();
      out.clear();
      const Bytes f = frame(wide, type);
      const bool taken = wide ? type == 9 || type >= 14 || type == 8 : type == 8 || type == 15;
      const Bytes data = f.empty() ? Bytes{uint8_t(type << 3 | 4)} : f;
      CHECK_EQ(d->queue(data, 0, 0, out, &error), taken);
      if (!taken) {
        CHECK(out.empty());
        CHECK(!error.empty());
        CHECK(!d->queue(frames[0].bytes, 0, 0, out, &error));  // until a flush
        continue;
      }
      CHECK_EQ(out.size(), size_t(1));
      CHECK_EQ(out[0].data.size(), bytes);
      if (wide && type != 8) CHECK(std::all_of(out[0].data.begin(), out[0].data.end(), [](uint8_t b) { return b == 0; }));
    }
    // Nothing but the start of a frame; and a good frame before one that does not exist: no sound.
    for (const Bytes& bad : {Bytes(frames[0].bytes.begin(), frames[0].bytes.end() - 1), frames[0].bytes + Bytes{uint8_t(12 << 3)}}) {
      d->flush();
      out.clear();
      CHECK(!d->queue(bad, 0, 0, out, &error));
      CHECK(out.empty());
    }
    d->flush();
    CHECK(d->queue(frames[0].bytes, 0, 0, out, &error));
    CHECK_EQ(out.size(), size_t(1));
  }
}

// Bytes at random in frames of every type, one decoder for all of them: sound or an error, nothing else.
TEST(media_amr_decoder_hostile) {
  std::mt19937 random(2017);
  for (const bool wide : {false, true}) {
    auto d = decoder(wide);
    std::deque<DecodedBuffer> out;
    std::string error;
    int good = 0, bad = 0;
    for (int round = 0; round < 1500; ++round) {
      Bytes data;
      for (size_t n = 1 + random() % 6; n > 0; --n) {
        Bytes f = frame(wide, int(random() % (round % 4 == 0 ? 16 : wide ? 10 : 9)));
        if (f.empty()) f.push_back(uint8_t(random()));
        for (size_t i = 1; i < f.size(); ++i) f[i] = uint8_t(round % 5 == 0 ? 0xff : random());
        data = std::move(data) + f;
      }
      if (round % 3 == 0) data.resize(1 + random() % data.size());
      data.shrink_to_fit();
      out.clear();
      if (d->queue(data, round, 0, out, &error)) {
        ++good;
        size_t samples = 0;
        for (const DecodedBuffer& b : out) samples += b.data.size() / 2;
        CHECK(samples > 0 && samples <= data.size() * (wide ? 320 : 160));
      } else {
        ++bad;
        CHECK(out.empty());
        d->flush();
      }
    }
    std::printf("  %s : %d tampons décodés, %d refusés\n", wide ? "large bande" : "bande étroite", good, bad);
    CHECK(good > 500 && bad > 50);
  }
  // A buffer of frames of one byte would ask for 320 times its size.
  auto d = decoder(false);
  std::deque<DecodedBuffer> out;
  CHECK(!d->queue(Bytes(size_t(1) << 20, 0x7c), 0, 0, out, nullptr));
  CHECK(out.empty());
}

TEST(media_amr_ndk) {
  NdkProcess process;
  for (const char* name : {"sine440-amrnb.amr", "sine440-amrwb.awb", "sine440-amrnb.3gp", "sine440-amrwb.3gp"}) {
    process.write(name, read_file(name));
    const bool wide = std::string(name).find("amrwb") != std::string::npos;
    const Decoded d = ndk_play(name);
    CHECK_EQ(d.formats, 1);
    CHECK_EQ(d.rate, wide ? 16000 : 8000);
    CHECK_EQ(d.channels, 1);
    CHECK_EQ(fnv(d.bytes), wide ? kWideSound : kNarrowSound);
  }
}
