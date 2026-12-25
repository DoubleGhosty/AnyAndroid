// The audio player of libOpenSLES (SL_OBJECTID_AUDIOPLAYER) with a buffer queue of PCM, after
// frameworks/wilhelm at android-17.0.0_r1 (data.cpp, channels.cpp, android/AudioPlayer_to_android.cpp and
// the interfaces of itf/). It plays on a track of opensles_track.h: the queue's buffers are copied into it
// by the track's thread, where the queue's callback runs too, one period after a buffer was taken whole;
// an empty queue ends the head (SL_PLAYEVENT_HEADATEND) and stops the track, which the next Enqueue
// starts again, the play state staying PLAYING. The position is the track's: it goes back to 0 then.
//
// SL_PLAYEVENT_HEADATEND comes from another thread, as wilhelm sends it from its pool.
//
// Not done, SL_RESULT_FEATURE_UNSUPPORTED: the sources that wilhelm gives to stagefright (a URI, a
// descriptor, an AAC or MPEG-2 TS queue) and decoding into a queue, AcquireJavaProxy. The performance mode
// that GetConfiguration gives after Realize takes "fast" for a track of the output's rate, mono or stereo.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <numbers>
#include <span>
#include <string_view>
#include <strings.h>
#include <utility>

#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/opensles_objects.h"
#include "framework-bridge/opensles_track.h"

namespace aa::bridge::sles {

namespace {

// SL_DATALOCATOR_*, SL_DATAFORMAT_*.
enum Locator : uint32_t {
  kNoLocator = 0,
  kUri = 1,
  kAddress = 2,
  kIoDevice = 3,
  kOutputMix = 4,
  kBufferQueue = 6,
  kMidiBufferQueue = 7,
  kAndroidFd = 0x800007BC,
  kAndroidSimpleBufferQueue = 0x800007BD,
  kAndroidBufferQueue = 0x800007BE,
};
enum FormatType : uint32_t { kNoFormat = 0, kMime = 1, kPcm = 2, kPcmEx = 4 };
constexpr uint32_t kSigned = 1, kUnsigned = 2, kFloat = 3;  // SL_ANDROID_PCM_REPRESENTATION_*
constexpr uint32_t kBigEndian = 1, kLittleEndian = 2;
constexpr uint32_t kStopped = 1, kPaused = 2, kPlaying = 3;  // SL_PLAYSTATE_*
constexpr uint32_t kHeadAtEnd = 1, kHeadAtMarker = 2, kHeadAtNewPosition = 4, kHeadStalled = 0x10, kAllPlayEvents = 0x1F;
constexpr uint32_t kTimeUnknown = 0xFFFFFFFFu;
constexpr uint32_t kUnderflow = 1, kSufficientData = 2;          // SL_PREFETCHSTATUS_*
constexpr uint32_t kStatusChange = 1, kFillLevelChange = 2;      // SL_PREFETCHEVENT_*
constexpr int16_t kMillibelMin = -32768;
constexpr uint32_t kNoPitchCorrection = 0x400, kAllRateProperties = 0xF00;  // SL_RATEPROP_*

struct PcmFormat {
  uint32_t type, channels, rate_mhz, bits, container, mask, endianness, representation;
};
struct MimeFormat {
  uint32_t type;
  const char* mime;
  uint32_t container;
};
struct QueueLocator {
  uint32_t type, buffers;
};
struct PointerLocator {  // SLDataLocator_URI, SLDataLocator_OutputMix
  uint32_t type;
  const void* pointer;
};
struct AddressLocator {
  uint32_t type;
  const void* address;
  uint32_t length;
};

using QueueCallback = void AA_SYSV(const Itf*, void* context);
using EventCallback = void AA_SYSV(const Itf*, void* context, uint32_t event);

// ANDROID_PERFORMANCE_MODE_*, by SL_ANDROID_PERFORMANCE_*'s values.
enum PerformanceMode : uint32_t { kNone = 0, kLatency = 1, kLatencyEffects = 2, kPowerSaving = 3 };
constexpr int32_t kStreamMedia = 3, kStreamLast = 5;  // SL_ANDROID_STREAM_*

float amplification(int millibel) { return std::pow(10.0f, float(millibel) / 2000.0f); }

struct Player final : Object {
  using Object::Object;
  uint32_t realize() override;
  bool refuses(int number) const override { return number == k_MUTESOLO && format.channels == 1; }
  void on_destroy() override;

  uint32_t rate() const { return format.rate_mhz / 1000; }
  // Those below are called with the lock.
  void update_volume();
  void use_event_mask();

  // Unlocks, then does what the change of state left to do without the lock.
  void unlock_and_start(std::unique_lock<std::mutex>& guard, bool enqueued);

  // From the track's thread.
  size_t more_data(uint8_t* data, size_t size);
  void tell_play_event(uint32_t event, bool masked);

  PcmFormat format{};
  std::shared_ptr<Object> output_mix;
  std::shared_ptr<audio::ClientTrack> track;  // from Realize to Destroy

  // SLPlayItf
  uint32_t play_state = kStopped;
  EventCallback* play_callback = nullptr;
  void* play_context = nullptr;
  uint32_t play_events = 0, marker = kTimeUnknown, update_period = 1000;

  // SLBufferQueueItf, SLAndroidSimpleBufferQueueItf
  struct Buffer {
    const uint8_t* data;
    uint32_t size;
  };
  std::deque<Buffer> queue;
  uint32_t queue_size = 0, play_index = 0;
  size_t consumed = 0;  // of the first buffer
  bool callback_pending = false;
  QueueCallback* queue_callback = nullptr;
  void* queue_context = nullptr;

