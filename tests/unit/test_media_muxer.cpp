// The MP4 writer of android.media.MediaMuxer and AMediaMuxer (media_muxer.h): the files it writes, read back by the
// extractors of media_extractor.h, and their boxes.
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_extractor.h"
#include "framework-bridge/media_muxer.h"
#include "media_test.h"
#include "test.h"

namespace {

using namespace media_test;
using bridge::media::Muxer;
using bridge::media::MuxerSink;

class MemorySink : public MuxerSink {
 public:
  explicit MemorySink(Bytes& out, size_t limit) : out_(out), limit_(limit) {}
  bool write_at(uint64_t offset, std::span<const uint8_t> data) override {
    if (offset + data.size() > limit_) return false;
    if (out_.size() < offset + data.size()) out_.resize(size_t(offset + data.size()));
    std::copy(data.begin(), data.end(), out_.begin() + long(offset));
    return true;
  }

 private:
  Bytes& out_;
  size_t limit_;
};

std::unique_ptr<Muxer> muxer(Bytes& file, size_t limit = size_t(1) << 30, const char* release = "17") {
  return Muxer::create(Muxer::kMpeg4, std::make_unique<MemorySink>(file, limit), release);
}

// Every sample of the source's tracks, in the extractor's order.
std::vector<Got> copy(Extractor& from, Muxer& to) {
  for (size_t t = 0; t < from.track_count(); ++t) {
    CHECK_EQ(to.add_track(from.container().tracks[t].format), int64_t(t));
    from.select_track(t);
  }
  CHECK(to.start());
  auto samples = drain(from);
  for (const Got& g : samples) CHECK(to.write_sample(g.track, g.bytes, g.time_us, g.sync ? 1u : 0u));
  return samples;
}

std::vector<Got> all(Extractor& x) {
  for (size_t t = 0; t < x.track_count(); ++t) x.select_track(t);
  return drain(x);
}

void check_same(const std::vector<Got>& a, const std::vector<Got>& b) {
  CHECK_EQ(a.size(), b.size());
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
    CHECK_EQ(a[i].track, b[i].track);
    CHECK_EQ(a[i].time_us, b[i].time_us);
    CHECK_EQ(a[i].sync, b[i].sync);
    CHECK(a[i].bytes == b[i].bytes);
  }
}

Format video_format(const char* mime = "video/avc") {
  Format f;
  f.set_string("mime", mime);
  f.set_int32("width", 80);
  f.set_int32("height", 60);
  return f;
}
const Bytes kSps = {0, 0, 0, 1, 0x67, 0x64, 0x00, 0x0a, 0xac}, kPps = {0, 0, 0, 1, 0x68, 0xeb, 0xe3};
Format avc_format() {
  Format f = video_format();
  f.set_buffer("csd-0", kSps);
  f.set_buffer("csd-1", kPps);
  return f;
}
Format aac_format(int32_t rate = 48000) {
  Format f;
  f.set_string("mime", "audio/mp4a-latm");
  f.set_int32("sample-rate", rate);
  f.set_int32("channel-count", 1);
  f.set_buffer("csd-0", {0x11, 0x88});
  return f;
}
Bytes picture(uint8_t n) { return {0, 0, 0, 1, 0x65, n, 0x80}; }

std::vector<int64_t> times_of(const std::vector<Got>& samples, size_t track) {
  std::vector<int64_t> out;
  for (const Got& g : samples) {
    if (g.track == track) out.push_back(g.time_us);
  }
  return out;
}

}  // namespace

TEST(media_muxer_copies_a_video_with_its_sound) {
  auto from = open(read_file("testsrc2-sine440.mp4"));
  Bytes file;
  auto to = muxer(file);
  CHECK(to->set_orientation(270));
  CHECK(to->set_location(488584, -22945));
  const auto samples = copy(*from, *to);
  CHECK_EQ(samples.size(), size_t(15));
  CHECK_EQ(to->track_count(), int64_t(2));
  CHECK(to->stop());
  CHECK_EQ(to->track_count(), int64_t(-1));
  CHECK(!to->stop());

  auto back = open(file);
  CHECK(back != nullptr);
  CHECK_EQ(back->track_count(), size_t(2));
  const Format &video = back->container().tracks[0].format, &sound = back->container().tracks[1].format;
  const Format &video0 = from->container().tracks[0].format, &sound0 = from->container().tracks[1].format;
  CHECK_EQ(text(video, "mime"), std::string("video/avc"));
  CHECK(buffer(video, "csd-0") == buffer(video0, "csd-0"));
  CHECK(buffer(video, "csd-1") == buffer(video0, "csd-1"));
  CHECK_EQ(number(video, "width"), int64_t(80));
  CHECK_EQ(number(video, "rotation-degrees"), int64_t(270));
  CHECK(buffer(sound, "csd-0") == buffer(sound0, "csd-0"));
  CHECK_EQ(number(sound, "sample-rate"), int64_t(44100));
  check_same(all(*back), samples);

  // The moov is small enough for the space kept before the samples: the file plays while it downloads.
  CHECK_EQ(find_box(file, "ftyp"), size_t(0));
  CHECK_EQ(find_box(file, "moov"), size_t(24));
  CHECK(find_box(file, "free") < find_box(file, "mdat"));
  const size_t mdat = find_box(file, "mdat");
  CHECK_EQ(be32_at(file, mdat), 1u);
  CHECK_EQ(be32_at(file, mdat + 12), uint32_t(file.size() - mdat));
  const size_t place = find_box(file, "\xA9xyz");
  CHECK_EQ(std::string(file.begin() + long(place) + 12, file.begin() + long(place) + 30), std::string("+48.8584-002.2945/"));
}

