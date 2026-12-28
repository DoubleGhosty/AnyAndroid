// The audio input (framework-bridge/audio_capture.h) on its made-up microphone, a sine: what a recording holds,
// its rate and format, its events, its silences. The host's microphone is never opened here.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/audio_capture.h"
#include "test.h"

using namespace aa;
namespace audio = bridge::audio;

namespace {

void use(const char* microphone) { audio::configure_capture(audio::parse_capture_options(microphone)); }

std::vector<uint8_t> read_frames(audio::Record& record, size_t frames) {
  std::vector<uint8_t> out(frames * record.frame_size());
  const int64_t deadline = clock::monotonic_nanos() + 5'000'000'000;
  for (size_t done = 0; done < out.size() && clock::monotonic_nanos() < deadline;) {
    done += record.read(out.data() + done, out.size() - done);
    if (done < out.size()) record.wait(1, 50);
  }
  return out;
}

// The level of one frequency in the samples of a channel (Goertzel), 1 for a sine at full scale.
double level(const std::vector<float>& s, double hertz, double rate) {
  double re = 0, im = 0, weight = 0;
  for (size_t i = 0; i < s.size(); i++) {
    const double window = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * double(i) / double(s.size()));
    const double angle = 2 * std::numbers::pi * hertz * double(i) / rate;
    re += double(s[i]) * std::cos(angle) * window;
    im += double(s[i]) * std::sin(angle) * window;
    weight += window;
  }
  return 2 * std::hypot(re, im) / weight;
}

std::vector<float> pcm16(const std::vector<uint8_t>& bytes, size_t channels, size_t channel) {
  std::vector<float> out;
  for (size_t at = channel * 2; at + 2 <= bytes.size(); at += channels * 2) {
    int16_t v;
    std::memcpy(&v, bytes.data() + at, 2);
    out.push_back(float(v) / 32768);
  }
  return out;
}

audio::RecordParams params(uint32_t rate, uint32_t channels, audio::Format format, size_t frames) {
  audio::RecordParams p;
  p.sample_rate = rate;
  p.channels = channels;
  p.format = format;
  p.frame_count = frames;
  return p;
}

}  // namespace

TEST(capture_options_read_the_environment) {
  using Kind = audio::CaptureOptions::Kind;
  CHECK(audio::parse_capture_options(nullptr).kind == Kind::kHost);
  CHECK(audio::parse_capture_options("").kind == Kind::kHost);
  CHECK(audio::parse_capture_options("none").kind == Kind::kNone);
  const auto tone = audio::parse_capture_options("tone 1000 44100 2");
  CHECK(tone.kind == Kind::kTone);
  CHECK_EQ(tone.tone_hz, 1000u);
  CHECK_EQ(tone.sample_rate, 44100u);
  CHECK_EQ(tone.channels, 2u);
  CHECK_EQ(tone.lasts_ms, 0u);
  CHECK_EQ(audio::parse_capture_options("tone 1000 44100 2 250").lasts_ms, 250u);
  CHECK_EQ(audio::parse_capture_options("tone").tone_hz, 440u);
  // What makes no sense never opens the real microphone.
  CHECK(audio::parse_capture_options("tone 30000 48000").kind == Kind::kNone);
  CHECK(audio::parse_capture_options("tone 100 1").kind == Kind::kNone);
  CHECK(audio::parse_capture_options("micro").kind == Kind::kNone);
}

TEST(capture_gives_the_device_s_frames_as_they_are) {
  use("tone 1000 48000 1");
  CHECK(audio::microphone_present());
  audio::Record record(params(48000, 1, audio::Format::kPcm16, 4800));
  CHECK(record.start());
  const auto got = pcm16(read_frames(record, 4800), 1, 0);
  record.stop();
  CHECK_EQ(got.size(), size_t(4800));
  // The sine from its beginning, sample by sample.
  double worst = 0;
  for (size_t i = 0; i < got.size(); i++) {
    worst = std::max(worst, std::abs(double(got[i]) - 0.5 * std::sin(2 * std::numbers::pi * double(i % 48) / 48)));
  }
  CHECK(worst < 1.0 / 32768);
}