  // SLPrefetchStatusItf
  uint32_t prefetch_status = kUnderflow;
  int16_t prefetch_level = 0, prefetch_period = 100;
  EventCallback* prefetch_callback = nullptr;
  void* prefetch_context = nullptr;
  uint32_t prefetch_events = 0;

  // SLVolumeItf, SLMuteSoloItf, SLEffectSendItf
  int16_t level = 0, stereo_position = 0, direct_level = 0;
  bool mute = false, stereo_enabled = false;
  uint8_t mute_mask = 0, solo_mask = 0;

  // SLPlaybackRateItf
  int16_t playback_rate = 1000;
  uint32_t rate_properties = kNoPitchCorrection;

  // SLSeekItf, SLAndroidConfigurationItf
  int32_t stream_type = kStreamMedia;
  uint32_t performance = kLatency;
};

// The prefetch callback, for each of `events`.
void tell_prefetch(Player& p, EventCallback* callback, void* context, uint32_t events) {
  for (uint32_t event : {kStatusChange, kFillLevelChange}) {
    if (callback && (events & event)) callback(p.itf(k_PREFETCHSTATUS), context, event);
  }
}

// android_audioPlayer_volumeUpdate, android_player_volumeUpdate.
void Player::update_volume() {
  if (!track) return;
  bool audible[2] = {true, true};
  if (format.channels >= 2) {
    for (int side = 0; side < 2; ++side) {
      const uint8_t mine = uint8_t(1u << side), other = uint8_t(2u >> side);
      audible[side] = !(mute_mask & mine) && ((solo_mask & mine) || !(solo_mask & other));
    }
  }
  float volume[2];
  volume[0] = volume[1] = amplification(level) * amplification(direct_level);
  if (stereo_enabled) {
    if (format.channels == 1) {
      const double theta = (1000 + stereo_position) * (std::numbers::pi / 4) / 1000.0;
      volume[0] *= float(std::cos(theta));
      volume[1] *= float(std::sin(theta));
    } else if (stereo_position > 0) {
      volume[0] *= float(1000 - stereo_position) / 1000.0f;
    } else {
      volume[1] *= float(1000 + stereo_position) / 1000.0f;
    }
  }
  track->set_volume(mute || !audible[0] ? 0 : volume[0], mute || !audible[1] ? 0 : volume[1]);
}

void Player::use_event_mask() {
  if (!track) return;
  const auto frames = [this](uint32_t ms) { return uint32_t(uint64_t(ms) * rate() / 1000); };
  track->set_marker((play_events & kHeadAtMarker) && marker != kTimeUnknown ? frames(marker) : 0);
  track->set_update_period((play_events & kHeadAtNewPosition) ? frames(update_period) : 0);
}

void Player::unlock_and_start(std::unique_lock<std::mutex>& guard, bool enqueued) {
  uint32_t events = 0;
  if (enqueued && has(k_PREFETCHSTATUS)) {
    prefetch_status = kSufficientData;
    prefetch_level = 1000;
    events = prefetch_events;
  }
  EventCallback* callback = prefetch_callback;
  void* context = prefetch_context;
  const auto to_start = track;
  guard.unlock();
  tell_prefetch(*this, callback, context, events);
  if (to_start) to_start->start();
}

void Player::tell_play_event(uint32_t event, bool masked) {
  std::unique_lock<std::mutex> guard(lock);
  EventCallback* callback = masked && !(play_events & event) ? nullptr : play_callback;
  void* context = play_context;
  if (state == ObjectState::kDestroying) return;
  guard.unlock();
  if (callback) callback(itf(k_PLAY), context, event);
}

// audioTrack_handleMoreData_lockPlay.
size_t Player::more_data(uint8_t* data, size_t size) {
  std::unique_lock<std::mutex> guard(lock);
  if (callback_pending && queue_callback && state == ObjectState::kRealized) {
    QueueCallback* callback = queue_callback;
    void* context = queue_context;
    guard.unlock();
    callback(itf(k_BUFFERQUEUE), context);
    guard.lock();
    callback_pending = false;
  }
  if (state == ObjectState::kDestroying) return 0;
  if (!queue.empty()) {
    const Buffer front = queue.front();
    const size_t n = std::min(size, front.size - consumed);
    std::memcpy(data, front.data + consumed, n);
    consumed += n;
    if (consumed == front.size) {
      consumed = 0;
      queue.pop_front();
      play_index++;
      callback_pending = true;
    }
    return n;
  }
  if ((play_events & kHeadAtEnd) && play_callback) {
    audio::run_native_thread("SLES event", [player = std::static_pointer_cast<Player>(shared_from_this())] {
      player->tell_play_event(kHeadAtEnd, true);
    });
  }
  uint32_t events = 0;
  if (has(k_PREFETCHSTATUS)) {
    prefetch_status = kUnderflow;
    prefetch_level = 0;
    events = prefetch_events;
  }
  EventCallback* callback = prefetch_callback;
  void* context = prefetch_context;
  // With the lock: an Enqueue that follows starts the track again.
  track->stop();
  guard.unlock();
  tell_prefetch(*this, callback, context, events);
  return 0;
}

// android_audioPlayer_realize.
uint32_t Player::realize() {
  audio::TrackParams params;
  params.sample_rate = rate();
  params.channels = format.channels;
  switch (format.container) {
    case 8:
      params.format = audio::Format::kPcm8;
      break;
    case 16:
      params.format = audio::Format::kPcm16;
      break;
    case 24:
      params.format = audio::Format::kPcm24;
      break;
    default:
      params.format = format.type == kPcmEx && format.representation == kFloat ? audio::Format::kFloat : audio::Format::kPcm32;
      break;
  }
  // The places of the channels are ignored, as wilhelm does: only their count matters, or their indices.
  if (format.mask & audio::kIndexMask) params.channel_mask = format.mask;
  // Two mixer periods of 20 ms, which is what a phone's normal mixer needs.
  const size_t period = (size_t(audio::kPeriodFrames) * params.sample_rate + audio::kOutputSampleRate - 1) / audio::kOutputSampleRate;
  params.frame_count = 4 * period;

  // Effects, and what goes with them, take the fast track away.
  if (performance == kLatency || performance == kLatencyEffects) {
    bool effects = false;
    for (int number : {k_BASSBOOST, k_EFFECTSEND, k_ENVIRONMENTALREVERB, k_EQUALIZER, k_PLAYBACKRATE, k_PRESETREVERB, k_VIRTUALIZER,
                       k_ANDROIDEFFECT, k_ANDROIDEFFECTSEND}) {
      effects = effects || has(number);
    }
    if (effects || params.sample_rate != audio::kOutputSampleRate || params.channels > 2) performance = kNone;
  } else {
    performance = kNone;  // no output with a deep buffer
  }

  audio::ClientTrack::Callbacks callbacks;
  callbacks.more_data = [this](uint8_t* data, size_t size) { return more_data(data, size); };
  callbacks.marker = [this] { tell_play_event(kHeadAtMarker, false); };
  callbacks.new_position = [this] { tell_play_event(kHeadAtNewPosition, false); };
  callbacks.underrun = [this] { tell_play_event(kHeadStalled, true); };
  track = audio::ClientTrack::create(params, period, std::move(callbacks), shared_from_this());
  if (!track) {
    log_error("AudioTrack::initCheck status %d", -12);
    return kContentUnsupported;
  }
  return kSuccess;
}

void Player::on_destroy() {
  if (track) track->destroy();
  if (output_mix) {
    std::lock_guard<std::mutex> guard(output_mix->lock);
    output_mix->references--;
  }
}

Player& player(const Itf* self) { return of<Player>(self); }

// A getter: NULL is refused, the value read with the lock.
template <typename T, typename Get>
uint32_t get(const Itf* self, T* out, Get value) {
  if (!out) return kParameterInvalid;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  *out = T(value(p));
  return kSuccess;
}

// --- SLPlayItf ------------------------------------------------------------------------------------

uint32_t AA_SYSV play_set_state(const Itf* self, uint32_t state) {
  if (state < kStopped || state > kPlaying) return kParameterInvalid;
  Player& p = player(self);
  std::unique_lock<std::mutex> guard(p.lock);
  if (state == p.play_state) return kSuccess;
  p.play_state = state;
  if (!p.track) return kSuccess;
  if (state == kPlaying) {
    p.unlock_and_start(guard, false);
  } else if (state == kPaused) {
    p.track->pause();
  } else {
    p.track->stop();
  }
  return kSuccess;
}
uint32_t AA_SYSV play_get_state(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.play_state; });
}
// A queue has no end.
uint32_t AA_SYSV play_get_duration(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player&) { return kTimeUnknown; });
}
uint32_t AA_SYSV play_get_position(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.track ? uint64_t(p.track->position()) * 1000 / p.rate() : 0; });
}
uint32_t AA_SYSV play_register_callback(const Itf* self, EventCallback* callback, void* context) {
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  p.play_callback = callback;
  p.play_context = context;
  return kSuccess;
}
uint32_t AA_SYSV play_set_events(const Itf* self, uint32_t events) {
  if (events & ~kAllPlayEvents) return kParameterInvalid;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  if (p.play_events == events) return kSuccess;
  p.play_events = events;
  p.use_event_mask();
  return kSuccess;
}
uint32_t AA_SYSV play_get_events(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.play_events; });
}
void set_marker(Player& p, uint32_t ms) {
  std::lock_guard<std::mutex> guard(p.lock);
  if (p.marker == ms) return;
  p.marker = ms;
  if (p.play_events & kHeadAtMarker) p.use_event_mask();
}
uint32_t AA_SYSV play_set_marker(const Itf* self, uint32_t ms) {
  if (ms == kTimeUnknown) return kParameterInvalid;
  set_marker(player(self), ms);
  return kSuccess;
}
uint32_t AA_SYSV play_clear_marker(const Itf* self) {
  set_marker(player(self), kTimeUnknown);
  return kSuccess;
}
uint32_t AA_SYSV play_get_marker(const Itf* self, uint32_t* out) {
  const uint32_t result = get(self, out, [](Player& p) { return p.marker; });
  return result == kSuccess && *out == kTimeUnknown ? uint32_t(kPreconditionsViolated) : result;
}
uint32_t AA_SYSV play_set_period(const Itf* self, uint32_t ms) {
  if (ms == 0) return kParameterInvalid;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  if (p.update_period == ms) return kSuccess;
  p.update_period = ms;
  if (p.play_events & kHeadAtNewPosition) p.use_event_mask();
  return kSuccess;
}
uint32_t AA_SYSV play_get_period(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.update_period; });
}
void* const kPlayTable[] = {addr(&play_set_state), addr(&play_get_state), addr(&play_get_duration), addr(&play_get_position),
                            addr(&play_register_callback), addr(&play_set_events), addr(&play_get_events), addr(&play_set_marker),
                            addr(&play_clear_marker), addr(&play_get_marker), addr(&play_set_period), addr(&play_get_period)};

