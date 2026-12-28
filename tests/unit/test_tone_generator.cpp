// ToneGenerator (framework-bridge/tone_generator.h): the frequencies and the rhythm of the tones, measured on the
// samples, then on the output of the mixer.
//
// kAosp is the checksum of the samples AOSP's own ToneGenerator.cpp (android-17.0.0_r1, compiled apart against a track
// that does nothing) makes for the cases of the test. ToneWave gave the same samples as that program for 3705 cases:
// tones, lengths, countries, sizes of callback, one tone in the middle of another.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "bionic/bionic.h"
#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/tone_generator.h"
#include "test.h"
#include "third_party/tone-tables/tone_tables.h"

using namespace aa;
namespace audio = bridge::audio;
using audio::ToneWave;

namespace {

constexpr int kDtmf5 = 5, kSupDial = 16, kSupBusy = 17, kPropBeep2 = 28, kCdmaPip = 44;

std::vector<int16_t> tone(int type, int32_t ms, size_t most = 48000 * 5) {
  ToneWave wave(48000);
  wave.set_next(type, ms);
  wave.prepare();
  wave.state = ToneWave::State::kStarting;
  std::vector<int16_t> all, out(960);
  while (all.size() < most) {
    const size_t n = wave.fill(out).samples;
    if (n == 0) break;
    all.insert(all.end(), out.begin(), out.begin() + long(n));
  }
  return all;
}

// The amplitude of one frequency (Goertzel). To be taken over 100 ms: AOSP's 14 bits make 425 Hz sound at 426.4.
double level(std::span<const int16_t> s, double frequency) {
  const double k = 2 * std::cos(2 * std::numbers::pi * frequency / 48000);
  double a = 0, b = 0;
  for (const int16_t x : s) {
    const double c = x + k * a - b;
    b = a;
    a = c;
  }
  return 2 * std::sqrt(std::max(0.0, a * a + b * b - k * a * b)) / double(s.size());
}

// "40+ 200- 60+": how long it sounds and is silent, by 20 ms.
std::string rhythm(const std::vector<int16_t>& s) {
  std::string out;
  bool on = false;
  int length = 0;
  const auto end = [&] {
    if (length) out += (out.empty() ? "" : " ") + std::to_string(length * 20) + (on ? "+" : "-");
  };
  for (size_t at = 0; at + 960 <= s.size(); at += 960) {
    bool sounds = false;
    for (size_t i = at; i < at + 960; ++i) sounds = sounds || std::abs(s[i]) > 200;
    if (sounds != on) {
      end();
      on = sounds;
      length = 0;
    }
    ++length;
  }
  end();
  return out;
}

uint64_t checksum(uint64_t h, const std::vector<int16_t>& s) {
  for (const int16_t v : s) {
    for (int b = 0; b < 2; ++b) h = (h ^ (uint16_t(v) >> (8 * b) & 0xff)) * 0x100000001b3ull;
  }
  return h;
}

}  // namespace

TEST(tone_wave_samples) {
  // Two frequencies, at the same level, and no other of the keypad.
  const std::vector<int16_t> five = tone(kDtmf5, 1000);
  const std::span<const int16_t> middle(five.data() + 9600, 4800);
  CHECK(std::abs(level(middle, 1336) - 0.3 * 32767) < 500);
  CHECK(std::abs(level(middle, 770) - 0.3 * 32767) < 500);
  for (const double other : {697., 852., 941., 1209., 1477., 1633.}) CHECK(level(middle, other) < 600);
  // The length asked for, then 20 ms that fade.
  CHECK_EQ(five.size(), size_t(48000 + 960));
  CHECK_EQ(rhythm(five), "1020+");
  CHECK(std::abs(five.back()) < 100);
  CHECK_EQ(rhythm(tone(kPropBeep2, -1)), "60+ 180- 60+ 20-");
  CHECK_EQ(rhythm(tone(kSupBusy, 1700)), "520+ 480- 520+ 200-");
  CHECK_EQ(rhythm(tone(kCdmaPip, -1)), "120+ 80- 120+ 80- 120+ 80- 120+ 120-");

  uint64_t sum = 0xcbf29ce484222325ull;
  for (int type = 0; type < int(std::size(tone_tables::kTones)); ++type) {
    if (type != tone_tables::kSignalOff) sum = checksum(sum, tone(type, 700));
  }
  constexpr uint64_t kAosp = 0xecf7d25ae17ceb0d;
  CHECK_EQ(sum, kAosp);
}

TEST(tone_generator_output) {
  bionic::attach({});
  audio::configure_output({true, true});
  {
    const auto close = [](const std::shared_ptr<audio::ToneGenerator>& g) { g->close(); };
    // The dial tone of a country without its own, and of the United States.
    auto g = audio::ToneGenerator::create(0.5f, "fr");
    CHECK(g != nullptr);
    CHECK(g->session() > 0);
    CHECK(!g->start(tone_tables::kToneCount, 100));
    CHECK(!g->start(-1, 100));
    CHECK(g->start(tone_tables::kSignalOff, 100));
    g->stop();  // nothing plays
    CHECK(g->start(kSupDial, 200));
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    close(g);
    const auto side = [](int track) {
      std::vector<int16_t> left;
      const std::vector<int16_t> both = audio::captured_samples(track);
      for (size_t i = 0; i < both.size(); i += 2) left.push_back(both[i]);
      return left;
    };
    const std::vector<int16_t> french = side(audio::track_count());
    CHECK(french.size() >= 9600);
    const std::span<const int16_t> start(french.data() + 480, 4800);
    CHECK(std::abs(level(start, 425) - 0.5 * 0.45 * 32767) < 250);
    CHECK(level(start, 350) < 600);

    auto us = audio::ToneGenerator::create(1, "us");
    CHECK(us->start(kSupDial, -1));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    // Another tone in the middle of the first, then the end by stop().
    CHECK(us->start(kDtmf5, -1));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    us->stop();
    us->stop();
    CHECK(us->start(kPropBeep2, -1));
    close(us);
    const std::vector<int16_t> american = side(audio::track_count());
    const std::span<const int16_t> dial(american.data() + 480, 4800);
    // The lower the pitch, the further from it: AOSP's samples give 8422 and 8441.
    CHECK(level(dial, 350) > 8000);
    CHECK(level(dial, 440) > 8000);
    CHECK(american.size() > 48000 * 4 / 10);
  }
  audio::configure_output({});
}