TEST(capture_changes_rate_channels_and_format) {
  use("tone 1000 48000 1");
  for (const uint32_t rate : {8000u, 16000u, 22050u, 44100u, 96000u}) {
    audio::Record record(params(rate, 2, audio::Format::kPcm16, rate / 5));
    CHECK(record.start());
    const auto bytes = read_frames(record, rate / 5);
    record.stop();
    for (size_t channel = 0; channel < 2; channel++) {
      auto s = pcm16(bytes, 2, channel);
      s.erase(s.begin(), s.begin() + ptrdiff_t(rate / 100));  // the filter's first frames
      CHECK(std::abs(level(s, 1000, rate) - 0.5) < 0.005);
      CHECK(level(s, 1500, rate) < 0.001);
    }
  }
  // What a lower rate cannot hold is not folded into it: 6 kHz would be heard at 2 kHz.
  use("tone 6000 48000 2");
  audio::Record record(params(8000, 1, audio::Format::kFloat, 2000));
  CHECK(record.start());
  const auto bytes = read_frames(record, 2000);
  record.stop();
  std::vector<float> s(2000);
  std::memcpy(s.data(), bytes.data(), bytes.size());
  s.erase(s.begin(), s.begin() + 80);
  CHECK(level(s, 2000, 8000) < 0.0005);
}

// Channels asked by their number are the device's own, silent when it does not have them.
TEST(capture_gives_channels_by_their_number) {
  use("tone 1000 48000 2");
  audio::RecordParams p = params(48000, 2, audio::Format::kPcm16, 4800);
  p.index_mask = 0b101;  // the first and the third
  audio::Record record(p);
  CHECK(record.start());
  const auto bytes = read_frames(record, 4800);
  record.stop();
  CHECK(std::abs(level(pcm16(bytes, 2, 0), 1000, 48000) - 0.5) < 0.005);
  for (const float x : pcm16(bytes, 2, 1)) CHECK_EQ(x, 0.0f);
}

TEST(capture_writes_every_sample_format) {
  struct Case {
    audio::Format format;
    std::vector<uint8_t> four;
  };
  const Case cases[] = {{audio::Format::kPcm8, {128, 192, 128, 64}},
                        {audio::Format::kPcm16, {0, 0, 0, 0x40, 0, 0, 0, 0xC0}},
                        {audio::Format::kPcm24, {0, 0, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 0xC0}},
                        {audio::Format::kPcm32, {0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 0, 0, 0xC0}}};
  for (const Case& c : cases) {
    use("tone 12000 48000 1");  // from its beginning: 0, a half, 0, minus a half
    audio::Record record(params(48000, 1, c.format, 2880));
    CHECK(record.start());
    CHECK(read_frames(record, 4) == c.four);
    record.stop();
  }
}

TEST(capture_counts_marks_and_restarts) {
  use("tone 440 48000 1");
  audio::Record record(params(48000, 1, audio::Format::kPcm16, 9600));
  record.set_marker(1000);
  record.set_update_period(2000);
  int64_t frames = -1, when = 0;
  CHECK(!record.timestamp(frames, when));
  const int64_t before = clock::monotonic_nanos();
  CHECK(record.start());
  read_frames(record, 5000);
  record.stop();
  const uint32_t stopped = record.position();
  CHECK(stopped >= 5000);
  CHECK(record.timestamp(frames, when));
  CHECK_EQ(frames, int64_t(stopped));
  CHECK(when > before);
  CHECK(when <= clock::monotonic_nanos());
  std::vector<uint32_t> marks, periods;
  for (const auto& e : record.take_events()) {
    (e.kind == audio::RecordEvent::Kind::kMarker ? marks : periods).push_back(e.position);
  }
  CHECK(marks == std::vector<uint32_t>{1000});
  CHECK(periods.size() >= 2);
  CHECK_EQ(periods[0], 2000u);
  CHECK_EQ(periods[1], 4000u);
  // What was there when it stopped can still be read; a new start counts from 0, and marks again.
  std::vector<uint8_t> rest(record.available() * 2);
  CHECK_EQ(record.read(rest.data(), rest.size()), rest.size());
  CHECK_EQ(record.read(rest.data(), rest.size()), size_t(0));
  CHECK(record.start());
  read_frames(record, 1500);
  record.stop();
  CHECK(record.position() < stopped);
  const auto again = record.take_events();
  CHECK(!again.empty() && again[0].kind == audio::RecordEvent::Kind::kMarker);
  CHECK_EQ(again[0].position, 1000u);
}