// --- SLBufferQueueItf, SLAndroidSimpleBufferQueueItf ----------------------------------------------

struct QueueState {
  uint32_t count, index;
};

uint32_t AA_SYSV queue_enqueue(const Itf* self, const void* data, uint32_t size) {
  if (!data || size == 0) return kParameterInvalid;
  Player& p = player(self);
  std::unique_lock<std::mutex> guard(p.lock);
  if (p.queue.size() >= p.queue_size) return kBufferInsufficient;
  p.queue.push_back({static_cast<const uint8_t*>(data), size});
  if (p.queue.size() == 1 && p.play_state == kPlaying) p.unlock_and_start(guard, true);
  return kSuccess;
}
uint32_t AA_SYSV queue_clear(const Itf* self) {
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  if (p.track) p.track->flush();
  p.queue.clear();
  p.play_index = 0;
  p.consumed = 0;
  p.callback_pending = false;
  return kSuccess;
}
uint32_t AA_SYSV queue_get_state(const Itf* self, QueueState* out) {
  return get(self, out, [](Player& p) { return QueueState{uint32_t(p.queue.size()), p.play_index}; });
}
uint32_t AA_SYSV queue_register_callback(const Itf* self, QueueCallback* callback, void* context) {
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  if (p.play_state != kStopped) return kPreconditionsViolated;
  p.queue_callback = callback;
  p.queue_context = context;
  return kSuccess;
}
void* const kQueueTable[] = {addr(&queue_enqueue), addr(&queue_clear), addr(&queue_get_state), addr(&queue_register_callback)};

