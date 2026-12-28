#pragma once
// android::ToneGenerator (frameworks/av/media/libaudioclient/ToneGenerator.cpp, android-17.0.0_r1): the tones of a
// telephone, sums of sine waves in 16 bits mono, made by the callback of an output track.
//
// ToneWave is what that callback makes, without a track: the same samples each time for a tone of a given length.
// A tone that stop() ends lasts as long as the time since its start.
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>

#include "framework-bridge/opensles_track.h"

namespace aa::bridge::audio {

class ToneWave {
 public:
  enum class State { kIdle, kInit, kStarting, kPlaying, kStopping, kStopped, kRestarting };
  struct Filled {
    size_t samples = 0;      // 0: the track is to be stopped
    bool signal = false;     // whoever waits in start or stop may look again
    bool restarted = false;  // the next tone began
  };

  explicit ToneWave(uint32_t rate) : rate_(rate) {}
  // The tone to play next, by ToneGenerator.TONE_* or one of a country's, and its length: negative, its own.
  void set_next(int tone, int32_t duration_ms);
  // prepareWave: the next tone from its beginning.
  void prepare();
  // stopTone: the tone ends once it has lasted that long.
  void end_after(uint64_t milliseconds);
  // onMoreData, by 20 ms at a time.
  Filled fill(std::span<int16_t> out);

  State state = State::kInit;

 private:
  enum class Command { kStart, kContinue, kStop };
  // WaveGenerator: a resonator of the second order in fixed point.
  struct Generator {
    Generator(uint32_t rate, uint16_t frequency, float volume);
    void add(std::span<int16_t> out, Command command);
    int32_t coefficient, amplitude, first;  // Q14, Q15, the delay line's start
    int32_t s1 = 0, s2 = 0;
  };
  void add_segment(std::span<int16_t> out, Command command);
  // One step of 20 ms at most; false when the tone is over.
  bool step(std::span<int16_t> out);

  uint32_t rate_;
  int next_ = -1, tone_ = -1;
  int32_t next_duration_ = 0;
  std::map<uint16_t, Generator> generators_;
  uint64_t total_ = 0;
  uint32_t most_ = 0, segment_end_ = 0;
  uint16_t segment_ = 0, repeated_ = 0, looped_ = 0;
};

class ToneGenerator {
 public:
  // `country`: gsm.operator.iso-country, which chooses the tones of a call. Null when there is no output.
  static std::shared_ptr<ToneGenerator> create(float volume, const std::string& country);
  // Both wait for the callback, 3 seconds at most.
  bool start(int tone, int32_t duration_ms);
  void stop();
  // Stops, and leaves the output. To be called before the last reference goes.
  void close();
  int32_t session() const { return session_; }

 private:
  size_t more_data(std::span<int16_t> out);
  bool wait(std::unique_lock<std::mutex>& guard);

  int country_ = -1;
  int32_t session_ = 0;
  std::shared_ptr<ClientTrack> track_;
  std::mutex lock_;  // of what follows
  std::condition_variable changed_;
  uint64_t signals_ = 0;
  ToneWave wave_{kOutputSampleRate};
  int64_t started_ = 0;  // CLOCK_MONOTONIC in ns; 0: not known
};

}  // namespace aa::bridge::audio