TEST(media_muxer_copies_hevc) {
  auto from = open(read_file("testsrc2-hevc.mkv"));
  Bytes file;
  auto to = muxer(file);
  const auto samples = copy(*from, *to);
  CHECK(!samples.empty());
  CHECK(to->stop());
  auto back = open(file);
  CHECK(back != nullptr);
  const Format& f = back->container().tracks[0].format;
  CHECK_EQ(text(f, "mime"), std::string("video/hevc"));
  CHECK(buffer(f, "csd-0") == buffer(from->container().tracks[0].format, "csd-0"));
  CHECK_EQ(number(f, "profile"), number(from->container().tracks[0].format, "profile"));
  CHECK_EQ(number(f, "level"), number(from->container().tracks[0].format, "level"));
  const auto got = all(*back);
  CHECK_EQ(got.size(), samples.size());
  // Matroska counts in milliseconds; the MP4 keeps those times to a tick of 1/90000 s.
  for (size_t i = 0; i < got.size(); ++i) {
    CHECK(got[i].bytes == samples[i].bytes);
    CHECK(std::abs(got[i].time_us - samples[i].time_us) <= 12);
  }
}

// Pictures decoded in another order than they are shown: the times come back as they were given.
TEST(media_muxer_pictures_out_of_order) {
  const std::vector<int64_t> times = {0, 160000, 80000, 40000, 120000, 320000, 240000, 200000, 280000};
  Bytes file;
  auto to = muxer(file);
  CHECK_EQ(to->add_track(avc_format()), int64_t(0));
  CHECK_EQ(to->add_track(aac_format()), int64_t(1));
  CHECK(to->start());
  for (size_t i = 0; i < times.size(); ++i) CHECK(to->write_sample(0, picture(uint8_t(i)), times[i], i == 0 ? 1 : 0));
  for (int64_t i = 0; i < 12; ++i) CHECK(to->write_sample(1, Bytes{1, 2, uint8_t(i)}, i * 1024 * 1000000 / 48000, 1));
  CHECK(to->stop());
  auto back = open(file);
  CHECK(back != nullptr);
  const auto got = all(*back);
  const auto pictures = times_of(got, 0), sounds = times_of(got, 1);
  CHECK_EQ(pictures.size(), times.size());
  for (size_t i = 0; i < pictures.size(); ++i) CHECK(std::abs(pictures[i] - times[i]) <= 12);
  CHECK_EQ(sounds.size(), size_t(12));
  CHECK(std::abs(sounds[0]) <= 100);
  find_box(file, "ctts");
  find_box(file, "elst");
}

// A track that starts later than the other keeps its distance, by an edit list.
TEST(media_muxer_late_start) {
  Bytes file;
  auto to = muxer(file);
  to->add_track(avc_format());
  to->add_track(aac_format());
  CHECK(to->start());
  for (int64_t i = 0; i < 4; ++i) CHECK(to->write_sample(0, picture(uint8_t(i)), 1000000 + i * 40000, i == 0 ? 1 : 0));
  for (int64_t i = 0; i < 4; ++i) CHECK(to->write_sample(1, Bytes{1, 2, 3}, 1500000 + i * 20000, 1));
  CHECK(to->stop());
  auto back = open(file);
  const auto got = all(*back);
  CHECK_EQ(times_of(got, 0)[0], int64_t(0));
  CHECK_EQ(times_of(got, 1)[0], int64_t(500000));
  CHECK_EQ(times_of(got, 1)[3], int64_t(560000));
}