// --- SLPrefetchStatusItf --------------------------------------------------------------------------

uint32_t AA_SYSV prefetch_get_status(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.prefetch_status; });
}
uint32_t AA_SYSV prefetch_get_level(const Itf* self, int16_t* out) {
  return get(self, out, [](Player& p) { return p.prefetch_level; });
}
uint32_t AA_SYSV prefetch_register_callback(const Itf* self, EventCallback* callback, void* context) {
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  p.prefetch_callback = callback;
  p.prefetch_context = context;
  return kSuccess;
}
uint32_t AA_SYSV prefetch_set_events(const Itf* self, uint32_t events) {
  if (events & ~(kStatusChange | kFillLevelChange)) return kParameterInvalid;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  p.prefetch_events = events;
  return kSuccess;
}
uint32_t AA_SYSV prefetch_get_events(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.prefetch_events; });
}
uint32_t AA_SYSV prefetch_set_period(const Itf* self, int16_t period) {
  if (period == 0) return kParameterInvalid;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  p.prefetch_period = period;
  return kSuccess;
}
uint32_t AA_SYSV prefetch_get_period(const Itf* self, int16_t* out) {
  return get(self, out, [](Player& p) { return p.prefetch_period; });
}
void* const kPrefetchTable[] = {addr(&prefetch_get_status), addr(&prefetch_get_level), addr(&prefetch_register_callback),
                                addr(&prefetch_set_events), addr(&prefetch_get_events), addr(&prefetch_set_period),
                                addr(&prefetch_get_period)};

// --- SLVolumeItf ----------------------------------------------------------------------------------

// Sets a value the gain depends on.
template <typename T>
uint32_t set_gain(const Itf* self, T Player::* field, T value) {
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  if (p.*field == value) return kSuccess;
  p.*field = value;
  p.update_volume();
  return kSuccess;
}

uint32_t AA_SYSV volume_set_level(const Itf* self, int16_t level) {
  return level > 0 ? uint32_t(kParameterInvalid) : set_gain(self, &Player::level, level);
}
uint32_t AA_SYSV volume_get_level(const Itf* self, int16_t* out) {
  return get(self, out, [](Player& p) { return p.level; });
}
uint32_t AA_SYSV volume_get_max(const Itf* self, int16_t* out) {
  return get(self, out, [](Player&) { return 0; });
}
uint32_t AA_SYSV volume_set_mute(const Itf* self, uint32_t mute) { return set_gain(self, &Player::mute, mute != 0); }
uint32_t AA_SYSV volume_get_mute(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.mute; });
}
uint32_t AA_SYSV volume_enable_stereo(const Itf* self, uint32_t enable) {
  return set_gain(self, &Player::stereo_enabled, enable != 0);
}
uint32_t AA_SYSV volume_is_stereo(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.stereo_enabled; });
}
uint32_t AA_SYSV volume_set_stereo(const Itf* self, int16_t position) {
  return position < -1000 || position > 1000 ? uint32_t(kParameterInvalid) : set_gain(self, &Player::stereo_position, position);
}
uint32_t AA_SYSV volume_get_stereo(const Itf* self, int16_t* out) {
  return get(self, out, [](Player& p) { return p.stereo_position; });
}
void* const kVolumeTable[] = {addr(&volume_set_level), addr(&volume_get_level), addr(&volume_get_max), addr(&volume_set_mute),
                              addr(&volume_get_mute), addr(&volume_enable_stereo), addr(&volume_is_stereo),
                              addr(&volume_set_stereo), addr(&volume_get_stereo)};

// --- SLMuteSoloItf --------------------------------------------------------------------------------

template <uint8_t Player::* kMask>
uint32_t AA_SYSV channel_set(const Itf* self, uint8_t channel, uint32_t on) {
  Player& p = player(self);
  if (p.format.channels <= 1) return kFeatureUnsupported;
  if (channel >= p.format.channels) return kParameterInvalid;
  std::lock_guard<std::mutex> guard(p.lock);
  const uint8_t bit = uint8_t(1u << channel);
  p.*kMask = uint8_t(on ? p.*kMask | bit : p.*kMask & ~bit);
  p.update_volume();
  return kSuccess;
}
template <uint8_t Player::* kMask>
uint32_t AA_SYSV channel_get(const Itf* self, uint8_t channel, uint32_t* out) {
  const uint32_t result = get(self, out, [channel](Player& p) { return channel < p.format.channels && (p.*kMask >> channel & 1); });
  if (result != kSuccess) return result;
  const uint32_t channels = player(self).format.channels;
  return channels <= 1 ? kFeatureUnsupported : channel >= channels ? kParameterInvalid : kSuccess;
}
uint32_t AA_SYSV channel_count(const Itf* self, uint8_t* out) {
  return get(self, out, [](Player& p) { return p.format.channels; });
}
void* const kMuteSoloTable[] = {addr(&channel_set<&Player::mute_mask>), addr(&channel_get<&Player::mute_mask>),
                                addr(&channel_set<&Player::solo_mask>), addr(&channel_get<&Player::solo_mask>), addr(&channel_count)};

