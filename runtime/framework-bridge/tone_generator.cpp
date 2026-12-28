// android::ToneGenerator: see tone_generator.h.
#include "framework-bridge/tone_generator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <numbers>
#include <utility>

#include "common/clock.h"
#include "third_party/tone-tables/tone_tables.h"

namespace aa::bridge::audio {

namespace {

constexpr uint32_t kForever = tone_tables::kForever;
constexpr uint32_t kStepMs = 20;  // kCadenceMs

const tone_tables::Tone& tone_of(int tone) { return tone_tables::kTones[tone]; }

// The constructor's mRegion: -1 for CEPT.
int country_of(const std::string& name) {
  if (name.find("ca") != std::string::npos) return 0;
  for (size_t i = 0; i < std::size(tone_tables::kCountries); ++i) {
    if (name.find(tone_tables::kCountries[i]) != std::string::npos) return int(i);
  }
  return -1;
}

}  // namespace

// --- The samples --------------------------------------------------------------------------------------

ToneWave::Generator::Generator(uint32_t rate, uint16_t frequency, float volume) {
  constexpr float kAmplitude = 32000;  // GEN_AMP
  const double turn = 2 * std::numbers::pi * (frequency / double(rate));
  first = int16_t(-kAmplitude * std::sin(turn));
  s2 = first;
  amplitude = std::min<int32_t>(int16_t(32767. * 32767. * volume / kAmplitude), 32500);
  coefficient = int16_t(std::min(32768.0 * std::cos(turn), 32767.0));
}

void ToneWave::Generator::add(std::span<int16_t> out, Command command) {
  if (command == Command::kStart) {
    s1 = 0;
    s2 = first;
  }
  if (out.empty()) return;
  const auto next = [&] {
    const int32_t sample = int32_t((int64_t(coefficient) * s1) >> 14) - s2;
    s2 = std::exchange(s1, sample);
    return sample;
  };
  // Stopping, it fades over the whole of it.
  int64_t level = int64_t(amplitude) << 16;
  const int64_t less = command == Command::kStop ? level / int64_t(out.size()) : 0;
  for (int16_t& o : out) {
    o = int16_t(o + int16_t(((level >> 16) * next()) >> 15));
    level -= less;
  }
}

void ToneWave::set_next(int tone, int32_t duration_ms) {
  next_ = tone;
  next_duration_ = duration_ms;
}

void ToneWave::prepare() {
  generators_.clear();
  tone_ = next_;
  most_ = next_duration_ < 0 ? kForever : uint32_t(std::min<uint64_t>(kForever - 1, uint64_t(next_duration_) * rate_ / 1000));
  const tone_tables::Tone& tone = tone_of(tone_);
  for (const tone_tables::Segment* s = tone.segments; s->milliseconds != 0; ++s) {
    const auto count = std::find(std::begin(s->frequencies), std::end(s->frequencies), 0) - std::begin(s->frequencies);
    // numWaves counts the zero at the end too. A frequency keeps the level of the first segment that has it.
    for (int i = 0; i < count; ++i) generators_.try_emplace(s->frequencies[i], rate_, s->frequencies[i], 0.9f / float(count + 1));
  }
  total_ = 0;
  segment_ = repeated_ = looped_ = 0;
  const uint32_t first = tone.segments[0].milliseconds;
  segment_end_ = first == kForever ? kForever : uint32_t(std::min<uint64_t>(kForever - 1, uint64_t(first) * rate_ / 1000));
}

void ToneWave::end_after(uint64_t milliseconds) { most_ = uint32_t(std::min<uint64_t>(kForever - 1, milliseconds * rate_ / 1000)); }

void ToneWave::add_segment(std::span<int16_t> out, Command command) {
  for (const uint16_t f : tone_of(tone_).segments[segment_].frequencies) {
    if (f == 0) return;
    generators_.at(f).add(out, command);
  }
}

bool ToneWave::step(std::span<int16_t> out) {
  const tone_tables::Tone& tone = tone_of(tone_);
  Command command = Command::kContinue;
  if (state == State::kStarting) {
    command = Command::kStart;
  } else if (state == State::kStopping || state == State::kRestarting) {
    command = Command::kStop;
    segment_end_ = kForever;
  } else if (state != State::kPlaying) {
    return false;
  }
  // "Exit if tone sequence is over", or as long as asked.
  if (tone.segments[segment_].milliseconds == 0 || total_ > most_) {
    if (state == State::kPlaying) state = State::kStopping;
    if (tone.segments[segment_].milliseconds == 0) return false;
    command = Command::kStop;
    segment_end_ = kForever;
  }

  const auto silent = [&] { return tone.segments[segment_].frequencies[0] == 0; };
  bool sounds = !silent();
  if (segment_end_ != kForever && total_ > segment_end_) {
    // The end of a segment, fading out while the next one begins.
    if (sounds) {
      command = Command::kStop;
      add_segment(out, command);
    }
    const tone_tables::Segment& over = tone.segments[segment_];
    if (over.loops != 0 && looped_ < over.loops) {
      segment_ = over.loop_to;
      ++looped_;
    } else {
      if (over.loops != 0) looped_ = 0;
      ++segment_;
    }
    sounds = true;
    if (tone.segments[segment_].milliseconds == 0) {
      if (++repeated_ <= tone.repeats) {
        segment_ = uint16_t(tone.repeat_from);
        if (!silent()) command = Command::kStart;
      } else {
        sounds = false;
      }
    } else if (!silent()) {
      command = Command::kStart;
    } else {
      sounds = false;
    }
    // The product is made in 32 bits there too.
    segment_end_ = uint32_t(std::min<uint64_t>(kForever, uint64_t(segment_end_) + tone.segments[segment_].milliseconds * rate_ / 1000));
  }
  if (sounds) add_segment(out, command);
  return true;
}

ToneWave::Filled ToneWave::fill(std::span<int16_t> out) {
  Filled filled{out.size()};
  std::fill(out.begin(), out.end(), int16_t(0));
  const size_t period = rate_ * kStepMs / 1000;
  while (!out.empty()) {
    const size_t count = out.size() < period * 2 ? out.size() : period;
    total_ += count;
    if (step(out.first(count))) out = out.subspan(count);
    switch (state) {
      case State::kRestarting:
        prepare();
        state = State::kStarting;
        filled.signal = filled.restarted = true;
        break;
      case State::kStopping:
        state = State::kStopped;
        return filled;
      case State::kStopped:
        state = State::kInit;
        filled.signal = true;
        filled.samples = 0;
        return filled;
      case State::kStarting:
        state = State::kPlaying;
        filled.signal = true;
        break;
      case State::kPlaying:
        break;
      default:
        filled.samples = 0;
        return filled;
    }
  }
  return filled;
}

// --- The track ----------------------------------------------------------------------------------------

std::shared_ptr<ToneGenerator> ToneGenerator::create(float volume, const std::string& country) {
  auto g = std::make_shared<ToneGenerator>();
  g->country_ = country_of(country);
  g->session_ = new_unique_id(kUseSession);
  constexpr size_t kFrames = kOutputSampleRate * kStepMs / 1000;
  TrackParams params;
  params.sample_rate = kOutputSampleRate;
  params.channels = 1;
  params.format = Format::kPcm16;
  params.frame_count = kFrames * 2;
  ClientTrack::Callbacks callbacks;
  callbacks.more_data = [raw = g.get()](uint8_t* data, size_t size) {
    return raw->more_data({reinterpret_cast<int16_t*>(data), size / sizeof(int16_t)}) * sizeof(int16_t);
  };
  // No owner: close() ends the callback's thread.
  g->track_ = ClientTrack::create(params, kFrames, std::move(callbacks), nullptr);
  if (!g->track_) return nullptr;
  g->track_->set_volume(volume, volume);
  return g;
}

bool ToneGenerator::wait(std::unique_lock<std::mutex>& guard) {
  return changed_.wait_for(guard, std::chrono::seconds(3), [this, seen = signals_] { return signals_ != seen; });
}

size_t ToneGenerator::more_data(std::span<int16_t> out) {
  ToneWave::Filled filled;
  {
    std::lock_guard<std::mutex> guard(lock_);
    filled = wave_.fill(out);
    if (filled.restarted) started_ = clock::monotonic_nanos();
    // Before the caller goes on: it may start the track again at once.
    if (filled.samples == 0) track_->stop();
    if (filled.signal) ++signals_;
  }
  if (filled.signal) changed_.notify_all();
  return filled.samples;
}

bool ToneGenerator::start(int tone, int32_t duration_ms) {
  using State = ToneWave::State;
  if (tone < 0 || tone >= tone_tables::kToneCount) return false;
  if (country_ >= 0 && tone >= tone_tables::kFirstCallTone && tone <= tone_tables::kLastCallTone) {
    tone = tone_tables::kCallTones[country_][tone - tone_tables::kFirstCallTone];
  }
  if (tone == tone_tables::kSignalOff) return true;

  std::unique_lock<std::mutex> guard(lock_);
  // After a wait that timed out, AOSP makes another track.
  if (wave_.state == State::kIdle) wave_.state = State::kInit;
  wave_.set_next(tone, duration_ms);
  if (wave_.state == State::kStopped && !wait(guard)) {
    wave_.state = State::kIdle;
    return false;
  }
  bool started = true;
  if (wave_.state == State::kInit) {
    wave_.prepare();
    wave_.state = State::kStarting;
    started_ = clock::monotonic_nanos();
    const uint64_t seen = signals_;
    guard.unlock();
    track_->start();
    guard.lock();
    if (signals_ == seen && wave_.state == State::kStarting) started = wait(guard);
  } else {
    wave_.state = State::kRestarting;
    started_ = 0;
    started = wait(guard);
  }
  if (!started) wave_.state = State::kIdle;
  return started && wave_.state != State::kIdle;
}

void ToneGenerator::stop() {
  using State = ToneWave::State;
  std::unique_lock<std::mutex> guard(lock_);
  if (wave_.state == State::kIdle || wave_.state == State::kInit) return;
  if (wave_.state != State::kStopping && wave_.state != State::kStopped) {
    // "If the start time is valid, make sure that the number of audio samples produced corresponds at least to the
    // time between the start and stop commands."
    if (started_ != 0) wave_.end_after(uint64_t(clock::monotonic_nanos() - started_) / 1'000'000);
    else wave_.state = State::kStopping;
  }
  if (!wait(guard)) {
    wave_.state = State::kIdle;
    guard.unlock();
    track_->stop();
  }
}

void ToneGenerator::close() {
  stop();
  track_->destroy();
}

}  // namespace aa::bridge::audio