// Two tracks of a minute: chunks of a second in turn; a moov too big for the space kept goes behind.
TEST(media_muxer_chunks_and_a_big_moov) {
  Bytes file;
  auto to = muxer(file);
  to->add_track(avc_format());
  to->add_track(aac_format());
  CHECK(to->start());
  std::vector<Got> given;
  for (int64_t i = 0; i < 1500; ++i) {
    CHECK(to->write_sample(0, picture(uint8_t(i)) + Bytes(size_t(i % 7), 9), i * 40000, i % 25 == 0 ? 1 : 0));
    CHECK(to->write_sample(1, Bytes(size_t(1 + i % 11), 5), i * 40000, 1));
  }
  CHECK(to->stop());
  CHECK(find_box(file, "moov") > find_box(file, "mdat"));
  const size_t free_box = find_box(file, "free");
  CHECK_EQ(free_box + be32_at(file, free_box), find_box(file, "mdat"));
  auto back = open(file);
  CHECK(back != nullptr);
  const auto got = all(*back);
  CHECK_EQ(got.size(), size_t(3000));
  size_t pictures = 0, sounds = 0;
  bool same = true;
  for (const Got& g : got) {
    const auto i = int64_t(g.track == 0 ? pictures++ : sounds++);
    const Bytes want = g.track == 0 ? picture(uint8_t(i)) + Bytes(size_t(i % 7), 9) : Bytes(size_t(1 + i % 11), 5);
    same = same && g.bytes == want && g.time_us == i * 40000 && g.sync == (g.track == 1 || i % 25 == 0);
  }
  CHECK(same);
  // A chunk is counted from its first picture whose time is not 0, and closed once more than a second is in it: 28
  // pictures, then 26 a chunk, and the 16 left.
  const size_t stsc = find_box(file, "stsc") + 12;
  const std::vector<uint32_t> want = {3, 1, 28, 1, 2, 26, 1, 58, 16, 1};
  for (size_t i = 0; i < want.size(); ++i) CHECK_EQ(be32_at(file, stsc + 4 * i), want[i]);
}

// The configuration may come as a sample, and pictures before the first key frame are left out.
TEST(media_muxer_configuration_in_a_sample) {
  Bytes file;
  auto to = muxer(file);
  to->add_track(video_format());
  CHECK(to->start());
  CHECK(to->write_sample(0, kSps + kPps, 0, Muxer::kCodecConfig));
  CHECK(to->write_sample(0, picture(1), 0, 0));
  CHECK(to->write_sample(0, picture(2), 40000, 1));
  CHECK(to->write_sample(0, picture(3), 80000, 0));
  CHECK(to->write_sample(0, {}, 200000, Muxer::kEndOfStream));
  CHECK(!to->write_sample(0, picture(4), 240000, 0));
  CHECK(to->stop());
  auto back = open(file);
  const Format& f = back->container().tracks[0].format;
  CHECK(buffer(f, "csd-0") == kSps);
  CHECK(buffer(f, "csd-1") == kPps);
  CHECK_EQ(number(f, "durationUs"), int64_t(160000));  // the last picture lasts until the end of the stream
  const auto got = all(*back);
  CHECK_EQ(got.size(), size_t(2));
  CHECK(got[0].bytes == picture(2));
}

TEST(media_muxer_refusals) {
  Bytes file;
  CHECK(Muxer::create(Muxer::kWebm, std::make_unique<MemorySink>(file, 100), "17") == nullptr);
  auto to = muxer(file);
  CHECK(!to->set_orientation(45));
  CHECK(!to->set_location(900001, 0));
  CHECK(!to->write_sample(0, picture(1), 0, 1));
  CHECK(!to->stop());
  CHECK(to->add_track(video_format("video/x-vnd.on2.vp9")) < 0);
  Format unsized = avc_format();
  unsized.set_int32("height", 0);
  CHECK(to->add_track(unsized) < 0);
  CHECK(!to->start());
  CHECK(to->add_track(avc_format()) < 0);
  CHECK(!to->stop());

  // No configuration, sound out of order, and a disk that is full: stop says so.
  to = muxer(file);
  to->add_track(video_format());
  CHECK(to->start());
  CHECK(to->write_sample(0, picture(1), 0, 1));
  CHECK(!to->stop());
  to = muxer(file);
  to->add_track(aac_format());
  CHECK(to->start());
  CHECK(to->write_sample(0, Bytes{1}, 40000, 1));
  CHECK(to->write_sample(0, Bytes{1}, 20000, 1));
  CHECK(!to->write_sample(0, Bytes{1}, 60000, 1));
  CHECK(!to->stop());
  to = muxer(file, 4000);
  to->add_track(aac_format());
  CHECK(to->start());
  CHECK(to->write_sample(0, Bytes(2000, 1), 0, 1));
  CHECK(!to->write_sample(0, Bytes(2000, 1), 20000, 1));
  CHECK(!to->stop());

  // A track without samples does not spoil the file.
  Bytes sound;
  to = muxer(sound);
  to->add_track(aac_format());
  to->add_track(avc_format());
  CHECK(to->start());
  for (int64_t i = 0; i < 3; ++i) CHECK(to->write_sample(0, Bytes{1, 2}, i * 21333, 1));
  CHECK(to->stop());
  CHECK(open(sound) != nullptr);
}