// --- SLEffectSendItf, SLAndroidEffectSendItf: the direct level, and no effect to send to -------------

uint32_t no_effect(const void* effect) {
  log_error("EffectSend on unknown aux effect %p", effect);
  return kParameterInvalid;
}
uint32_t AA_SYSV send_enable(const Itf*, const void* effect, uint32_t, int16_t level) {
  return level > 0 ? uint32_t(kParameterInvalid) : no_effect(effect);
}
uint32_t AA_SYSV send_is_enabled(const Itf*, const void* effect, uint32_t* out) {
  if (!out) return kParameterInvalid;
  *out = 0;
  return no_effect(effect);
}
uint32_t AA_SYSV android_send_is_enabled(const Itf*, const void*, uint32_t* out) {
  if (!out) return kParameterInvalid;
  *out = 0;
  return kSuccess;
}
uint32_t AA_SYSV send_set_direct(const Itf* self, int16_t level) {
  return level > 0 ? uint32_t(kParameterInvalid) : set_gain(self, &Player::direct_level, level);
}
uint32_t AA_SYSV send_get_direct(const Itf* self, int16_t* out) {
  return get(self, out, [](Player& p) { return p.direct_level; });
}
uint32_t AA_SYSV send_set_level(const Itf*, const void* effect, int16_t level) {
  return level > 0 ? uint32_t(kParameterInvalid) : no_effect(effect);
}
uint32_t AA_SYSV send_get_level(const Itf*, const void* effect, int16_t* out) {
  return out ? no_effect(effect) : uint32_t(kParameterInvalid);
}
void* const kEffectSendTable[] = {addr(&send_enable), addr(&send_is_enabled), addr(&send_set_direct),
                                  addr(&send_get_direct), addr(&send_set_level), addr(&send_get_level)};
void* const kAndroidEffectSendTable[] = {addr(&send_enable), addr(&android_send_is_enabled), addr(&send_set_direct),
                                         addr(&send_get_direct), addr(&send_set_level), addr(&send_get_level)};

// --- SLPlaybackRateItf ----------------------------------------------------------------------------

constexpr int16_t kMinRate = 500, kMaxRate = 2000;

uint32_t AA_SYSV rate_set(const Itf* self, int16_t rate) {
  if (rate < kMinRate || rate > kMaxRate) return kParameterInvalid;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  if (p.track) p.track->set_sample_rate(uint32_t(float(p.rate()) * (float(rate) / 1000.0f)));
  p.playback_rate = rate;
  return kSuccess;
}
uint32_t AA_SYSV rate_get(const Itf* self, int16_t* out) {
  return get(self, out, [](Player& p) { return p.playback_rate; });
}
uint32_t AA_SYSV rate_set_properties(const Itf* self, uint32_t properties) {
  if (properties & ~kAllRateProperties) return kParameterInvalid;
  if (!(properties & kNoPitchCorrection)) return kFeatureUnsupported;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  p.rate_properties = properties;
  return kSuccess;
}
uint32_t AA_SYSV rate_get_properties(const Itf* self, uint32_t* out) {
  return get(self, out, [](Player& p) { return p.rate_properties; });
}
uint32_t AA_SYSV rate_get_capabilities(const Itf*, int16_t rate, uint32_t* out) {
  if (!out) return kParameterInvalid;
  const bool known = rate >= kMinRate && rate <= kMaxRate;
  *out = known ? kNoPitchCorrection : 0;
  return known ? kSuccess : kParameterInvalid;
}
uint32_t AA_SYSV rate_get_range(const Itf*, uint8_t index, int16_t* least, int16_t* most, int16_t* step, uint32_t* capabilities) {
  if (!least || !most || !step || !capabilities || index > 0) return kParameterInvalid;
  *least = kMinRate;
  *most = kMaxRate;
  *step = 0;
  *capabilities = kNoPitchCorrection;
  return kSuccess;
}
void* const kPlaybackRateTable[] = {addr(&rate_set), addr(&rate_get), addr(&rate_set_properties),
                                    addr(&rate_get_properties), addr(&rate_get_capabilities), addr(&rate_get_range)};

// --- SLSeekItf: a queue does not seek; wilhelm says so only for the loop ------------------------------

uint32_t AA_SYSV seek_set_position(const Itf*, uint32_t, uint32_t mode) { return mode == 1 || mode == 2 ? kSuccess : kParameterInvalid; }
uint32_t AA_SYSV seek_set_loop(const Itf*, uint32_t, uint32_t start, uint32_t end) {
  return start < end ? kFeatureUnsupported : kParameterInvalid;
}
uint32_t AA_SYSV seek_get_loop(const Itf*, uint32_t* enabled, uint32_t* start, uint32_t* end) {
  if (!enabled || !start || !end) return kParameterInvalid;
  *enabled = 0;
  *start = 0;
  *end = kTimeUnknown;
  return kSuccess;
}
void* const kSeekTable[] = {addr(&seek_set_position), addr(&seek_set_loop), addr(&seek_get_loop)};

