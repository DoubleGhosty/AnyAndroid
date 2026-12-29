// The recorder of android.media.MediaRecorder (framework-bridge/media_recorder.h): the files it makes of the made-up
// microphone's sine and of drawn pictures, read back by our extractors and decoders. The host's microphone is never
// opened here.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/audio_capture.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_encoder.h"
#include "framework-bridge/media_recorder.h"
#include "framework-bridge/video_input.h"
#include "media_test.h"
#include "test.h"

namespace {

using namespace media_test;
namespace audio = bridge::audio;
using bridge::VideoInput;
using bridge::media::Recording;
using bridge::media::RecorderSettings;

constexpr const char* kAac = "audio/mp4a-latm";

bool without_encoder(const char* mime) {
  std::string why;
  if (bridge::media::encoder_available(mime, &why)) return false;
  std::printf("  (%s : encodeur absent, test non exécuté : %s)\n", mime, why.c_str());
  return true;
}

void microphone(const char* text) { audio::configure_capture(audio::parse_capture_options(text)); }

struct File {
  std::mutex lock;
  Bytes bytes;
  size_t limit = size_t(1) << 30;
};

class Sink final : public bridge::media::MuxerSink {
 public:
  explicit Sink(std::shared_ptr<File> file) : file_(std::move(file)) {}
  bool write_at(uint64_t offset, std::span<const uint8_t> data) override {
    std::lock_guard<std::mutex> guard(file_->lock);
    if (offset + data.size() > file_->limit) return false;
    if (file_->bytes.size() < offset + data.size()) file_->bytes.resize(size_t(offset + data.size()));
    std::copy(data.begin(), data.end(), file_->bytes.begin() + std::ptrdiff_t(offset));
    return true;
  }

 private:
  std::shared_ptr<File> file_;
};

struct Events {
  std::mutex lock;
  std::condition_variable changed;
  std::vector<std::pair<int32_t, int32_t>> list;  // the event, and what

