// The sound of native libraries (framework-bridge/opensles_*.cpp, aaudio_*.cpp), played by code compiled for Android:
// ndk_opensles.c and ndk_aaudio.c, for x86_64 and, through the translator, for arm64. The device is the summary one of
// audio_flinger.h with its samples kept: the checks are on what the mixer rendered (how many frames, how
// loud, of what frequency), beyond the results the library's own functions check. They record the made-up microphone of
// audio_capture.h, the services of the system being Policy's.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef AA_HAVE_ARM64
#include "arm64/arm64.h"
#endif
#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "framework-bridge/audio_capture.h"
#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/audio_input.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/opensles_record.h"
#include "test.h"

using namespace aa;
namespace audio = bridge::audio;

namespace {

std::vector<uint8_t> read_lib(const std::string& name) {
  std::ifstream in(std::string(AA_ELF_TEST_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

// A library of the tests, loaded; its functions return 0, or the line that failed.
struct Native {
  std::mutex lock;
  std::vector<std::string> logs;
  elf::Linker linker{&read_lib, [](std::string_view sym) { return bionic::lookup(sym); },
                     [](std::string_view name) { return bionic::is_system_library(name); }};
  elf::Library* lib = nullptr;
  const bool arm64;

  Native(const std::string& name, bool arm) : arm64(arm) {
#ifdef AA_HAVE_ARM64
    if (arm64) arm64::install();
#endif
    bionic::Process p;
    p.linker = &linker;
    p.symbols = &bridge::platform_symbol;
    p.log = [this](int, std::string_view tag, std::string_view message) {
      std::lock_guard<std::mutex> guard(lock);
      logs.push_back(std::string(tag) + ": " + std::string(message));
    };
    bionic::attach(std::move(p));
    audio::configure_output({true, true});
    lib = &linker.load(name);
  }
  ~Native() {
    audio::configure_output({});
    bionic::attach({});
  }
  int call(const char* name, std::initializer_list<uint64_t> args = {}) {
    void* fn = lib->symbol(name);
    CHECK(fn != nullptr);
#ifdef AA_HAVE_ARM64
    if (arm64) return int(arm64::call(reinterpret_cast<uintptr_t>(fn), std::span<const uint64_t>(args.begin(), args.size())));
#endif
    uint64_t a[6] = {};
    std::copy(args.begin(), args.end(), a);
    return int(reinterpret_cast<uint64_t(AA_SYSV*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t)>(fn)(a[0], a[1], a[2], a[3],
                                                                                                                   a[4], a[5]));
  }
  // 0, or where it failed and what the library logged.
  std::string run(const char* name, std::initializer_list<uint64_t> args = {}) {
    const int line = call(name, args);
    if (line == 0) return "0";
    std::string text = std::string(name) + ", ligne " + std::to_string(line);
    std::lock_guard<std::mutex> guard(lock);
    for (size_t i = logs.size() > 8 ? logs.size() - 8 : 0; i < logs.size(); ++i) text += "\n    " + logs[i];
    return text;
  }
};

// One side of what the track of that number rendered.
struct Heard {
  size_t frames = 0;
  int peak = 0;
  double frequency = 0;  // by its rising zero crossings
};
Heard heard(int track, int side = 0) {
  const std::vector<int16_t> samples = audio::captured_samples(track);
  Heard h;
  h.frames = samples.size() / 2;
  double first = -1, last = -1;
  int periods = 0;
  for (size_t i = 0; i < h.frames; ++i) {
    const int now = samples[i * 2 + size_t(side)], before = i ? samples[i * 2 + size_t(side) - 2] : 0;
    h.peak = std::max(h.peak, std::abs(now));
    if (i == 0 || before >= 0 || now < 0) continue;
    last = double(i - 1) + double(-before) / double(now - before);
    if (first < 0) first = last;
    else ++periods;
  }
  if (periods > 0) h.frequency = periods * 48000.0 / (last - first);
  return h;
}

// A tone of `frames` frames at `rate`, at half the scale.
void check_tone(int track, int rate, int frames, int tolerance) {
  for (int side = 0; side < 2; ++side) {
    const Heard h = heard(track, side);
    const int expected = int(int64_t(frames) * 48000 / rate);
    if (std::abs(int(h.frames) - expected) > tolerance || std::abs(h.peak - 16384) > 300 || std::abs(h.frequency - 440) > 0.5) {
      throw test::Failure("piste " + std::to_string(track) + " à " + std::to_string(rate) + " Hz : " + std::to_string(h.frames) +
                          " trames (" + std::to_string(expected) + "), crête " + std::to_string(h.peak) + ", " +
                          std::to_string(h.frequency) + " Hz");
    }
  }
}

// The checks on x86_64, then on arm64 where the translator is there.
void on_each(const std::string& name, const std::function<void(Native&)>& check) {
  {
    Native native("libaa_" + name + "test.so", false);
    check(native);
  }
#ifdef AA_HAVE_ARM64
  Native native("libaa_arm64" + name + ".so", true);
  CHECK(native.lib->aarch64());
  check(native);
#endif
}

}  // namespace

TEST(opensles_tone_by_queue) {
  on_each("ndk_opensles", [](Native& n) {
    struct Case {
      int rate, channels, container, representation;
    };
    // 8, 16, 24, 32 bits and float, mono, stereo and 5.1 (whose sides add up), 8 to 192 kHz.
    for (const Case& c : {Case{48000, 1, 16, 0}, Case{48000, 2, 16, 0}, Case{48000, 2, 8, 0}, Case{48000, 1, 32, 1}, Case{48000, 2, 24, 1},
                          Case{48000, 2, 32, 3}, Case{44100, 2, 16, 0}, Case{8000, 1, 16, 0}, Case{96000, 2, 32, 3}, Case{192000, 1, 16, 0}}) {
      const int frames = c.rate / 5 + 7;
      CHECK_EQ(n.run("tone_by_queue", {uint64_t(c.rate), uint64_t(c.channels), uint64_t(c.container), uint64_t(c.representation),
                                       uint64_t(frames)}), std::string("0"));
      check_tone(audio::track_count(), c.rate, frames, c.rate == 48000 ? 0 : 8);
    }
    // Front, centre, low frequencies and back of 5.1: 1 + 0.707 + 0.5 + 0.707 of a half, clipped.
    CHECK_EQ(n.run("tone_by_queue", {48000, 6, 16, 0, 9600}), std::string("0"));
    const Heard h = heard(audio::track_count());
    CHECK_EQ(h.frames, size_t(9600));
    CHECK_EQ(h.peak, 32767);
    CHECK(std::abs(h.frequency - 440) < 0.5);
  });
}

TEST(opensles_refused_parameters) {
  on_each("ndk_opensles", [](Native& n) { CHECK_EQ(n.run("refused_parameters"), std::string("0")); });
}

TEST(opensles_interface_values) {
  on_each("ndk_opensles", [](Native& n) { CHECK_EQ(n.run("interface_values"), std::string("0")); });
}

TEST(opensles_states_and_positions) {
  on_each("ndk_opensles", [](Native& n) { CHECK_EQ(n.run("states_and_positions"), std::string("0")); });
}

TEST(opensles_volumes) {
  on_each("ndk_opensles", [](Native& n) {
    CHECK_EQ(n.run("volumes"), std::string("0"));
    const std::vector<int16_t> s = audio::captured_samples(audio::track_count());
    CHECK_EQ(s.size(), size_t(6 * 2400 * 2));
    // In the middle of each setting.
    const int expected[6][2] = {{16384, 16384}, {1638, 1638}, {8192, 16384}, {0, 16384}, {16384, 0}, {0, 0}};
    for (size_t step = 0; step < 6; ++step) {
      for (size_t side = 0; side < 2; ++side) CHECK(std::abs(s[(step * 2400 + 1200) * 2 + side] - expected[step][side]) <= 1);
    }
  });
}

TEST(opensles_calls_from_callbacks) {
  on_each("ndk_opensles", [](Native& n) { CHECK_EQ(n.run("calls_from_callbacks"), std::string("0")); });
}

TEST(opensles_open_and_close) {
  on_each("ndk_opensles", [](Native& n) {
    const int before = audio::track_count();
    CHECK_EQ(n.run("open_and_close", {200}), std::string("0"));
    CHECK_EQ(audio::track_count(), before + 201);
    CHECK(heard(before + 1).frames > 4800);
  });
}

TEST(aaudio_tone_by_write) {
  on_each("ndk_aaudio", [](Native& n) {
    struct Case {
      int rate, channels, format;
    };
    // PCM_I16 1, PCM_FLOAT 2, PCM_I24_PACKED 3, PCM_I32 4.
    for (const Case& c : {Case{48000, 1, 1}, Case{48000, 2, 2}, Case{48000, 2, 3}, Case{48000, 1, 4}, Case{44100, 2, 1}, Case{8000, 1, 2},
                          Case{96000, 2, 1}}) {
      const int frames = c.rate / 5 + 7;
      CHECK_EQ(n.run("tone_by_write", {uint64_t(c.rate), uint64_t(c.channels), uint64_t(c.format), uint64_t(frames)}), std::string("0"));
      check_tone(audio::track_count(), c.rate, frames, c.rate == 48000 ? 0 : 8);
    }
  });
}

TEST(aaudio_tone_by_callback) {
  on_each("ndk_aaudio", [](Native& n) {
    struct Case {
      int channels, format, performance, per_callback, partial;
    };
    for (const Case& c : {Case{2, 2, 12, 0, 0}, Case{1, 1, 12, 0, 0}, Case{2, 1, 10, 0, 0}, Case{2, 2, 12, 192, 0}, Case{1, 2, 10, 960, 0},
                          Case{2, 1, 10, 0, 1}}) {
      CHECK_EQ(n.run("tone_by_callback", {uint64_t(c.channels), uint64_t(c.format), uint64_t(c.performance), uint64_t(c.per_callback),
                                          uint64_t(c.partial), 9600}),
               std::string("0"));
      // The callback that stops the stream gives nothing: 9600 frames exactly.
      check_tone(audio::track_count(), 48000, 9600, 0);
    }
  });
}

TEST(aaudio_states) {
  on_each("ndk_aaudio", [](Native& n) { CHECK_EQ(n.run("states"), std::string("0")); });
}

TEST(aaudio_values) {
  on_each("ndk_aaudio", [](Native& n) { CHECK_EQ(n.run("values"), std::string("0")); });
}

TEST(aaudio_refused_parameters) {
  on_each("ndk_aaudio", [](Native& n) {
    CHECK_EQ(n.run("refused_parameters"), std::string("0"));
    bool told = false;
    for (const std::string& line : n.logs) told = told || line.find("RECORD_AUDIO") != std::string::npos;
    CHECK(told);
  });
}

TEST(aaudio_calls_from_callbacks) {
  on_each("ndk_aaudio", [](Native& n) { CHECK_EQ(n.run("calls_from_callbacks"), std::string("0")); });
}

TEST(aaudio_stop_during_write) {
  on_each("ndk_aaudio", [](Native& n) { CHECK_EQ(n.run("stop_during_write"), std::string("0")); });
}

TEST(aaudio_open_and_close) {
  on_each("ndk_aaudio", [](Native& n) {
    const int before = audio::track_count();
    CHECK_EQ(n.run("open_and_close", {200}), std::string("0"));
    CHECK_EQ(audio::track_count(), before + 201);
    CHECK(heard(before + 1).frames > 4800);
  });
}

namespace {

// Half a scale held for 100 ms on a stream: what each period of the mixer rendered of it.
std::vector<int16_t> held(int32_t stream, const std::function<void()>& halfway = {}) {
  audio::TrackParams p;
  p.sample_rate = 48000;
  p.channels = 1;
  p.frame_count = 4800;
  p.is_static = true;
  p.stream = stream;
  const std::vector<int16_t> data(4800, 16384);
  auto track = audio::create_track(p);
  const int number = audio::track_count();
  track->write(reinterpret_cast<const uint8_t*>(data.data()), data.size() * 2);
  track->start();
  const auto wait = [&](size_t frames) {
    for (int i = 0; i < 2000 && audio::captured_samples(number).size() < frames * 2; ++i) Sleep(1);
    CHECK(audio::captured_samples(number).size() >= frames * 2);
  };
  if (halfway) {
    wait(480);
    halfway();
  }
  wait(4800);
  audio::release_track(track);
  return audio::captured_samples(number);
}

// The volumes are of the process: the other tests are left without any.
struct Volumes {
  Volumes() {
    audio::configure_output({true, true});
    audio::set_stream_min(0, 1), audio::set_stream_max(0, 5);
    audio::set_stream_min(3, 0), audio::set_stream_max(3, 15);
    audio::set_stream_min(4, 0), audio::set_stream_max(4, 7);
  }
  ~Volumes() {
    for (int32_t s : {0, 3, 4}) audio::set_stream_min(s, -1), audio::set_stream_max(s, -1);
    audio::set_phone_state(0);
    audio::set_master_mute(false);
    audio::configure_output({});
  }
};

bool near_to(int value, double expected) { return std::abs(value - expected) <= 1.0 + expected * 0.001; }

}  // namespace

// The curves of audio_policy_volumes.xml, computed by hand: 100 steps of the index over [1, 100].
TEST(stream_volume_curves) {
  Volumes v;
  const auto db = [](int32_t stream, int32_t index) { return double(audio::stream_db(stream, index)); };
  CHECK(std::abs(db(3, 15)) < 1e-4);
  CHECK(std::abs(db(3, 5) - (-40 + 13 * 23.0 / 40)) < 1e-4);  // 33: between 20 and 60
  CHECK(std::abs(db(3, 1) - (-58 + 5 * 18.0 / 19)) < 1e-4);   // 6: between 1 and 20
  CHECK(db(3, 0) == audio::kVolumeMinDb);
  CHECK(std::abs(db(4, 0) - -29.7) < 1e-4);  // an alarm is heard at 0, until AudioService mutes it
  CHECK(std::isnan(audio::stream_db(5, 1)));  // without a range
  CHECK(!audio::set_stream_index(3, 16, false, audio::kDeviceOutSpeaker));
  CHECK(!audio::set_stream_index(3, -1, false, audio::kDeviceOutSpeaker));
  CHECK(!audio::set_stream_index(15, 1, false, audio::kDeviceOutSpeaker));
  CHECK(!audio::set_stream_index(3, 1, false, int32_t(0x80000004)));  // a microphone
  CHECK(audio::set_stream_index(0, 0, false, audio::kDeviceOutSpeaker));  // below its minimum: mutes a call
}

TEST(stream_volume_is_heard) {
  Volumes v;
  const auto last = [](const std::vector<int16_t>& s) { return int(s.back()); };
  const auto music = [](int32_t index, bool muted) {
    CHECK(audio::set_stream_index(3, index, muted, audio::kDeviceOutSpeaker));
  };
  music(15, false);
  CHECK(near_to(last(held(3)), 16384));
  music(5, false);
  CHECK(near_to(last(held(3)), 16384 * std::pow(10, (-40 + 13 * 23.0 / 40) / 20)));
  music(0, false);
  CHECK_EQ(last(held(3)), 0);
  music(15, true);
  CHECK_EQ(last(held(3)), 0);
  // Another stream keeps its own.
  CHECK(audio::set_stream_index(4, 7, false, audio::kDeviceOutSpeaker));
  CHECK(near_to(last(held(4)), 16384));
  // During the sound: down over one period, without a step louder than the ramp's.
  music(15, false);
  const std::vector<int16_t> s = held(3, [&] { music(0, false); });
  CHECK(near_to(s.front(), 16384));
  CHECK_EQ(last(s), 0);
  int step = 0;
  for (size_t i = 2; i < s.size(); i += 2) step = std::max(step, std::abs(s[i] - s[i - 2]));
  CHECK(step > 0 && step <= 16384 / 480 + 2);
  music(15, false);
  audio::set_master_mute(true);
  CHECK_EQ(last(held(3)), 0);
  audio::set_master_mute(false);
}

// AudioPolicyManager::computeVolume: a call at its lowest (-24 dB) holds the music at 3 dB above.
TEST(stream_volume_during_a_call) {
  Volumes v;
  CHECK(audio::set_stream_index(3, 15, false, audio::kDeviceOutSpeaker));
  CHECK(audio::set_stream_index(0, 1, false, audio::kDeviceOutSpeaker));
  CHECK(!audio::set_phone_state(8));
  CHECK(audio::set_phone_state(3));  // IN_COMMUNICATION
  CHECK(near_to(int(audio::stream_gain(3) * 16384), 16384 * std::pow(10, (-24 + 3) / 20.0)));
  CHECK(audio::set_phone_state(0));
  CHECK(near_to(int(audio::stream_gain(3) * 16384), 16384));
  Sleep(200);  // past the sounds of the tests before
  CHECK(!audio::stream_active(3, 0));
  held(3);
  CHECK(audio::stream_active(3, 1000));
  CHECK(!audio::stream_active(5, 1000));
}

// --- Recording ------------------------------------------------------------------------------------

namespace {

// The services of the system for the recordings: they answer what the test says. And the microphone, a tone.
class Policy final : public audio::InputPolicy {
 public:
  explicit Policy(const char* microphone) {
    use(microphone);
    audio::set_input_policy(this);
  }
  ~Policy() override {
    audio::set_input_policy(nullptr);
    use("none");
  }
  static void use(const char* microphone) { audio::configure_capture(audio::parse_capture_options(microphone)); }

  int32_t open(const bridge::InputRequest& request, bridge::InputClient& client) override {
    std::lock_guard<std::mutex> guard(lock);
    last = request;
    if (open_status != bridge::kInputOk) return open_status;
    opened++;
    client = {port, opened, request.session != 0 ? request.session : 41, 7};
    return bridge::kInputOk;
  }
  int32_t start(const bridge::InputClient&) override {
    std::lock_guard<std::mutex> guard(lock);
    if (start_status == bridge::kInputOk) running++;
    return start_status;
  }
  void started(const bridge::InputClient&) override {}
  void stop(const bridge::InputClient&) override {
    std::lock_guard<std::mutex> guard(lock);
    running--;
  }
  void release(const bridge::InputClient&) override {
    std::lock_guard<std::mutex> guard(lock);
    released++;
  }
  // Every input given was given back, every recording stopped.
  bool settled() {
    std::lock_guard<std::mutex> guard(lock);
    return running == 0 && released == opened;
  }

  std::mutex lock;
  bridge::InputRequest last;
  int32_t open_status = bridge::kInputOk, start_status = bridge::kInputOk;
  int32_t port = 0;  // which nothing silences
  int opened = 0, released = 0, running = 0;
};

std::vector<float> recorded(Native& n) {
  const auto* samples = static_cast<const float*>(n.lib->symbol("recorded"));
  return {samples, samples + *static_cast<const int*>(n.lib->symbol("recorded_frames"))};
}

// What the library recorded is the microphone's 1000 Hz at half the scale, no frame missing nor given twice: each
// sample follows from the two before it. The first ones are those of the change of rate.
void check_recorded(Native& n, int rate, size_t frames, double step) {
  const std::vector<float> s = recorded(n);
  const double w = 2 * std::numbers::pi * 1000 / rate, twice_cos = 2 * std::cos(w), sine = std::sin(w);
  double worst = 0, least = 1, most = 0;
  size_t where = 0;
  for (size_t i = 200; i + 1 < s.size(); ++i) {
    const double before = s[i - 1], now = s[i], error = std::abs(double(s[i + 1]) - twice_cos * now + before);
    if (error > worst) worst = error, where = i;
    const double level = std::sqrt((before * before + now * now - before * now * twice_cos) / (sine * sine));
    least = std::min(least, level);
    most = std::max(most, level);
  }
  // What rounding does to the level, by the two samples it is made of.
  const double off = 0.005 + 4 * step / sine;
  if (s.size() != frames || worst > 4 * step + 2e-4 || least < 0.5 - off || most > 0.5 + off) {
    throw test::Failure("enregistrement à " + std::to_string(rate) + " Hz : " + std::to_string(s.size()) + " trames (" +
                        std::to_string(frames) + "), niveau " + std::to_string(least) + " à " + std::to_string(most) + ", écart " +
                        std::to_string(worst) + " à la trame " + std::to_string(where));
  }
}

bool logged(Native& n, std::string_view text) {
  std::lock_guard<std::mutex> guard(n.lock);
  return std::ranges::any_of(n.logs, [&](const std::string& line) { return line.find(text) != std::string::npos; });
}

constexpr double kStep8 = 1. / 128, kStep16 = 1. / 32768, kStep24 = 1. / 8388608;

}  // namespace

TEST(aaudio_record_by_read) {
  on_each("ndk_aaudio", [](Native& n) {
    Policy policy("tone 1000");
    struct Case {
      int rate, channels, format;
      double step;
      uint32_t mask;
      bool index;
    };
    for (const Case& c : {Case{48000, 1, 1, kStep16, 0x10, false}, Case{48000, 2, 2, kStep24, 0xC, false},
                          Case{48000, 6, 3, kStep24, 0x3F, true}, Case{48000, 1, 4, kStep24, 0x10, false},
                          Case{44100, 2, 1, kStep16, 0xC, false}, Case{16000, 1, 2, kStep24, 0x10, false}}) {
      const int frames = c.rate / 5 + 7;
      CHECK_EQ(n.run("record_by_read", {uint64_t(c.rate), uint64_t(c.channels), uint64_t(c.format), uint64_t(frames)}), std::string("0"));
      check_recorded(n, c.rate, size_t(frames), c.step);
      CHECK_EQ(policy.last.source, 6);
      CHECK_EQ(policy.last.flags, 0);
      CHECK_EQ(policy.last.sample_rate, uint32_t(c.rate));
      CHECK_EQ(policy.last.channel_mask, c.mask);
      CHECK_EQ(policy.last.index_mask, c.index);
    }
    CHECK(policy.settled());
  });
}

TEST(aaudio_record_by_callback) {
  on_each("ndk_aaudio", [](Native& n) {
    Policy policy("tone 1000");
    struct Case {
      int channels, format, per_callback, partial, frames, recorded;
      double step;
    };
    // The callback that ends it takes a whole period or block.
    for (const Case& c : {Case{1, 1, 0, 0, 9600, 9600, kStep16}, Case{2, 2, 192, 0, 9600, 9600, kStep24},
                          Case{1, 2, 1000, 0, 9600, 10000, kStep24}, Case{2, 1, 0, 1, 9611, 9611, kStep16},
                          Case{1, 2, 256, 1, 9611, 9611, kStep24}}) {
      CHECK_EQ(n.run("record_by_callback", {uint64_t(c.channels), uint64_t(c.format), uint64_t(c.per_callback), uint64_t(c.partial),
                                            uint64_t(c.frames)}),
               std::string("0"));
      check_recorded(n, 48000, size_t(c.recorded), c.step);
    }
    CHECK(policy.settled());
  });
}

TEST(aaudio_record_states) {
  on_each("ndk_aaudio", [](Native& n) {
    Policy policy("tone 1000");
    CHECK_EQ(n.run("record_states", {7}), std::string("0"));
    CHECK(policy.settled());
  });
}

TEST(aaudio_record_refused) {
  on_each("ndk_aaudio", [](Native& n) {
    Policy policy("tone 1000");
    const auto refused = [&](int32_t opened, int32_t started) {
      return n.run("record_refused", {uint64_t(uint32_t(opened)), uint64_t(uint32_t(started))});
    };
    for (const auto& [status, result] : {std::pair{bridge::kInputPermissionDenied, -896}, std::pair{bridge::kInputError, -896},
                                         std::pair{bridge::kInputBadValue, -898}, std::pair{bridge::kInputInvalidOperation, -895}}) {
      policy.open_status = status;
      CHECK_EQ(refused(result, 0), std::string("0"));
      policy.open_status = bridge::kInputOk;
      policy.start_status = status;
      CHECK_EQ(refused(0, result), std::string("0"));
      policy.start_status = bridge::kInputOk;
    }
    CHECK(logged(n, "RECORD_AUDIO"));
    // No microphone: the stream opens and does not start.
    Policy::use("none");
    CHECK_EQ(refused(0, -895), std::string("0"));
    CHECK(policy.settled());
  });
}

TEST(aaudio_record_of_a_lost_microphone) {
  on_each("ndk_aaudio", [](Native& n) {
    Policy policy("tone 1000 48000 1 100");
    CHECK_EQ(n.run("record_lost", {1}), std::string("0"));
    Policy::use("tone 1000 48000 1 100");
    CHECK_EQ(n.run("record_lost", {0}), std::string("0"));
    CHECK(policy.settled());
  });
}

// What the system silences is silent for native code too: a port is, until the policy says otherwise.
TEST(native_record_of_a_silenced_port) {
  constexpr int32_t kPort = 4242;
  on_each("ndk_aaudio", [](Native& n) {
    Policy policy("tone 1000");
    policy.port = kPort;
    CHECK_EQ(n.run("record_by_read", {48000, 1, 1, 9600}), std::string("0"));
    CHECK(std::ranges::all_of(recorded(n), [](float x) { return x == 0; }));
    CHECK(audio::set_record_silenced(kPort, false));
    CHECK_EQ(n.run("record_by_read", {48000, 1, 1, 9600}), std::string("0"));
    check_recorded(n, 48000, 9600, kStep16);
    audio::forget_record(kPort);
  });
  on_each("ndk_opensles", [](Native& n) {
    Policy policy("tone 1000");
    policy.port = kPort;
    CHECK_EQ(n.run("record_to_queue", {48000, 1, 16, 0, 10}), std::string("0"));
    CHECK(std::ranges::all_of(recorded(n), [](float x) { return x == 0; }));
  });
}

TEST(aaudio_record_calls_from_callbacks) {
  on_each("ndk_aaudio", [](Native& n) {
    Policy policy("tone 1000");
    CHECK_EQ(n.run("record_calls_from_callbacks"), std::string("0"));
    CHECK(policy.settled());
  });
}

TEST(aaudio_record_open_and_close) {
  on_each("ndk_aaudio", [](Native& n) {
    Policy policy("tone 1000");
    CHECK_EQ(n.run("record_open_and_close", {100}), std::string("0"));
    CHECK_EQ(policy.opened, 101);
    CHECK(policy.settled());
  });
}

TEST(opensles_record_to_queue) {
  on_each("ndk_opensles", [](Native& n) {
    Policy policy("tone 1000");
    struct Case {
      int rate, channels, container, representation;
      double step;
    };
    for (const Case& c : {Case{48000, 1, 16, 0, kStep16}, Case{48000, 2, 16, 0, kStep16}, Case{48000, 1, 8, 0, kStep8},
                          Case{48000, 2, 24, 1, kStep24}, Case{48000, 1, 32, 1, kStep24}, Case{48000, 2, 32, 3, kStep24},
                          Case{48000, 4, 16, 0, kStep16}, Case{44100, 2, 16, 0, kStep16}, Case{16000, 1, 16, 0, kStep16}}) {
      const int buffers = c.rate / 5 / 480;
      CHECK_EQ(n.run("record_to_queue", {uint64_t(c.rate), uint64_t(c.channels), uint64_t(c.container), uint64_t(c.representation),
                                         uint64_t(buffers)}),
               std::string("0"));
      check_recorded(n, c.rate, size_t(buffers) * 480, c.step);
      CHECK_EQ(policy.last.source, 0);
      CHECK_EQ(policy.last.channel_mask, c.channels == 1 ? 0x10u : c.channels == 2 ? 0xCu : 0xFu);
      CHECK_EQ(policy.last.index_mask, c.channels > 2);
    }
    CHECK(policy.settled());
  });
}

TEST(opensles_record_events) {
  on_each("ndk_opensles", [](Native& n) {
    Policy policy("tone 1000");
    CHECK_EQ(n.run("record_events"), std::string("0"));
    CHECK(policy.settled());
  });
}

TEST(opensles_record_refused) {
  on_each("ndk_opensles", [](Native& n) {
    Policy policy("tone 1000");
    CHECK_EQ(n.run("record_refused"), std::string("0"));
    policy.open_status = bridge::kInputPermissionDenied;
    CHECK_EQ(n.run("record_not_given"), std::string("0"));
    CHECK(logged(n, "RECORD_AUDIO"));
    CHECK(policy.settled());
  });
}

TEST(opensles_record_configuration) {
  on_each("ndk_opensles", [](Native& n) {
    Policy policy("tone 1000");
    constexpr int kParameterInvalid = 2;
    // The presets and the audio sources they are.
    for (const auto& [preset, source] : {std::pair{0, 0}, std::pair{1, 0}, std::pair{2, 5}, std::pair{3, 6}, std::pair{4, 7}, std::pair{5, 9},
                                         std::pair{6, 0}}) {
      CHECK_EQ(n.run("record_configuration", {uint64_t(preset), uint64_t(preset == 6 ? kParameterInvalid : 0)}), std::string("0"));
      CHECK_EQ(policy.last.source, source);
    }
    CHECK(policy.settled());
  });
}

TEST(opensles_record_open_and_close) {
  on_each("ndk_opensles", [](Native& n) {
    Policy policy("tone 1000");
    CHECK_EQ(n.run("record_open_and_close", {60}), std::string("0"));
    CHECK_EQ(policy.opened, 60);
    CHECK(policy.settled());
  });
}