// --- SLMetadataExtractionItf: none of a queue -------------------------------------------------------

uint32_t AA_SYSV no_metadata(const Itf*) { return kParameterInvalid; }
void* const kMetadataTable[] = {addr(&no_metadata), addr(&no_metadata), addr(&no_metadata), addr(&no_metadata),
                                addr(&no_metadata), addr(&no_metadata), addr(&no_metadata)};

// --- SLAndroidBufferQueueItf: not this player's source ------------------------------------------------

uint32_t AA_SYSV no_android_queue(const Itf*) { return kParameterInvalid; }
void* const kAndroidQueueTable[] = {addr(&no_android_queue), addr(&no_android_queue), addr(&no_android_queue),
                                    addr(&no_android_queue), addr(&no_android_queue), addr(&no_android_queue)};

// --- SLAndroidConfigurationItf --------------------------------------------------------------------

constexpr std::string_view kStreamTypeKey = "androidPlaybackStreamType", kPerformanceKey = "androidPerformanceMode";

uint32_t AA_SYSV config_set(const Itf* self, const char* key, const void* value, uint32_t size) {
  if (!key || !value || size == 0) return kParameterInvalid;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  const bool stream = key == kStreamTypeKey;
  if (!stream && key != kPerformanceKey) {
    log_error("Unknown configuration key %s", key);
    return kParameterInvalid;
  }
  if (size < 4) return kBufferInsufficient;
  uint32_t v;
  std::memcpy(&v, value, 4);
  const bool known = v <= uint32_t(stream ? kStreamLast : int32_t(kPowerSaving));
  if (p.state != ObjectState::kUnrealized) {
    log_error("Error setting %s: player already realized", key);
    return kPreconditionsViolated;
  }
  // An unknown value is refused, and the default taken.
  if (stream) {
    p.stream_type = known ? int32_t(v) : kStreamMedia;
  } else {
    p.performance = known ? v : uint32_t(kLatency);
  }
  return known ? kSuccess : kParameterInvalid;
}
uint32_t AA_SYSV config_get(const Itf* self, const char* key, uint32_t* size, void* value) {
  if (!key || !size) return kParameterInvalid;
  Player& p = player(self);
  std::lock_guard<std::mutex> guard(p.lock);
  const bool stream = key == kStreamTypeKey;
  if (!stream && key != kPerformanceKey) return kParameterInvalid;
  uint32_t result = kSuccess;
  if (value && *size < 4) {
    result = kBufferInsufficient;
  } else if (value) {
    const uint32_t v = stream ? uint32_t(p.stream_type) : p.performance;
    std::memcpy(value, &v, 4);
  }
  *size = 4;
  return result;
}
uint32_t AA_SYSV config_acquire_proxy(const Itf*, uint32_t type, void** proxy) {
  if (!proxy || type != 1) return kParameterInvalid;
  log_error("[AnyAndroid] AcquireJavaProxy: no routing for this player");
  return kFeatureUnsupported;
}
uint32_t AA_SYSV config_release_proxy(const Itf*, uint32_t) { return kParameterInvalid; }
void* const kConfigurationTable[] = {addr(&config_set), addr(&config_get), addr(&config_acquire_proxy), addr(&config_release_proxy)};

constexpr InterfaceSlot kPlayerInterfaces[] = {
    {k_OBJECT, Kind::kImplicitPrerealize, kObjectTable},
    {k_DYNAMICINTERFACEMANAGEMENT, Kind::kImplicit, kDynamicInterfaceTable},
    {k_PLAY, Kind::kImplicit, kPlayTable},
    {k_3DDOPPLER, Kind::kUnavailable, nullptr},
    {k_3DGROUPING, Kind::kUnavailable, nullptr},
    {k_3DLOCATION, Kind::kUnavailable, nullptr},
    {k_3DSOURCE, Kind::kUnavailable, nullptr},
    {k_BUFFERQUEUE, Kind::kExplicit, kQueueTable},
    {k_EFFECTSEND, Kind::kExplicit, kEffectSendTable},
    {k_MUTESOLO, Kind::kExplicit, kMuteSoloTable},
    {k_METADATAEXTRACTION, Kind::kDynamic, kMetadataTable},
    {k_METADATATRAVERSAL, Kind::kUnavailable, nullptr},
    {k_PREFETCHSTATUS, Kind::kExplicit, kPrefetchTable},
    {k_RATEPITCH, Kind::kUnavailable, nullptr},
    {k_SEEK, Kind::kExplicit, kSeekTable},
    {k_VOLUME, Kind::kExplicit, kVolumeTable},
    {k_3DMACROSCOPIC, Kind::kUnavailable, nullptr},
    {k_BASSBOOST, Kind::kDynamic, nullptr, false},
    {k_DYNAMICSOURCE, Kind::kUnavailable, nullptr},
    {k_ENVIRONMENTALREVERB, Kind::kDynamic, nullptr, false},
    {k_EQUALIZER, Kind::kDynamic, nullptr, false},
    {k_PITCH, Kind::kUnavailable, nullptr},
    {k_PRESETREVERB, Kind::kDynamic, nullptr, false},
    {k_PLAYBACKRATE, Kind::kDynamic, kPlaybackRateTable},
    {k_VIRTUALIZER, Kind::kDynamic, nullptr, false},
    {k_VISUALIZATION, Kind::kUnavailable, nullptr},
    {k_ANDROIDEFFECT, Kind::kExplicit, kAndroidEffectTable},
    {k_ANDROIDEFFECTSEND, Kind::kExplicit, kAndroidEffectSendTable},
    {k_ANDROIDCONFIGURATION, Kind::kExplicitPrerealize, kConfigurationTable},
    {k_ANDROIDBUFFERQUEUESOURCE, Kind::kExplicit, kAndroidQueueTable},
};
static_assert(std::size(kPlayerInterfaces) <= kMaxInterfaces);

