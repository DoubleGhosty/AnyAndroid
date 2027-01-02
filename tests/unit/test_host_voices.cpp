// The voices of the device (framework-bridge/host_voices.h) by the simulated ones: what AA_HOST_VOICES takes, the WAV file,
// the moments of the words, the rate, the pitch and the cancellation. Windows is never asked anything here.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "framework-bridge/host_voices.h"
#include "test.h"

namespace voices = aa::bridge::voices;
using voices::Status;
using Kind = voices::Options::Kind;

namespace {

void use(const char* text) { voices::configure(voices::parse_options(text)); }

voices::Speech say(const char16_t* text, const char* voice, double rate = 1, double pitch = 1) {
  return voices::synthesize({text, voice, rate, pitch}, [] { return false; });
}

uint32_t u32(const std::vector<uint8_t>& b, size_t at) {
  uint32_t v = 0;
  if (at + 4 <= b.size()) std::memcpy(&v, b.data() + at, 4);
  return v;
}
size_t frames(const voices::Speech& s) { return (s.wav.size() - 44) / 2; }

// How often the first word goes from negative to positive.
int waves(const voices::Speech& s, size_t count) {
  int n = 0;
  int16_t before = 0;
  for (size_t i = 0; i < count && 46 + 2 * i <= s.wav.size(); i++) {
    int16_t v;
    std::memcpy(&v, s.wav.data() + 44 + 2 * i, 2);
    if (before < 0 && v >= 0) ++n;
    before = v;
  }
  return n;
}

}  // namespace

TEST(host_voices_options) {
  CHECK(voices::parse_options(nullptr).kind == Kind::kWindows);
  CHECK(voices::parse_options("").kind == Kind::kWindows);
  CHECK(voices::parse_options("none").kind == Kind::kNone);
  for (const char* text : {"x", "fr-FR", "fr-FR:", ":Essai", "fr_FR:Essai", "f:Essai", "-fr:Essai", "fr-FR:Essai@", "fr-FR:Essai@-1",
                           "fr-FR:Essai@60001", "fr-FR:Essai@1x", "fr-FR:Essai fr-FR:Essai", "fr-FR:Essai x", "   "}) {
    const auto o = voices::parse_options(text);
    CHECK(o.kind == Kind::kNone && o.voices.empty());
  }
  const auto o = voices::parse_options("fr-FR:Essai  en-US:Test@250");
  CHECK(o.kind == Kind::kSimulated);
  CHECK_EQ(o.voices.size(), size_t(2));
  CHECK_EQ(o.voices[1].language, std::string("en-US"));
  CHECK_EQ(o.voices[1].name, std::string("Test"));
  CHECK_EQ(o.voices[1].work_ms, 250);
}

TEST(host_voices_list) {
  use("none");
  CHECK(voices::list().empty());
  CHECK(say(u"un", "simulated:fr-FR:Essai").status == Status::kNoSuchVoice);
  use("fr-FR:Essai en-US:Test");
  const auto all = voices::list();
  CHECK_EQ(all.size(), size_t(2));
  CHECK_EQ(all[0].id, std::string("simulated:fr-FR:Essai"));
  CHECK_EQ(all[0].name, std::string("Essai"));
  CHECK_EQ(all[1].language, std::string("en-US"));
  CHECK(all[0].is_default && !all[1].is_default);
  CHECK(say(u"un", "Essai").status == Status::kNoSuchVoice);
}

TEST(host_voices_wav_and_words) {
  use("fr-FR:Essai en-US:Test");
  const auto s = say(u" Bonjour à\ntous", "simulated:fr-FR:Essai");
  CHECK(s.status == Status::kDone);
  CHECK(std::memcmp(s.wav.data(), "RIFF", 4) == 0 && std::memcmp(s.wav.data() + 8, "WAVEfmt ", 8) == 0);
  CHECK_EQ(u32(s.wav, 4), uint32_t(s.wav.size() - 8));
  CHECK_EQ(u32(s.wav, 24), 16'000u);
  CHECK_EQ(u32(s.wav, 40), uint32_t(s.wav.size() - 44));
  // 12 characters of 60 ms, 3 silences of 40 ms.
  CHECK_EQ(frames(s), size_t(12 * 960 + 3 * 640));
  CHECK_EQ(s.words.size(), size_t(3));
  CHECK(s.words[0].first == 1 && s.words[0].end == 8 && s.words[0].start == 0);
  CHECK(s.words[1].first == 9 && s.words[1].end == 10 && s.words[1].start == 4'600'000);
  CHECK(s.words[2].first == 11 && s.words[2].end == 15 && s.words[2].start == 5'600'000);
  CHECK(say(u" Bonjour à\ntous", "simulated:fr-FR:Essai").wav == s.wav);
  const auto silent = say(u" \n", "simulated:fr-FR:Essai");
  CHECK(silent.status == Status::kDone && silent.wav.size() == 44 && silent.words.empty());
}

TEST(host_voices_rate_and_pitch) {
  use("fr-FR:Essai en-US:Test");
  const char* fr = "simulated:fr-FR:Essai";
  const auto normal = say(u"Bonjour", fr);
  CHECK_EQ(frames(normal), size_t(7 * 960 + 640));
  CHECK_EQ(frames(say(u"Bonjour", fr, 2)), size_t((7 * 960 + 640) / 2));
  // Brought within the limits; what is not a number is 1.
  CHECK(say(u"Bonjour", fr, 100).wav == say(u"Bonjour", fr, voices::kMaxRate).wav);
  CHECK(say(u"Bonjour", fr, 0, -1).wav == say(u"Bonjour", fr, voices::kMinRate, voices::kMinPitch).wav);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(say(u"Bonjour", fr, nan, nan).wav == normal.wav);
  // 200 Hz for 420 ms; 250 Hz for the second voice; 300 Hz at twice the pitch.
  CHECK_EQ(waves(normal, 6720), 83);
  CHECK_EQ(waves(say(u"Bonjour", "simulated:en-US:Test"), 6720), 104);
  CHECK_EQ(waves(say(u"Bonjour", fr, 1, 2), 6720), 125);
}

TEST(host_voices_cancel) {
  use("fr-FR:Essai@20000");
  std::atomic<bool> stop{false};
  std::thread other([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    stop = true;
  });
  const auto start = std::chrono::steady_clock::now();
  const auto s = voices::synthesize({u"Bonjour", "simulated:fr-FR:Essai"}, [&] { return stop.load(); });
  other.join();
  CHECK(s.status == Status::kCancelled && s.wav.empty() && s.words.empty());
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
  use("fr-FR:Essai");
  CHECK(voices::synthesize({u"Bonjour", "simulated:fr-FR:Essai"}, [] { return true; }).status == Status::kCancelled);
  use("none");
}