// AMediaMuxer, as a library calls it.
TEST(media_muxer_ndk) {
  NdkProcess process;
  process.write("in.mp4", read_file("testsrc2-sine440.mp4"));
  auto open_fd = [](const char* path, int flags) {
    return reinterpret_cast<int(AA_SYSV*)(const char*, int, int)>(bionic::lookup("open"))(path, flags, 0644);
  };
  auto close_fd = [](int fd) { reinterpret_cast<int(AA_SYSV*)(int)>(bionic::lookup("close"))(fd); };
  void* x = ndk<void*>("AMediaExtractor_new");
  const int in = open_fd("/data/in.mp4", 0);
  CHECK_EQ(ndk<int32_t>("AMediaExtractor_setDataSourceFd", x, in, int64_t(0), int64_t(1) << 40), 0);
  close_fd(in);
  CHECK(ndk<void*>("AMediaMuxer_new", -1, int32_t(0)) == nullptr);
  const int out = open_fd("/data/out.mp4", 01 | 0100 | 01000);  // O_WRONLY | O_CREAT | O_TRUNC
  void* m = ndk<void*>("AMediaMuxer_new", out, int32_t(0));
  close_fd(out);
  CHECK(m != nullptr);
  for (size_t t = 0; t < 2; ++t) {
    void* f = ndk<void*>("AMediaExtractor_getTrackFormat", x, t);
    CHECK_EQ(ndk<int64_t>("AMediaMuxer_addTrack", m, f), int64_t(t));
    ndk<int32_t>("AMediaFormat_delete", f);
    CHECK_EQ(ndk<int32_t>("AMediaExtractor_selectTrack", x, t), 0);
  }
  CHECK_EQ(ndk<int32_t>("AMediaMuxer_setOrientationHint", m, int32_t(180)), 0);
  CHECK_EQ(ndk<int32_t>("AMediaMuxer_setOrientationHint", m, int32_t(1)), -10000);
  CHECK_EQ(ndk<int32_t>("AMediaMuxer_setLocation", m, 10.5f, 20.25f), 0);
  CHECK_EQ(ndk<int64_t>("AMediaMuxer_getTrackCount", m), int64_t(2));
  void* f = ndk<void*>("AMediaMuxer_getTrackFormat", m, size_t(1));
  CHECK(f != nullptr);
  ndk<int32_t>("AMediaFormat_delete", f);
  CHECK(ndk<void*>("AMediaMuxer_getTrackFormat", m, size_t(2)) == nullptr);
  CHECK_EQ(ndk<int32_t>("AMediaMuxer_start", m), 0);
  Bytes sample(65536);
  int count = 0;
  for (;;) {
    const int64_t n = ndk<int64_t>("AMediaExtractor_readSampleData", x, sample.data() + 16, sample.size() - 16);
    if (n < 0) break;
    const NdkBufferInfo info{16, int32_t(n), ndk<int64_t>("AMediaExtractor_getSampleTime", x), ndk<uint32_t>("AMediaExtractor_getSampleFlags", x)};
    const auto track = size_t(ndk<int32_t>("AMediaExtractor_getSampleTrackIndex", x));
    CHECK_EQ(ndk<int32_t>("AMediaMuxer_writeSampleData", m, track, static_cast<const uint8_t*>(sample.data()), &info), 0);
    ++count;
    ndk<bool>("AMediaExtractor_advance", x);
  }
  CHECK_EQ(count, 15);
  CHECK_EQ(ndk<int32_t>("AMediaMuxer_stop", m), 0);
  CHECK_EQ(ndk<int32_t>("AMediaMuxer_stop", m), -10000);
  CHECK_EQ(ndk<int32_t>("AMediaMuxer_delete", m), 0);
  ndk<int32_t>("AMediaExtractor_delete", x);

  std::ifstream written(process.dir / "out.mp4", std::ios::binary);
  auto back = open(Bytes(std::istreambuf_iterator<char>(written), std::istreambuf_iterator<char>()));
  CHECK(back != nullptr);
  auto from = open(read_file("testsrc2-sine440.mp4"));
  CHECK_EQ(number(back->container().tracks[0].format, "rotation-degrees"), int64_t(180));
  check_same(all(*back), all(*from));
}