TEST(capture_loses_what_nobody_reads) {
  use("tone 440 48000 1");
  size_t notification = 0;
  const size_t least = audio::record_frame_count(48000, 0, notification);
  CHECK_EQ(least, size_t(2880));
  CHECK_EQ(notification, size_t(960));
  CHECK_EQ(audio::record_frame_count(48000, 5000, notification), size_t(5000));
  audio::Record record(params(48000, 1, audio::Format::kPcm16, least));
  CHECK(record.start());
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK_EQ(record.available(), least);
  CHECK_EQ(record.position(), uint32_t(least));
  CHECK_EQ(record.overruns(), 1u);
  record.stop();
}

TEST(capture_of_a_silenced_or_muted_recording_is_silent) {
  use("tone 1000 48000 1");
  auto p = params(48000, 1, audio::Format::kPcm16, 9600);
  p.port = 77;
  const auto loudest = [&] {
    audio::Record record(p);
    CHECK(record.start());
    const auto s = pcm16(read_frames(record, 2400), 1, 0);
    record.stop();
    return *std::max_element(s.begin(), s.end());
  };
  // Nothing is heard before the policy allows it.
  CHECK(audio::record_silenced(77));
  CHECK_EQ(loudest(), 0.0f);
  CHECK(audio::set_record_silenced(77, false));
  CHECK(!audio::record_silenced(77));
  CHECK(audio::record_silenced(78));
  CHECK(loudest() > 0.49f);
  audio::set_microphone_mute(true);
  CHECK_EQ(loudest(), 0.0f);
  audio::set_microphone_mute(false);
  CHECK(loudest() > 0.49f);
  CHECK(audio::set_record_silenced(77, true));
  CHECK_EQ(loudest(), 0.0f);
  CHECK(audio::set_record_silenced(77, false));
  audio::forget_record(77);
  CHECK_EQ(loudest(), 0.0f);
}

TEST(capture_silences_the_recordings_that_do_not_fit) {
  int32_t port = 1000;
  while (port < 2000 && audio::set_record_silenced(port, false)) port++;
  CHECK_EQ(port, 1256);
  CHECK(audio::record_silenced(port));
  CHECK(!audio::record_silenced(1000));
  audio::forget_record(1000);
  CHECK(audio::record_silenced(1000));
  CHECK(audio::set_record_silenced(port, false));
  CHECK(!audio::record_silenced(port));
  for (int32_t p = 1000; p <= port; p++) audio::forget_record(p);
  CHECK(audio::set_record_silenced(port, false));
  audio::forget_record(port);
}

TEST(capture_without_a_microphone_does_not_start) {
  use("none");
  CHECK(!audio::microphone_present());
  audio::Record record(params(48000, 1, audio::Format::kPcm16, 2880));
  CHECK(!record.start());
  CHECK(!record.active());
  // Several at once share the input.
  use("tone 440 48000 1");
  audio::Record other(params(16000, 1, audio::Format::kFloat, 1600));
  CHECK(record.start());
  CHECK(other.start());
  read_frames(record, 480);
  read_frames(other, 160);
  record.stop();
  CHECK(other.active());
  read_frames(other, 160);
  other.stop();
  use("none");
}

// A start that failed does not end the one that follows it at once, nor leave the input open behind it.
TEST(capture_starts_again_right_after_a_failure) {
  audio::Record record(params(48000, 1, audio::Format::kPcm16, 2880));
  for (int i = 0; i < 20; i++) {
    use("none");
    CHECK(!record.start());
    use("tone 1000 48000 1");
    CHECK(record.start());
    record.wait(1, 1000);
    CHECK(record.active());
    CHECK(!record.dead());
    CHECK(record.available() > 0);
    record.stop();
  }
  use("none");
}

TEST(capture_ends_when_the_microphone_is_unplugged) {
  use("tone 1000 48000 1 100");
  audio::Record record(params(48000, 1, audio::Format::kPcm16, 48000));
  CHECK(record.start());
  for (int i = 0; i < 500 && !record.dead(); i++) record.wait(48000, 10);
  CHECK(record.dead());
  CHECK(!audio::microphone_present());
  // What it had captured is still there to read.
  const size_t left = record.available();
  CHECK(left > 2400 && left <= 4800);
  CHECK_EQ(read_frames(record, left).size(), left * 2);
  record.stop();
  CHECK(!record.start());
  // Plugged in again.
  use("tone 1000");
  CHECK(record.start());
  CHECK(!record.dead());
  read_frames(record, 480);
  record.stop();
  use("none");
}