  Recording::Notify function() {
    return [this](int32_t event, int32_t what, int32_t) {
      {
        std::lock_guard<std::mutex> guard(lock);
        list.push_back({event, what});
      }
      changed.notify_all();
    };
  }
  int count(int32_t event, int32_t what) {
    return int(std::count(list.begin(), list.end(), std::pair{event, what}));
  }
  bool wait(int32_t event, int32_t what, int times = 1) {
    std::unique_lock<std::mutex> guard(lock);
    return changed.wait_for(guard, std::chrono::seconds(60), [&] { return count(event, what) >= times; });
  }
};

// Records of `settings` with its microphone, if it has sound.
std::unique_ptr<Recording> recording(const RecorderSettings& settings, std::shared_ptr<VideoInput> pictures = nullptr, bool sound = true) {
  std::string error;
  auto r = Recording::create(settings, sound, std::move(pictures), &error);
  CHECK(r != nullptr);
  if (!r) {
    std::printf("  %s\n", error.c_str());
    return nullptr;
  }
  if (r->has_sound()) r->set_sound(std::make_unique<audio::Record>(r->sound_params()));
  return r;
}

void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct Pcm {
  int32_t rate = 0, channels = 0;
  std::vector<int16_t> samples;
  double seconds() const { return rate ? double(samples.size()) / channels / rate : 0; }
};

// The sound of a file, decoded.
Pcm sound_of(const Bytes& file) {
  Pcm pcm;
  auto x = media_test::open(file);
  CHECK(x != nullptr);
  if (!x) return pcm;
  for (size_t t = 0; t < x->track_count(); ++t) {
    const Format& f = x->container().tracks[t].format;
    if (media_test::text(f, "mime").rfind("audio/", 0) != 0) continue;
    x->select_track(t);
    const CodecConfig config = config_of(f);
    pcm.rate = config.sample_rate, pcm.channels = config.channels;
    std::string error;
    auto decoder = Decoder::create(config, &error);
    CHECK(decoder != nullptr);
    if (!decoder) return pcm;
    std::deque<DecodedBuffer> out;
    for (const Got& g : drain(*x)) CHECK(decoder->queue(g.bytes, g.time_us, 0, out, &error));
    CHECK(decoder->queue({}, 0, bridge::media::kFlagEndOfStream, out, &error));
    for (const DecodedBuffer& b : out) {
      for (size_t i = 0; i + 1 < b.data.size(); i += 2) pcm.samples.push_back(int16_t(uint16_t(b.data[i]) | uint16_t(b.data[i + 1]) << 8));
    }
    return pcm;
  }
  CHECK(!"pas de piste de son");
  return pcm;
}

// The level of `hertz` in the first channel between two times (Goertzel), as a fraction of full scale.
double level_of(const Pcm& pcm, double hertz, double from_s, double to_s) {
  double re = 0, im = 0;
  size_t n = 0;
  for (size_t i = size_t(from_s * pcm.rate); i < size_t(to_s * pcm.rate) && (i + 1) * size_t(pcm.channels) <= pcm.samples.size(); ++i, ++n) {
    const double a = 2 * std::numbers::pi * hertz * double(i) / pcm.rate, x = pcm.samples[i * size_t(pcm.channels)] / 32767.0;
    re += x * std::cos(a), im += x * std::sin(a);
  }
  return n ? 2 * std::sqrt(re * re + im * im) / double(n) : 0;
}

RecorderSettings sound_settings(const char* more = "") {
  RecorderSettings s;
  s.output_format = bridge::media::kRecordMpeg4;
  s.audio_encoder = bridge::media::kRecordAac;
  CHECK_EQ(s.set_parameters("audio-param-sampling-rate=44100;audio-param-number-of-channels=1;audio-param-encoding-bitrate=128000"), 0);
  if (*more) CHECK_EQ(s.set_parameters(more), 0);
  return s;
}

RecorderSettings picture_settings() {
  RecorderSettings s = sound_settings();
  s.video_encoder = bridge::media::kRecordH264;
  s.width = 128, s.height = 96, s.frame_rate = 20;
  s.video_bitrate = 1000000;
  return s;
}

// Draws pictures of one colour that changes each time, about 20 a second, with the times of the clock.
std::vector<int64_t> draw(VideoInput& input, int count, int& drawn) {
  std::vector<int64_t> times;
  static constexpr uint32_t kColors[] = {0xFF2020E0, 0xFF20C020, 0xFFE02020};  // red, green, blue
  for (int i = 0; i < count; ++i, ++drawn) {
    bridge::QueuedImage image;
    image.pixels = std::make_shared<bridge::PixelBuffer>();
    image.pixels->data.assign(128 * 96, kColors[drawn % 3]);
    image.width = 128, image.height = 96;
    image.timestamp = clock::monotonic_nanos();
    times.push_back(image.timestamp / 1000);
    while (!input.has_room(1'000'000'000)) {
    }
    input.queue_image(std::move(image));
    sleep_ms(50);
  }
  return times;
}

}  // namespace

TEST(media_recorder_parameters) {
  RecorderSettings s;
  const int32_t bad = bridge::media::kRecorderBadValue;
  CHECK_EQ(s.set_parameters("max-duration=5000"), 0);
  CHECK_EQ(s.max_duration_us, int64_t(5000000));
  CHECK_EQ(s.set_parameters("max-duration=100"), bad);  // too short to make sense
  CHECK_EQ(s.set_parameters("max-duration=0"), 0);
  CHECK_EQ(s.max_duration_us, int64_t(0));
  CHECK_EQ(s.set_parameters("max-filesize=1024"), bad);
  CHECK_EQ(s.set_parameters("max-filesize=1025"), 0);
  CHECK_EQ(s.max_file_size, int64_t(1025));
  CHECK_EQ(s.set_parameters("max-filesize=-1"), 0);
  CHECK_EQ(s.max_file_size, int64_t(0));
  CHECK_EQ(s.set_parameters("max-duration=99999999999999999999"), bad);
  CHECK_EQ(s.set_parameters("video-param-rotation-angle-degrees=450"), 0);
  CHECK_EQ(s.rotation, 90);
  CHECK_EQ(s.set_parameters("video-param-rotation-angle-degrees=45"), bad);
  CHECK_EQ(s.set_parameters(" audio-param-sampling-rate = 16000 ;audio-param-number-of-channels=2"), 0);
  CHECK_EQ(s.sample_rate, 16000);
  CHECK_EQ(s.channels, 2);
  for (const char* text : {"audio-param-number-of-channels=3", "audio-param-sampling-rate=0", "audio-param-encoding-bitrate=-5",
                           "audio-param-sampling-rate=12x", "audio-param-sampling-rate", "=3", "", "nothing=1", "time-lapse-enable=2",
                           "time-lapse-fps=0", "time-lapse-fps=nan", "param-geotag-latitude=900001", "param-geotag-longitude=-1800001"}) {
    CHECK_EQ(s.set_parameters(text), bad);
  }
  // Those before a refused one stay.
  CHECK_EQ(s.set_parameters("audio-param-sampling-rate=22050;nothing=1"), bad);
  CHECK_EQ(s.sample_rate, 22050);
  CHECK(s.records_sound());
  CHECK_EQ(s.set_parameters("time-lapse-enable=1;time-lapse-fps=2.5"), 0);
  s.frame_rate = 30;
  CHECK(!s.records_sound());
}

TEST(media_recorder_refusals) {
  std::string error;
  const auto refused = [&](RecorderSettings s, bool pictures = false) {
    error.clear();
    auto r = Recording::create(s, true, pictures ? VideoInput::create() : nullptr, &error);
    CHECK(!r);
    CHECK(!error.empty());
  };
  for (int32_t encoder : {2, 4, 5, 6, 7}) {  // AMR WB, HE-AAC, AAC ELD, Vorbis, Opus
    RecorderSettings s = sound_settings();
    s.audio_encoder = encoder;
    refused(s);
  }
  for (int32_t format : {3, 4, 5, 7, 8, 9, 10, 11}) {  // AMR (of AAC), ADIF, RTP, MPEG-2 TS, WebM, HEIF, Ogg
    RecorderSettings s = sound_settings();
    s.output_format = format;
    refused(s);
  }
  for (int32_t encoder : {1, 3, 4, 6, 7, 8, 9}) {  // H.263, MPEG-4, VP8, VP9, Dolby Vision, AV1, APV
    RecorderSettings s = picture_settings();
    s.video_encoder = encoder;
    refused(s, true);
  }
  RecorderSettings s = picture_settings();
  s.output_format = bridge::media::kRecordAacAdts;
  refused(s, true);
  // An AMR file: narrow band and nothing else; the wide band has no encoder.
  s.output_format = bridge::media::kRecordAmrNbFile;
  s.audio_encoder = bridge::media::kRecordAmrNb;
  refused(s, true);
  for (int32_t encoder : {1, 2}) {
    RecorderSettings wide;
    wide.output_format = 4;
    wide.audio_encoder = encoder;
    refused(wide);
  }
}

// MediaRecorder as it comes: AMR narrow band in 3GPP.
TEST(media_recorder_defaults) {
  microphone("tone 1000 44100 1");
  auto r = recording(RecorderSettings{});
  if (!r) return;
  CHECK_EQ(r->sound_params().sample_rate, 8000u);
  CHECK_EQ(r->sound_params().channels, 1u);
  auto file = std::make_shared<File>();
  Events events;
  const int64_t start = clock::monotonic_nanos();
  CHECK(r->start(std::make_unique<Sink>(file), "17", events.function()));
  CHECK_EQ(r->max_amplitude(), 0);
  sleep_ms(1000);
  const int32_t loud = r->max_amplitude();
  r->pause();
  const int64_t paused = clock::monotonic_nanos();
  sleep_ms(900);
  r->resume();
  const int64_t resumed = clock::monotonic_nanos();
  sleep_ms(500);
  CHECK(r->stop());
  const double expected = double(clock::monotonic_nanos() - start - (resumed - paused)) / 1e9;
  CHECK_EQ(events.count(101, 1 << 28 | 1000), 1);

  auto x = media_test::open(file->bytes);
  CHECK(x && x->track_count() == 1);
  if (!x) return;
  CHECK_EQ(media_test::text(x->container().tracks[0].format, "mime"), std::string("audio/3gpp"));
  CHECK(find_box(file->bytes, "damr") > 0);
  x->select_track(0);
  const auto samples = drain(*x);
  CHECK(!samples.empty() && samples[0].time_us == 0);
  // 12.2 kbit/s; the samples hold the frames of 2048 bytes of sound, and follow one another by their length.
  int64_t frames = 0;
  for (const Got& g : samples) {
    CHECK(!g.bytes.empty() && g.bytes.size() % 32 == 0 && g.bytes.size() <= 7 * 32 && g.bytes[0] == 0x3c);
    CHECK(std::abs(g.time_us - frames * 20000) <= 1000);
    frames += int64_t(g.bytes.size() / 32);
  }
  const Pcm pcm = sound_of(file->bytes);
  CHECK_EQ(pcm.rate, 8000);
  if (std::abs(pcm.seconds() - expected) > 0.6) std::printf("  durée %.3f s, attendue %.3f s\n", pcm.seconds(), expected);
  CHECK(std::abs(pcm.seconds() - expected) <= 0.6);
  const double full = level_of(pcm, 1000, 0.5, 0.9);
  CHECK(full > 0.05);
  CHECK(std::abs(double(loud) / 32767 - full) < 0.15 * full + 0.01);
  CHECK(level_of(pcm, 1730, 0.5, 0.9) < 0.05 * full);
}

TEST(media_recorder_amr_file) {
  microphone("tone 1000 44100 1");
  // The settings of a better recorder, brought back to what the encoder takes; then the limits.
  RecorderSettings s = sound_settings("audio-param-number-of-channels=2;max-duration=1000");
  s.output_format = bridge::media::kRecordAmrNbFile;
  s.audio_encoder = bridge::media::kRecordAmrNb;
  for (const bool by_size : {false, true}) {
    if (by_size) {
      CHECK_EQ(s.set_parameters("max-duration=0;max-filesize=1500;audio-param-encoding-bitrate=1000"), 0);
    }
    auto r = recording(s);
    if (!r) return;
    CHECK_EQ(r->sound_params().sample_rate, 8000u);
    CHECK_EQ(r->sound_params().channels, 1u);
    auto file = std::make_shared<File>();
    Events events;
    CHECK(r->start(std::make_unique<Sink>(file), "17", events.function()));
    CHECK(events.wait(2, by_size ? 801 : 800));
    CHECK(r->stop());
    CHECK_EQ(events.list.size(), size_t(1));  // nothing about its track, and no file after it
    auto x = media_test::open(file->bytes);
    CHECK(x != nullptr);
    if (!x) return;
    CHECK_EQ(x->container().extractor, std::string("AMRExtractor"));
    const Pcm pcm = sound_of(file->bytes);
    std::printf("  %zu octets, %.2f s\n", file->bytes.size(), pcm.seconds());
    if (by_size) {
      CHECK(file->bytes.size() < 1506 && file->bytes.size() > 1300);  // less than the limit, but for the head
      CHECK_EQ((file->bytes.size() - 6) % 13, size_t(0));
    } else {
      CHECK(pcm.seconds() > 0.8 && pcm.seconds() < 1.2);  // what starts at the limit is not written; the microphone is late
      CHECK(level_of(pcm, 1000, 0.5, 0.9) > 0.05);
    }
  }
}

TEST(media_recorder_sound) {
  if (without_encoder(kAac)) return;
  microphone("tone 1000 44100 1");
  auto r = recording(sound_settings("param-geotag-latitude=488584;param-geotag-longitude=22945"));
  if (!r) return;
  CHECK_EQ(r->sound_params().sample_rate, 44100u);
  auto file = std::make_shared<File>();
  Events events;
  const int64_t start = clock::monotonic_nanos();
  CHECK(r->start(std::make_unique<Sink>(file), "17", events.function()));
  CHECK_EQ(r->max_amplitude(), 0);  // the first call starts the watch
  sleep_ms(1000);
  const int32_t loud = r->max_amplitude();
  r->pause();
  r->pause();
  const int64_t paused = clock::monotonic_nanos();
  sleep_ms(900);
  r->resume();
  const int64_t resumed = clock::monotonic_nanos();
  sleep_ms(700);
  CHECK(r->stop());
  const double expected = double(clock::monotonic_nanos() - start - (resumed - paused)) / 1e9;
  CHECK(!r->stop());  // once
  CHECK_EQ(events.count(101, 1 << 28 | 1000), 1);
  CHECK_EQ(events.list.size(), size_t(1));

  auto x = media_test::open(file->bytes);
  CHECK(x && x->track_count() == 1);
  if (!x) return;
  x->select_track(0);
  const auto samples = drain(*x);
  CHECK(!samples.empty() && samples[0].time_us == 0);
  // 30 ms of the pause are left, and the capture is a little behind.
  const double last = samples.empty() ? 0 : double(samples.back().time_us) / 1e6;
  if (std::abs(last - expected) > 0.6) std::printf("  durée %.3f s, attendue %.3f s\n", last, expected);
  CHECK(std::abs(last - expected) <= 0.6);  // and the pause lasted longer
  const Pcm pcm = sound_of(file->bytes);
  CHECK_EQ(pcm.rate, 44100);
  const double full = level_of(pcm, 1000, 0.5, 0.9);
  CHECK(full > 0.05);
  CHECK(std::abs(double(loud) / 32767 - full) < 0.1 * full + 0.01);
  // The first 300 ms fade in.
  const double faded = level_of(pcm, 1000, 0.05, 0.15);
  CHECK(faded > 0.02 * full && faded < 0.6 * full);
  CHECK(level_of(pcm, 1730, 0.5, 0.9) < 0.05 * full);
  CHECK(file->bytes.size() > 100);
  CHECK(find_box(file->bytes, "\xA9xyz") < file->bytes.size());
}

TEST(media_recorder_adts) {
  if (without_encoder(kAac)) return;
  microphone("tone 1000 44100 1");
  RecorderSettings s = sound_settings("max-duration=600");
  s.output_format = bridge::media::kRecordAacAdts;
  s.sample_rate = 8000;  // the encoder has none so low
  auto r = recording(s);
  if (!r) return;
  CHECK(r->sound_params().sample_rate > 8000u);
  auto file = std::make_shared<File>();
  Events events;
  CHECK(r->start(std::make_unique<Sink>(file), "17", events.function()));
  CHECK(events.wait(2, 800));
  CHECK(r->stop());
  CHECK_EQ(events.list.size(), size_t(1));
  const Pcm pcm = sound_of(file->bytes);
  CHECK(pcm.seconds() > 0.55 && pcm.seconds() < 1.0);
  CHECK(level_of(pcm, 1000, 0.4, 0.6) > 0.05);
}

TEST(media_recorder_file_size) {
  if (without_encoder(kAac)) return;
  microphone("tone 1000 44100 1");
  constexpr int64_t kLimit = 16000;
  auto r = recording(sound_settings("max-filesize=16000"));
  if (!r) return;
  auto first = std::make_shared<File>(), second = std::make_shared<File>(), third = std::make_shared<File>();
  Events events;
  CHECK(r->start(std::make_unique<Sink>(first), "17", events.function()));
  CHECK(r->set_next_file(std::make_unique<Sink>(second)));
  CHECK(!r->set_next_file(std::make_unique<Sink>(third)));  // one waits already
  CHECK(events.wait(2, 803));
  CHECK(events.wait(2, 801));  // nothing follows the second
  CHECK_EQ(events.count(2, 802), 2);
  CHECK(r->stop());
  CHECK_EQ(events.count(2, 803), 1);
  CHECK_EQ(events.count(2, 801), 1);
  for (const auto& f : {first, second}) {
    CHECK(int64_t(f->bytes.size()) <= kLimit);
    CHECK(int64_t(f->bytes.size()) > kLimit / 2);
    const Pcm pcm = sound_of(f->bytes);
    CHECK(pcm.seconds() > 0.3);
    CHECK(level_of(pcm, 1000, 0.3, pcm.seconds()) > 0.05);
  }
  CHECK(third->bytes.empty());
}

TEST(media_recorder_write_failure) {
  if (without_encoder(kAac)) return;
  microphone("tone 1000 44100 1");
  auto r = recording(sound_settings());
  if (!r) return;
  auto file = std::make_shared<File>();
  file->limit = 6000;
  Events events;
  CHECK(r->start(std::make_unique<Sink>(file), "17", events.function()));
  CHECK(events.wait(1, 1));
  CHECK(!r->stop());
  CHECK_EQ(events.count(1, 1), 1);
}

TEST(media_recorder_pictures) {
  if (without_encoder(kAac) || without_encoder("video/avc")) return;
  microphone("tone 1000 44100 1");
  const std::string avc = "video/avc", hevc = "video/hevc";
  for (const auto& [mime, sound] : {std::pair{avc, true}, {avc, false}, {hevc, true}}) {
    if (without_encoder(mime.c_str())) continue;
    auto input = VideoInput::create();
    RecorderSettings s = picture_settings();
    if (mime == hevc) s.video_encoder = bridge::media::kRecordHevc;
    s.rotation = 90;
    auto r = recording(s, input, sound);
    if (!r) return;
    CHECK_EQ(r->has_sound(), sound);
    auto file = std::make_shared<File>();
    Events events;
    int drawn = 0;
    draw(*input, 6, drawn);  // before the start: left out, and nobody waits
    CHECK(r->start(std::make_unique<Sink>(file), "17", events.function()));
    sleep_ms(120);
    drawn = 0;
    const auto before_pause = draw(*input, 12, drawn);
    const int64_t paused = clock::monotonic_nanos() / 1000;
    r->pause();
    int unseen = 0;
    draw(*input, 8, unseen);
    const int64_t resumed = clock::monotonic_nanos() / 1000;
    r->resume();
    const auto after_pause = draw(*input, 12, drawn);
    CHECK(r->stop());

    auto x = media_test::open(file->bytes);
    CHECK(x && x->track_count() == (sound ? 2u : 1u));
    if (!x) return;
    const Format& f = x->container().tracks[0].format;
    CHECK_EQ(media_test::text(f, "mime"), mime);
    CHECK_EQ(number(f, "width"), int64_t(128));
    CHECK_EQ(number(f, "rotation-degrees"), int64_t(90));
    x->select_track(0);
    const auto samples = drain(*x);
    CHECK_EQ(samples.size(), size_t(24));
    if (samples.size() != 24) return;
    CHECK(samples[0].sync);
    CHECK(samples[12].sync);  // the first after the pause
    int64_t before = -1;
    for (const Got& g : samples) {
      CHECK(g.time_us > before);
      before = g.time_us;
    }
    // The pause leaves 30 ms.
    const int64_t gap = after_pause.front() - before_pause.back() - (resumed - paused) + 30000;
    CHECK(std::abs(samples[12].time_us - samples[11].time_us - gap) < 100000);

    CodecConfig config;
    config.mime = mime;
    config.width = 128, config.height = 96;
    config.csd0 = buffer(f, "csd-0"), config.csd1 = buffer(f, "csd-1");
    std::string error;
    auto decoder = Decoder::create(config, &error);
    CHECK(decoder != nullptr);
    if (!decoder) return;
    std::deque<DecodedBuffer> out;
    for (const Got& g : samples) CHECK(decoder->queue(g.bytes, g.time_us, 0, out, &error));
    CHECK(decoder->queue({}, 0, bridge::media::kFlagEndOfStream, out, &error));
    static constexpr int kWant[3][3] = {{81, 97, 227}, {120, 77, 63}, {64, 222, 116}};  // of draw's colours, about
    size_t n = 0;
    for (const DecodedBuffer& b : out) {
      if (b.data.size() != 128 * 96 * 3 / 2) continue;
      const int got[3] = {b.data[48 * 128 + 64], b.data[128 * 96 + 24 * 64 + 32], b.data[128 * 96 * 5 / 4 + 24 * 64 + 32]};
      int nearest = -1, best = 1000;
      for (int c = 0; c < 3; ++c) {
        const int by = std::abs(got[0] - kWant[c][0]) + std::abs(got[1] - kWant[c][1]) + std::abs(got[2] - kWant[c][2]);
        if (by < best) best = by, nearest = c;
      }
      if (best > 45) std::printf("  image %zu : %d %d %d\n", n, got[0], got[1], got[2]);
      CHECK(best <= 45);
      CHECK_EQ(nearest, int(n % 3));
      ++n;
    }
    CHECK_EQ(n, size_t(24));
    if (sound) CHECK(level_of(sound_of(file->bytes), 1000, 0.5, 1.0) > 0.05);
  }
}

TEST(media_recorder_without_a_picture) {
  if (without_encoder("video/avc")) return;
  auto input = VideoInput::create();
  auto r = recording(picture_settings(), input, false);
  if (!r) return;
  auto file = std::make_shared<File>();
  Events events;
  CHECK(r->start(std::make_unique<Sink>(file), "17", events.function()));
  CHECK(!r->stop());  // an empty track is malformed
  // Prepared, and never started.
  auto again = recording(picture_settings(), input, false);
  again = nullptr;
}