// --- What the application plays, and where (data.cpp) -------------------------------------------------

uint32_t type_of(const void* data) {
  uint32_t type = 0;
  if (data) std::memcpy(&type, data, sizeof type);
  return type;
}

// checkDataLocator, for the locators of a player; the output mix is counted in `mix`.
uint32_t check_locator(const char* name, const void* locator, bool sink, std::shared_ptr<Object>* mix) {
  const uint32_t type = type_of(locator);
  uint32_t result = kSuccess;
  bool allowed = false;
  if (locator) {
    switch (type) {
      case kAddress: {
        const auto* a = static_cast<const AddressLocator*>(locator);
        if (a->length > 0 && !a->address) result = kParameterInvalid;
        allowed = !sink;
        break;
      }
      case kBufferQueue:
      case kAndroidSimpleBufferQueue:
      case kAndroidBufferQueue: {
        const uint32_t buffers = static_cast<const QueueLocator*>(locator)->buffers;
        if (buffers < 1 || buffers > 255) {
          log_error("%s: numBuffers=%u", name, buffers);
          result = kParameterInvalid;
        }
        allowed = !sink || type != kAndroidBufferQueue;
        break;
      }
      case kUri:
        if (!static_cast<const PointerLocator*>(locator)->pointer) {
          log_error("%s: invalid URI=NULL", name);
          result = kParameterInvalid;
        }
        allowed = !sink;
        break;
      case kAndroidFd: {
        int32_t fd;
        std::memcpy(&fd, static_cast<const uint8_t*>(locator) + 4, sizeof fd);
        if (fd < 0) result = kParameterInvalid;
        allowed = !sink;
        break;
      }
      case kOutputMix: {
        // AcquireStrongRef.
        const auto* self = static_cast<const Itf*>(static_cast<const PointerLocator*>(locator)->pointer);
        if (!self || self->object->cls.object_id != kOutputMixId) {
          result = kParameterInvalid;
        } else {
          Object& o = *self->object;
          std::lock_guard<std::mutex> guard(o.lock);
          if (o.state != ObjectState::kRealized) {
            result = kPreconditionsViolated;
          } else if (sink) {
            o.references++;
            *mix = o.shared_from_this();
          }
        }
        if (result != kSuccess) {
          log_error("%s: locatorType=SL_DATALOCATOR_OUTPUTMIX, but outputMix field %p does not refer to an "
                    "SL_OBJECTID_OUTPUTMIX or the output mix is not realized", name, static_cast<const void*>(self));
        }
        allowed = sink;
        break;
      }
      case kIoDevice:
      case kMidiBufferQueue:
        break;
      default:
        log_error("%s: locatorType=%u", name, type);
        result = kParameterInvalid;
        break;
    }
  }
  if (result == kSuccess && !allowed) {
    log_error("%s: data locator type 0x%x not allowed", name, type);
    result = kContentUnsupported;
  }
  return result;
}

uint32_t channels_in(uint32_t mask) {
  return uint32_t(__builtin_popcount(mask & (mask & audio::kIndexMask ? 0x7FFFFFFFu : 0x3FFFFu)));
}

// checkDataFormat for PCM; the mask is completed.
uint32_t check_pcm(const char* name, const void* data, bool sink, PcmFormat* out) {
  PcmFormat& f = *out;
  f = {};
  std::memcpy(&f, data, offsetof(PcmFormat, representation));
  const bool ex = f.type == kPcmEx;
  uint32_t result = kSuccess;
  if (ex) {
    f.representation = static_cast<const PcmFormat*>(data)->representation;
    if (f.representation < kSigned || f.representation > kFloat) {
      log_error("%s: unsupported representation: %u", name, f.representation);
      result = kParameterInvalid;
    }
  }
  if (f.channels == 0) result = kParameterInvalid;
  if (f.channels > 8) result = kContentUnsupported;
  if (result != kSuccess) {
    log_error("%s: numChannels=%u", name, f.channels);
    return result;
  }
  if (f.rate_mhz == 0 || f.rate_mhz < 8000000 || f.rate_mhz > 192000000) {
    log_error("%s: samplesPerSec=%u", name, f.rate_mhz);
    return f.rate_mhz == 0 ? kParameterInvalid : kContentUnsupported;
  }
  bool container = false;
  switch (f.container) {
    case 8:
      container = !ex || f.representation == kUnsigned;
      break;
    case 16:
    case 24:
      container = !ex || f.representation == kSigned;
      break;
    case 32:
      container = !ex || f.representation == kSigned || f.representation == kFloat;
      break;
    default:
      break;
  }
  if (!container || f.bits == 0 || f.bits > f.container) {
    log_error("%s: containerSize=%u, bitsPerSample=%u", name, f.container, f.bits);
    return kParameterInvalid;
  }
  if (f.mask == 0) {
    static constexpr uint32_t kOut[] = {0, 0x1, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x13F, 0x63F};  // sles_channel_out_mask_from_count
    f.mask = sink && f.channels > 2 ? audio::kIndexMask | ((1u << f.channels) - 1) : kOut[f.channels];
  }
  if (channels_in(f.mask) != f.channels) {
    log_error("%s: requested %u channels but mask (0x%x) has %u channel bits set", name, f.channels, f.mask, channels_in(f.mask));
    return kParameterInvalid;
  }
  if (f.endianness != kBigEndian && f.endianness != kLittleEndian) {
    log_error("%s: endianness=%u", name, f.endianness);
    return kParameterInvalid;
  }
  return kSuccess;
}

uint32_t check_format(const char* name, const void* format, bool sink, bool pcm_allowed, PcmFormat* pcm) {
  const uint32_t type = type_of(format);
  bool allowed = false;
  switch (type) {
    case kPcm:
    case kPcmEx:
      if (const uint32_t result = check_pcm(name, format, sink, pcm); result != kSuccess) return result;
      allowed = pcm_allowed;
      break;
    case kMime:
      allowed = !pcm_allowed;
      break;
    default:
      if (format) {
        log_error("%s: formatType=%u", name, type);
        return kParameterInvalid;
      }
      break;
  }
  if (allowed) return kSuccess;
  log_error("%s: data format %u not allowed", name, type);
  return kContentUnsupported;
}

bool is_queue(uint32_t locator) { return locator == kBufferQueue || locator == kAndroidSimpleBufferQueue; }

// android_audioPlayer_validateChannelMask; positions only, the count was checked.
bool valid_places(uint32_t mask, uint32_t channels) {
  if (mask & audio::kIndexMask) return true;
  const auto pair = [mask](uint32_t both) { return (mask & both) == 0 || (mask & both) == both; };
  if (mask & 0x3F8C0) return false;                      // the top, the left and the right of the centre
  return (channels == 1 || (mask & 0x3) == 0x3) && pair(0x600) && pair(0x30);
}

// android_audioPlayer_checkSourceSink for a queue of PCM.
uint32_t check_queue_source(const PcmFormat& f) {
  if (!valid_places(f.mask, f.channels)) {
    log_error("Cannot create audio player: unsupported PCM data source with %u channels", f.channels);
    return kContentUnsupported;
  }
  if (f.endianness != kLittleEndian) {
    log_error("Cannot create audio player: unsupported byte order %u", f.endianness);
    return kContentUnsupported;
  }
  if (f.container != f.bits) {
    log_error("Cannot create audio player: unsupported container size %u bits for sample depth %u bits", f.container, f.bits);
    return kContentUnsupported;
  }
  return kSuccess;
}

uint32_t check_source_and_sink(Player& p, const DataSource* source, const DataSource* sink, uint32_t required) {
  if (!source) {
    log_error("%s: data source cannot be NULL", "pAudioSrc");
    return kParameterInvalid;
  }
  uint32_t result = check_locator("pAudioSrc", source->locator, false, nullptr);
  if (result != kSuccess) return result;
  const uint32_t from = type_of(source->locator);
  const bool queue = is_queue(from);
  result = check_format("pAudioSrc", source->format, false, queue || from == kAddress, &p.format);
  if (result != kSuccess) return result;
  if (!sink) {
    log_error("%s: data sink cannot be NULL", "pAudioSnk");
    return kParameterInvalid;
  }
  result = check_locator("pAudioSnk", sink->locator, true, &p.output_mix);
  if (result != kSuccess) return result;
  const uint32_t to = type_of(sink->locator);
  if (is_queue(to)) {
    PcmFormat decoded;
    result = check_format("pAudioSnk", sink->format, true, true, &decoded);
    if (result != kSuccess) return result;
  }

  // checkSourceSinkVsInterfacesCompatibility
  const auto requires_itf = [&](int number) {
    uint32_t index = 0;
    return find_slot(kAudioPlayerClass, number, &index) && (required >> index & 1);
  };
  if (queue || from == kAndroidBufferQueue) {
    if (requires_itf(k_SEEK)) {
      log_error("can't require SL_IID_SEEK with a buffer queue data source");
      return kFeatureUnsupported;
    }
    if (queue && requires_itf(k_MUTESOLO) && p.format.type == kPcm && p.format.channels == 1) {
      log_error("can't require SL_IID_MUTESOLO with a mono buffer queue data source");
      return kFeatureUnsupported;
    }
  } else if (!is_queue(to) && requires_itf(k_BUFFERQUEUE)) {
    log_error("can't require SL_IID_BUFFERQUEUE or SL_IID_ANDROIDSIMPLEBUFFERQUEUE with a non-buffer queue data source");
    return kFeatureUnsupported;
  }

  if (from == kAddress || (queue && to != kOutputMix)) {
    log_error("Source data locator 0x%x not supported with sink 0x%x", from, to);
    return kParameterInvalid;
  }
  if (!queue) {
    log_error("[AnyAndroid] CreateAudioPlayer: data locator 0x%x is not implemented", from);
    return kFeatureUnsupported;
  }
  p.queue_size = static_cast<const QueueLocator*>(source->locator)->buffers;
  return check_queue_source(p.format);
}

}  // namespace

const Class kAudioPlayerClass = {"AudioPlayer", kAudioPlayerId, kPlayerInterfaces};

uint32_t AA_SYSV create_audio_player(const Itf* self, const Itf** out, const DataSource* source, const DataSource* sink,
                                     uint32_t count, const InterfaceId* const* ids, const uint32_t* required) {
  if (!out) return kParameterInvalid;
  *out = nullptr;
  uint32_t exposed = 0, needed = 0;
  uint32_t result = check_interfaces(kAudioPlayerClass, count, ids, required, &exposed, &needed);
  if (result != kSuccess) return result;
  auto engine = std::static_pointer_cast<Engine>(self->object->shared_from_this());
  auto p = std::make_shared<Player>(kAudioPlayerClass, exposed, std::move(engine));
  if (!publish(p)) return kMemoryFailure;
  result = check_source_and_sink(*p, source, sink, needed);
  if (result != kSuccess) {
    p->on_destroy();
    unpublish(*p);
    return result;
  }
  *out = &p->itfs[0];
  return kSuccess;
}

}  // namespace aa::bridge::sles
