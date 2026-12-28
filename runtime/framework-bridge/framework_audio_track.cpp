// android.media.AudioTrack natives (android_media_AudioTrack.cpp of android-17.0.0_r1) on the
// output of audio_flinger.h.
//
// native_setup makes an AudioFlinger track for the attributes, rate, channels, format and size
// the Java side computed (MODE_STREAM: a ring buffer; MODE_STATIC: the shared buffer), gives it a
// session (AudioSystem::newAudioUniqueId: a new one for AUDIO_SESSION_ALLOCATE) and the stream
// type of its attributes, whose volume it follows. Writes follow
// writeToTrack: a stream track takes what fits, a blocking write waits (GIL released) for the
// mixer to make room; a static track copies into its buffer from the start. Marker and periodic
// position events come back as AudioTrackJniStorage's callback does: from a native thread allowed
// to call Java (threadCanCallJava), AudioTrack.postEventFromNative(NATIVE_EVENT_MARKER or
// NATIVE_EVENT_NEW_POS, position).
//
// Limits: PCM only (8, 16, 32-bit and float), mono or stereo; no offload, no direct output,
// no volume shapers, no routing; the playback rate changes the resampling, not the speed of time.
//
// Handle table: 0x113E (one entry per track, in AudioTrack.mNativeTrackInJavaObj).
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/audio_capture.h"
#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/audio_input.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/native_memory.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

// AudioTrack.java's status codes and setup errors, and the events it handles.
constexpr int32_t kSuccess = 0, kError = -1, kBadValue = -2, kInvalidOperation = -3, kWouldBlock = -7;
constexpr int32_t kSetupInvalidChannelMask = -17, kSetupInvalidFormat = -18, kSetupNativeInitFailed = -20;
constexpr int32_t kEventMarker = 3, kEventNewPosition = 4;
constexpr int32_t kModeStatic = 0, kModeStream = 1;

struct TrackEntry {
  std::shared_ptr<audio::Track> track;
  rt::GlobalRef weak_this;  // the WeakReference given to native_setup
  int32_t session = 0;
};

HandleTable<TrackEntry>& tracks() {
  static auto* t = new HandleTable<TrackEntry>(0x113E);  // never destroyed
  return *t;
}

using audio::kUseClient;
using audio::kUseSession;
using audio::new_unique_id;

int32_t new_session() { return new_unique_id(kUseSession); }

int64_t long_field(Runtime& rt, Handle thiz, const char* name) {
  rt::Object& o = rt.nonnull(thiz, "AudioTrack");
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

void set_long_field(Runtime& rt, Handle thiz, const char* name, int64_t v) {
  rt::Object& o = rt.nonnull(thiz, "AudioTrack");
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
}

int32_t int_field(Runtime& rt, Handle obj, const char* name) {
  rt::Object& o = rt.nonnull(obj, name);
  rt::Field* f = find_field(o.klass, name, "I");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return int32_t(o.fields.at(f->slot));
}

void set_int_field(Runtime& rt, Handle obj, const char* name, int32_t v) {
  rt::Object& o = rt.nonnull(obj, name);
  rt::Field* f = find_field(o.klass, name, "I");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  o.fields.at(f->slot) = uint32_t(v);
}

// getAudioTrack: the track, or the IllegalStateException of the native for a released one.
std::shared_ptr<TrackEntry> entry_or_null(Runtime& rt, Handle thiz) {
  return tracks().get(long_field(rt, thiz, "mNativeTrackInJavaObj"));
}

std::shared_ptr<TrackEntry> entry(Runtime& rt, Handle thiz, const char* what) {
  auto e = entry_or_null(rt, thiz);
  if (!e) {
    std::string msg = std::string("Unable to retrieve AudioTrack pointer for ") + what;
    rt.throw_new("Ljava/lang/IllegalStateException;", msg.c_str());
  }
  return e;
}

// AudioFormat ENCODING_* to audio_format_t (audioFormatToNative); nullopt for the others.
std::optional<audio::Format> native_format(int32_t encoding) {
  switch (encoding) {
    case 1:  // ENCODING_DEFAULT
    case 2:  // ENCODING_PCM_16BIT
      return audio::Format::kPcm16;
    case 3:
      return audio::Format::kPcm8;
    case 4:
      return audio::Format::kFloat;
    case 22:
      return audio::Format::kPcm32;
    default:
      return std::nullopt;
  }
}

// --- The audio policy: which stream, which volume group -----------------------------------------
//
// The image has no /vendor, so no audio_policy_engine_configuration.xml: the engine falls back on
// EngineDefaultConfig.h (gOrderedStrategies, gOrderedSystemStrategies) and the volumes on
// audio_policy_volumes.xml, a group for each stream. BLUETOOTH_SCO is filtered out of both
// (audio_stream_bt_sco_cleanup, enabled in the image: EngineBase::loadAudioPolicyEngineConfig).

constexpr const char* kReservedTag = "reserved_internal_strategy";  // AUDIO_TAG_APM_RESERVED_INTERNAL
constexpr int32_t kFlagsForStrategy = 0xD;                          // AUDIO_FLAGS_AFFECT_STRATEGY_SELECTION
constexpr int32_t kStreamMusic = 3, kStreamSco = 6;
constexpr int32_t kSourceInvalid = -1;  // AUDIO_SOURCE_INVALID

struct PolicyAttributes {
  int32_t strategy;  // AudioProductStrategyType: the table is in their order, as ProductStrategyMap
  int32_t stream;
  int32_t usage, content, flags;
  const char* tags;
};

constexpr PolicyAttributes kPolicy[] = {
    {0, 3, 1, 0, 0, ""},                // MEDIA, MUSIC: USAGE_MEDIA
    {0, 3, 14, 0, 0, ""},               // USAGE_GAME
    {0, 3, 12, 0, 0, ""},               // USAGE_ASSISTANCE_NAVIGATION_GUIDANCE
    {0, 3, 0, 0, 0, ""},                // the default attributes: what nothing else takes
    {0, 1, 13, 0, 0, ""},               // SYSTEM: USAGE_ASSISTANCE_SONIFICATION
    {1, 0, 2, 0, 0, ""},                // PHONE, VOICE_CALL: USAGE_VOICE_COMMUNICATION
    {2, 2, 6, 0, 0, ""},                // SONIFICATION, RING: USAGE_NOTIFICATION_RINGTONE
    {2, 4, 4, 0, 0, ""},                // ALARM: USAGE_ALARM
    {3, 5, 5, 0, 0, ""},                // SONIFICATION_RESPECTFUL, NOTIFICATION: USAGE_NOTIFICATION
    {3, 5, 10, 0, 0, ""},               // USAGE_NOTIFICATION_EVENT
    {4, 8, 3, 0, 0, ""},                // DTMF: USAGE_VOICE_COMMUNICATION_SIGNALLING
    {5, 7, 0, 0, 0x1, ""},              // ENFORCED_AUDIBLE: FLAG_AUDIBILITY_ENFORCED
    {6, 9, 0, 0, 0x8, ""},              // TRANSMITTED_THROUGH_SPEAKER, TTS: FLAG_BEACON
    {6, 9, 0, 1997, 0, ""},             // CONTENT_TYPE_ULTRASOUND
    {6, 9, 1004, 0, 0, ""},             // USAGE_SPEAKER_CLEANUP
    // The tag also has the usages 1005 and 1006 (the sounds of vibrations) here; the framework.jar of the image
    // was built without them (FLAG_VIBRATION_SOUND_USAGE) and AudioAttributes would refuse them.
    {7, 10, 11, 0, 0, ""},              // ACCESSIBILITY: USAGE_ASSISTANCE_ACCESSIBILITY
    {8, 12, 15, 0, 0, kReservedTag},    // REROUTING: USAGE_VIRTUAL_SOURCE
    {9, 14, 17, 0, 0, ""},              // CALL_ASSISTANT: USAGE_CALL_ASSISTANT
    {10, 13, 0, 0, 0, kReservedTag},    // PATCH
    {11, 11, 16, 0, 0, ""},             // ASSISTANT: USAGE_ASSISTANT
};

constexpr const char* kStrategyNames[] = {
    "STRATEGY_MEDIA", "STRATEGY_PHONE", "STRATEGY_SONIFICATION", "STRATEGY_SONIFICATION_RESPECTFUL",
    "STRATEGY_DTMF", "STRATEGY_ENFORCED_AUDIBLE", "STRATEGY_TRANSMITTED_THROUGH_SPEAKER",
    "STRATEGY_ACCESSIBILITY", "STRATEGY_REROUTING", "STRATEGY_CALL_ASSISTANT", "STRATEGY_PATCH",
    "STRATEGY_ASSISTANT"};

// The volume groups, whose ids (from 1) follow the order of their names.
struct PolicyGroup {
  const char* name;
  int32_t stream;
};

constexpr PolicyGroup kGroups[] = {
    {"AUDIO_STREAM_ACCESSIBILITY", 10}, {"AUDIO_STREAM_ALARM", 4},        {"AUDIO_STREAM_ASSISTANT", 11},
    {"AUDIO_STREAM_DTMF", 8},           {"AUDIO_STREAM_ENFORCED_AUDIBLE", 7}, {"AUDIO_STREAM_MUSIC", 3},
    {"AUDIO_STREAM_NOTIFICATION", 5},   {"AUDIO_STREAM_PATCH", 13},       {"AUDIO_STREAM_REROUTING", 12},
    {"AUDIO_STREAM_RING", 2},           {"AUDIO_STREAM_SYSTEM", 1},       {"AUDIO_STREAM_TTS", 9},
    {"AUDIO_STREAM_VOICE_CALL", 0},     {"AUDIO_STREAM_CALL_ASSISTANT", 14}};

// -1 for what is no group.
int32_t stream_of_group(int32_t group) {
  return group >= 1 && group <= int32_t(std::size(kGroups)) ? kGroups[group - 1].stream : -1;
}

int32_t group_of_stream(int32_t stream) {
  for (size_t i = 0; i < std::size(kGroups); i++) {
    if (kGroups[i].stream == stream) return int32_t(i) + 1;
  }
  return -1;
}

// getVolumeGroupForStreamType: a stream without strategy falls back on the default group.
int32_t policy_stream(int32_t stream) { return stream == kStreamSco ? kStreamMusic : stream; }

// ProductStrategyMap::getVolumeGroupAttributesForAttributes, attributesMatchesScore.
int32_t stream_for(int32_t usage, int32_t content, int32_t flags, const std::string& tags) {
  // AudioAttributes.Builder turns these deprecated usages into USAGE_NOTIFICATION; objects that come by
  // another way (a Parcel of an older version) keep their number.
  if (usage >= 7 && usage <= 9) usage = 5;
  flags &= kFlagsForStrategy;
  int32_t best = -1, stream = kStreamMusic;
  for (const PolicyAttributes& p : kPolicy) {
    if (p.usage == usage && p.content == content && p.flags == flags && tags == p.tags) return p.stream;
    int32_t score = 0;
    if (p.usage != 0) {
      if (p.usage != usage) continue;
      score |= 2;  // MATCH_ON_USAGE_SCORE
    }
    if (p.content != 0) {
      if (p.content != content) continue;
      score |= 1;  // MATCH_ON_CONTENT_TYPE_SCORE
    }
    if (p.tags[0] != '\0') {
      if (tags != p.tags) continue;
      score |= 8;  // MATCH_ON_TAGS_SCORE
    }
    if (p.flags != 0) {
      if ((flags & p.flags) != p.flags) continue;
      score |= 4;  // MATCH_ON_FLAGS_SCORE
    }
    if (score > best) {
      best = score;
      stream = p.stream;
    }
  }
  return stream;
}

// The stream of a Java AudioAttributes (nativeFromJava, then getStreamTypeForAttributes).
int32_t stream_for_attributes(Runtime& rt, Handle attributes) {
  rt::Object& o = rt.nonnull(attributes, "AudioAttributes");
  rt::Field* f = find_field(o.klass, "mFormattedTags", "Ljava/lang/String;");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", "mFormattedTags");
  const Handle tags = o.fields.at(f->slot);
  return stream_for(int_field(rt, attributes, "mUsage"), int_field(rt, attributes, "mContentType"),
                    int_field(rt, attributes, "mFlags"), tags != kNull ? rt.string_utf8(tags) : std::string());
}

void set_element(Runtime& rt, Handle array, size_t index, Handle value) {
  std::memcpy(rt.array(array, "Object[]").data.data() + index * sizeof(Handle), &value, sizeof(Handle));
}

// nativeAudioAttributesToJavaAudioAttributesBuilder.
void fill_builder(Runtime& rt, Handle builder, const PolicyAttributes& p, int32_t source) {
  const char* self = "Landroid/media/AudioAttributes$Builder;";
  const std::string by_int = std::string("(I)") + self;
  const bool system = rt.call_static("Landroid/media/AudioAttributes;", "isSystemUsage", "(I)Z", {uint32_t(p.usage)}) != 0;
  rt.call_virtual(builder, system ? "setSystemUsage" : "setUsage", by_int.c_str(), {uint32_t(p.usage)});
  rt.call_virtual(builder, "setInternalCapturePreset", by_int.c_str(), {uint32_t(source)});
  rt.call_virtual(builder, "setInternalContentType", by_int.c_str(), {uint32_t(p.content)});
  rt.call_virtual(builder, "replaceFlags", by_int.c_str(), {uint32_t(p.flags)});
  rt::GlobalRef tags(rt, rt.new_string_utf8(p.tags));
  rt.call_virtual(builder, "addTag", (std::string("(Ljava/lang/String;)") + self).c_str(), {tags.get()});
}

// An AudioAttributes[] of the entries of the policy that `takes`.
template <typename Takes>
Handle attributes_array(Runtime& rt, Takes takes) {
  std::vector<const PolicyAttributes*> taken;
  for (const PolicyAttributes& p : kPolicy) {
    if (takes(p)) taken.push_back(&p);
  }
  rt::GlobalRef array(rt, rt.new_array("[Landroid/media/AudioAttributes;", int32_t(taken.size())));
  for (size_t i = 0; i < taken.size(); i++) {
    rt::GlobalRef builder(rt, construct(rt, "Landroid/media/AudioAttributes$Builder;", "()V", {}));
    fill_builder(rt, builder.get(), *taken[i], kSourceInvalid);
    const Handle built = Handle(rt.call_virtual(builder.get(), "build", "()Landroid/media/AudioAttributes;", {}));
    set_element(rt, array.get(), i, built);
  }
  return array.get();
}

// AudioProductStrategy.native_list_audio_product_strategies: convertAudioProductStrategiesFromNative.
void list_strategies(Runtime& rt, Handle list) {
  for (int32_t id = 0; id < int32_t(std::size(kStrategyNames)); id++) {
    std::vector<int32_t> streams;
    for (const PolicyAttributes& p : kPolicy) {
      if (p.strategy == id && (streams.empty() || streams.back() != p.stream)) streams.push_back(p.stream);
    }
    rt::GlobalRef groups(rt, rt.new_array("[Landroid/media/audiopolicy/AudioProductStrategy$AudioAttributesGroup;",
                                          int32_t(streams.size())));
    for (size_t i = 0; i < streams.size(); i++) {
      rt::GlobalRef attributes(rt, attributes_array(rt, [&](const PolicyAttributes& p) {
        return p.strategy == id && p.stream == streams[i];
      }));
      set_element(rt, groups.get(), i,
                  construct(rt, "Landroid/media/audiopolicy/AudioProductStrategy$AudioAttributesGroup;",
                            "(III[Landroid/media/AudioAttributes;)V",
                            {uint32_t(group_of_stream(streams[i])), uint32_t(streams[i]), uint32_t(id), attributes.get()}));
    }
    rt::GlobalRef name(rt, rt.new_string_utf8(kStrategyNames[id]));
    rt::GlobalRef strategy(
        rt, construct(rt, "Landroid/media/audiopolicy/AudioProductStrategy;",
                      "(Ljava/lang/String;II[Landroid/media/audiopolicy/AudioProductStrategy$AudioAttributesGroup;)V",
                      {name.get(), uint32_t(id), 0u, groups.get()}));  // DEFAULT_ZONE_ID
    rt.call_virtual(list, "add", "(Ljava/lang/Object;)Z", {strategy.get()});
  }
}

// AudioVolumeGroup.native_list_audio_volume_groups: convertAudioVolumeGroupsFromNative.
void list_volume_groups(Runtime& rt, Handle list) {
  for (size_t i = 0; i < std::size(kGroups); i++) {
    const int32_t stream = kGroups[i].stream;
    rt::GlobalRef attributes(rt, attributes_array(rt, [&](const PolicyAttributes& p) { return p.stream == stream; }));
    rt::GlobalRef streams(rt, rt.new_array("[I", 1));
    std::memcpy(rt.array(streams.get(), "int[]").data.data(), &stream, 4);
    rt::GlobalRef name(rt, rt.new_string_utf8(kGroups[i].name));
    rt::GlobalRef group(rt, construct(rt, "Landroid/media/audiopolicy/AudioVolumeGroup;",
                                      "(Ljava/lang/String;I[Landroid/media/AudioAttributes;[I)V",
                                      {name.get(), uint32_t(i + 1), attributes.get(), streams.get()}));
    rt.call_virtual(list, "add", "(Ljava/lang/Object;)Z", {group.get()});
  }
}

// The name of the memory of the volumes: one for all the processes of the device, whatever their package; another
// AnyAndroid, with a system_server of its own, has other volumes.
std::string volume_domain() {
  return "Local\\anyandroid-volume-" + std::to_string(device_process_id());
}

// check_AudioSystem_Command: kAudioStatusOk, kAudioStatusError.
uint64_t command(bool ok) { return rt::ret_int(ok ? 0 : 1); }

// AudioTrackJniStorage's callback thread: events of the mixer go to Java from a thread attached
// to the runtime.
struct Callbacks {
  std::mutex lock;
  std::condition_variable wake;
  std::deque<std::weak_ptr<TrackEntry>> pending;
  bool started = false;
  Runtime* rt = nullptr;
};

Callbacks& callbacks() {
  static auto* c = new Callbacks();
  return *c;
}

void callback_loop() {
  Callbacks& c = callbacks();
  while (true) {
    std::weak_ptr<TrackEntry> next;
    {
      std::unique_lock<std::mutex> guard(c.lock);
      c.wake.wait(guard, [&] { return !c.pending.empty(); });
      next = c.pending.front();
      c.pending.pop_front();
    }
    auto e = next.lock();
    if (!e) continue;
    auto events = e->track->take_events();
    if (events.empty()) continue;
    Runtime& rt = *c.rt;
    Runtime::Scope scope(rt, "AudioTrackThread");
    for (const auto& ev : events) {
      int32_t what;
      if (ev.kind == audio::TrackEvent::Kind::kMarker) {
        what = kEventMarker;
      } else if (ev.kind == audio::TrackEvent::Kind::kNewPosition) {
        what = kEventNewPosition;
      } else {
        continue;  // EVENT_BUFFER_END: not posted to Java
      }
      try {
        rt.call_static("Landroid/media/AudioTrack;", "postEventFromNative",
                       "(Ljava/lang/Object;IIILjava/lang/Object;)V",
                       {e->weak_this.get(), uint32_t(what), ev.position, 0u, kNull});
      } catch (const rt::JavaThrow&) {
        // JNI's callback: an exception of Java is cleared.
      }
    }
  }
}

void listen(Runtime& rt, const std::shared_ptr<TrackEntry>& e) {
  Callbacks& c = callbacks();
  {
    std::lock_guard<std::mutex> guard(c.lock);
    c.rt = &rt;
    if (!c.started) {
      c.started = true;
      std::thread(callback_loop).detach();
    }
  }
  std::weak_ptr<TrackEntry> weak = e;
  e->track->set_event_listener([weak] {
    Callbacks& cb = callbacks();
    {
      std::lock_guard<std::mutex> guard(cb.lock);
      cb.pending.push_back(weak);
    }
    cb.wake.notify_one();
  });
}

// writeToTrack: what fits; a blocking write waits for room while the track can drain.
int32_t write_bytes(Runtime& rt, const std::shared_ptr<TrackEntry>& e, const std::function<const uint8_t*()>& data,
                    size_t bytes, bool blocking) {
  audio::Track& t = *e->track;
  if (t.params().is_static) return int32_t(t.write(data(), bytes));
  size_t done = 0;
  size_t fs = t.frame_size();
  while (done + fs <= bytes) {
    done += t.write(data() + done, bytes - done);
    if (!blocking || done + fs > bytes) break;
    auto s = t.state();
    if (s != audio::Track::State::kPlaying && s != audio::Track::State::kStopping) {
      // Not draining: AudioTrack::write returns what it could write.
      if (t.free_frames() == 0) break;
      continue;
    }
    rt.park_current(false, 2'000'000);  // 2 ms, the GIL released
  }
  return int32_t(done);
}

template <typename Elem>
uint64_t write_array(Runtime& rt, NativeArgs& a, const char* what) {
  auto e = entry_or_null(rt, a.h(0));
  if (!e) {
    rt.throw_new("Ljava/lang/IllegalStateException;", "Unable to retrieve AudioTrack pointer for write()");
  }
  if (a.h(1) == kNull) return rt::ret_int(kBadValue);
  int32_t offset = a.i32(2), size = a.i32(3);
  bool blocking = a.z(5);
  Handle array = a.h(1);
  {
    rt::ArrayObject& arr = rt.array(array, what);
    if (offset < 0 || size < 0 || uint64_t(offset) + uint64_t(size) > arr.length) return rt::ret_int(kBadValue);
  }
  // The array is looked up again after each wait: the data stays with the array object.
  auto data = [&rt, array, offset, what]() -> const uint8_t* {
    return rt.array(array, what).data.data() + size_t(offset) * sizeof(Elem);
  };
  int32_t written = write_bytes(rt, e, data, size_t(size) * sizeof(Elem), blocking);
  return rt::ret_int(written / int32_t(sizeof(Elem)));
}

// AudioTrack::getMinFrameCount for the primary output: two output periods of source frames
// (afLatency 20 ms over periods of 10 ms), plus the resampler's two frames when rates differ.
int32_t min_frame_count(int32_t sample_rate) {
  uint64_t per_period = (uint64_t(audio::kPeriodFrames) * uint64_t(sample_rate) + audio::kOutputSampleRate - 1) /
                        audio::kOutputSampleRate;
  if (uint32_t(sample_rate) != audio::kOutputSampleRate) per_period += 2;
  return int32_t(2 * per_period);
}

// AudioSystem.DEVICE_OUT_SPEAKER, DEVICE_IN_BUILTIN_MIC.
constexpr int32_t kDeviceOutSpeaker = 0x2, kDeviceInMicrophone = int32_t(0x80000004);

// A device of the audio policy: 16-bit PCM at the rates and channels it takes, without gain, address nor encapsulation,
// and the configuration it runs with (convertAudioPortFromNative, android_media_AudioSystem.cpp).
struct DevicePort {
  int32_t id, type;
  const char* name;
  std::span<const int32_t> rates, masks;
  int32_t rate, mask;
};

// The host's output, as a phone's speaker: the stream of AudioFlinger.
DevicePort speaker_port() {
  static constexpr int32_t kRates[] = {int32_t(audio::kOutputSampleRate)}, kMasks[] = {0xC};  // CHANNEL_OUT_STEREO
  return {1, kDeviceOutSpeaker, "Speaker", kRates, kMasks, kRates[0], kMasks[0]};
}

// Its input (audio_capture.h), as the primary input of a phone: AudioFormat.CHANNEL_IN_MONO and CHANNEL_IN_STEREO.
DevicePort microphone_port() {
  static constexpr int32_t kRates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000}, kMasks[] = {16, 12};
  return {kMicrophonePort, kDeviceInMicrophone, "Built-In Mic", kRates, kMasks, 48000, kMasks[0]};
}

Handle device_port(Runtime& rt, const DevicePort& d) {
  constexpr int32_t kEncodingPcm16 = 2;
  auto ints = [&rt](std::span<const int32_t> values) {
    Handle h = rt.new_array("[I", int32_t(values.size()));
    if (!values.empty()) std::memcpy(rt.array(h, "int[]").data.data(), values.data(), values.size_bytes());
    return h;
  };
  rt::GlobalRef none(rt, ints({})), rates(rt, ints(d.rates)), positions(rt, ints(d.masks));
  rt::GlobalRef masks(rt, construct(rt, "Landroid/media/AudioFormat$ChannelMasksArray;", "([I[I)V",
                                    {positions.get(), none.get()}));
  rt::GlobalRef profile(rt, construct(rt, "Landroid/media/AudioProfile;",
                                      "(I[ILandroid/media/AudioFormat$ChannelMasksArray;I)V",
                                      {uint32_t(kEncodingPcm16), rates.get(), masks.get(), 0u}));
  rt::GlobalRef profiles(rt, construct(rt, "Ljava/util/ArrayList;", "()V", {}));
  rt.call_virtual(profiles.get(), "add", "(Ljava/lang/Object;)Z", {profile.get()});
  rt::GlobalRef descriptors(rt, construct(rt, "Ljava/util/ArrayList;", "()V", {}));
  rt::GlobalRef gains(rt, rt.new_array("[Landroid/media/AudioGain;", 0));
  rt::GlobalRef handle(rt, construct(rt, "Landroid/media/AudioHandle;", "(I)V", {uint32_t(d.id)}));
  rt::GlobalRef name(rt, rt.new_string_utf8(d.name)), address(rt, rt.new_string_utf8(""));
  rt::GlobalRef port(
      rt, construct(rt, "Landroid/media/AudioDevicePort;",
                    "(Landroid/media/AudioHandle;Ljava/lang/String;Ljava/util/List;[Landroid/media/AudioGain;I"
                    "Ljava/lang/String;I[I[ILjava/util/List;)V",
                    {handle.get(), name.get(), profiles.get(), gains.get(), uint32_t(d.type), address.get(),
                     uint32_t(d.mask), none.get(), none.get(), descriptors.get()}));
  rt::GlobalRef mask(rt, construct(rt, "Landroid/media/AudioFormat$ChannelMasks;", "(II)V",
                                   {uint32_t(d.mask), 0u}));
  Handle config = construct(rt, "Landroid/media/AudioDevicePortConfig;",
                            "(Landroid/media/AudioDevicePort;ILandroid/media/AudioFormat$ChannelMasks;I"
                            "Landroid/media/AudioGainConfig;)V",
                            {port.get(), uint32_t(d.rate), mask.get(), uint32_t(kEncodingPcm16), kNull});
  rt::Object& o = rt.nonnull(port.get(), "AudioDevicePort");
  rt::Field* f = find_field(o.klass, "mActiveConfig", "Landroid/media/AudioPortConfig;");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", "mActiveConfig");
  o.fields.at(f->slot) = config;
  return port.get();
}

// What a recording is linked to (AudioRecordingConfiguration.getAudioDevice): the microphone.
Handle microphone_patch(Runtime& rt) {
  rt::GlobalRef port(rt, device_port(rt, microphone_port()));
  rt::GlobalRef handle(rt, construct(rt, "Landroid/media/AudioHandle;", "(I)V", {uint32_t(kMicrophonePatch)}));
  rt::GlobalRef sources(rt, rt.new_array("[Landroid/media/AudioPortConfig;", 1));
  rt::GlobalRef sinks(rt, rt.new_array("[Landroid/media/AudioPortConfig;", 0));
  const Handle config = Handle(rt.call_virtual(port.get(), "activeConfig", "()Landroid/media/AudioPortConfig;", {}));
  set_element(rt, sources.get(), 0, config);
  return construct(rt, "Landroid/media/AudioPatch;",
                   "(Landroid/media/AudioHandle;[Landroid/media/AudioPortConfig;[Landroid/media/AudioPortConfig;)V",
                   {handle.get(), sources.get(), sinks.get()});
}

// The ports never change here: always the same generation.
bool set_generation(Runtime& rt, Handle generation) {
  if (generation == kNull || rt.array(generation, "int[]").length != 1) return false;
  const int32_t one = 1;
  std::memcpy(rt.array(generation, "int[]").data.data(), &one, 4);
  return true;
}

}  // namespace

void register_framework_audio_track(rt::NativeRegistry& r) {
  // AudioSystem (android_media_AudioSystem.cpp): the limits of system/audio.h.
  const char* as = "Landroid/media/AudioSystem;";
  r.bind(as, "native_getMaxChannelCount", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(12); });
  r.bind(as, "native_getMaxSampleRate", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(192000); });
  r.bind(as, "native_getMinSampleRate", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(4000); });
  r.bind(as, "newAudioSessionId", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(new_session()); });
  r.bind(as, "newAudioPlayerId", "()I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(new_unique_id(kUseClient)); });
  r.bind(as, "newAudioRecorderId", "()I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(new_unique_id(kUseClient)); });

  // AudioManager.getDevices, registerAudioDeviceCallback: the speaker, and the microphone when the host has one.
  // The type asked for: 0 everything, 1 the devices, 2 the mixes (none).
  r.bind(as, "listAudioPorts", "(Ljava/util/ArrayList;[II)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull || !set_generation(rt, a.h(1))) return rt::ret_int(kBadValue);
    if (a.i32(2) == 0 || a.i32(2) == 1) {
      rt.call_virtual(a.h(0), "add", "(Ljava/lang/Object;)Z", {device_port(rt, speaker_port())});
      if (audio::microphone_present()) {
        rt.call_virtual(a.h(0), "add", "(Ljava/lang/Object;)Z", {device_port(rt, microphone_port())});
      }
    }
    return rt::ret_int(kSuccess);
  }, rt::ApiStatus::kPartial, "le haut-parleur et le micro ; pas de flux de mixage");
  r.bind(as, "listAudioPatches", "(Ljava/util/ArrayList;[I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull || !set_generation(rt, a.h(1))) return rt::ret_int(kBadValue);
    if (audio::microphone_present()) rt.call_virtual(a.h(0), "add", "(Ljava/lang/Object;)Z", {microphone_patch(rt)});
    return rt::ret_int(kSuccess);
  }, rt::ApiStatus::kPartial, "celle du micro seule, même quand rien n'enregistre");

  // What AudioManager asks the audio server directly (AudioPolicyManager and AudioFlinger with the speaker as the only
  // device): AudioManager.getProperty(PROPERTY_OUTPUT_SAMPLE_RATE, PROPERTY_OUTPUT_FRAMES_PER_BUFFER), isWiredHeadsetOn...
  r.bind(as, "getPrimaryOutputSamplingRate", "()I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(int32_t(audio::kOutputSampleRate)); });
  r.bind(as, "getPrimaryOutputFrameCount", "()I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(int32_t(audio::kPeriodFrames)); });
  // Two periods of the output, in milliseconds.
  r.bind(as, "getOutputLatency", "(I)I", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_int(int32_t(2 * audio::kPeriodFrames * 1000 / audio::kOutputSampleRate));
  });
  // AUDIO_POLICY_DEVICE_STATE_AVAILABLE for the speaker and the microphone, UNAVAILABLE for the others.
  r.bind(as, "getDeviceConnectionState", "(ILjava/lang/String;)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(a.i32(0) == kDeviceOutSpeaker || (a.i32(0) == kDeviceInMicrophone && audio::microphone_present()) ? 1 : 0);
  });
  // AudioManager.GET_DEVICES_OUTPUTS (2) and GET_DEVICES_INPUTS (1).
  r.bind(as, "getSupportedDeviceTypes", "(ILandroid/util/IntArray;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == kNull) return rt::ret_int(kBadValue);
    if (a.i32(0) & 2) rt.call_virtual(a.h(1), "add", "(I)V", {uint32_t(kDeviceOutSpeaker)});
    if ((a.i32(0) & 1) && audio::microphone_present()) {
      rt.call_virtual(a.h(1), "add", "(I)V", {uint32_t(kDeviceInMicrophone)});
    }
    return rt::ret_int(kSuccess);
  });
  // The output offers no parameter of its own, plays PCM only (no offload, no direct output, no hardware
  // synchronisation: AUDIO_HW_SYNC_INVALID), without haptic nor ultrasound channels.
  r.bind(as, "getParameters", "(Ljava/lang/String;)Ljava/lang/String;",
         [](Runtime& rt, NativeArgs&) -> uint64_t { return rt.new_string_utf8(""); });
  for (const auto& [name, signature] : {std::pair{"getDirectPlaybackSupport", "(Landroid/media/AudioFormat;Landroid/media/AudioAttributes;I)I"},
                                        std::pair{"native_get_offload_support", "(IILjava/lang/Object;I)I"},
                                        std::pair{"getAudioHwSyncForSession", "(I)I"},
                                        std::pair{"getDirectProfilesForAttributes", "(Landroid/media/AudioAttributes;ILjava/util/List;)I"},
                                        std::pair{"getSupportedMixerAttributes", "(ILjava/util/List;)I"},
                                        std::pair{"isHapticPlaybackSupported", "()Z"},
                                        std::pair{"isUltrasoundSupported", "()Z"},
                                        std::pair{"isStreamActiveRemotely", "(II)Z"}}) {
    r.bind(as, name, signature, [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(0); });
  }

  // ERROR_INVALID_OPERATION, a HAL that does not describe its microphones: AudioManager makes its answer from the devices.
  r.bind(as, "getMicrophones", "(Ljava/util/ArrayList;)I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(-3); });

  // AudioPortEventHandler: called back when the ports change; they never do.
  const char* events = "Landroid/media/AudioPortEventHandler;";
  r.bind(events, "native_setup", "(Ljava/lang/Object;)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(events, "native_finalize", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });

  // AudioSystem::getAttributesForStreamType: the first attributes of the stream; none for one without strategy.
  const char* strategies = "Landroid/media/audiopolicy/AudioProductStrategy;";
  r.bind(strategies, "native_get_audio_attributes_for_legacy_stream", "(ILandroid/media/AudioAttributes$Builder;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const int32_t stream = a.i32(0);
           if (a.h(1) == kNull || stream < 0 || stream >= audio::kStreams) return rt::ret_int(kBadValue);
           for (const PolicyAttributes& p : kPolicy) {
             if (p.stream != stream) continue;
             fill_builder(rt, a.h(1), p, kSourceInvalid);
             return rt::ret_int(kSuccess);
           }
           fill_builder(rt, a.h(1), {0, stream, 0, 0, 0, ""}, 0);
           return rt::ret_int(kSuccess);
         });
  r.bind(strategies, "native_get_legacy_stream_for_audio_attributes", "(Landroid/media/AudioAttributes;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           return rt::ret_int(a.h(0) == kNull ? -1 : stream_for_attributes(rt, a.h(0)));  // AUDIO_STREAM_DEFAULT
         });
  r.bind(strategies, "native_list_audio_product_strategies", "(Ljava/util/ArrayList;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) return rt::ret_int(kBadValue);
           list_strategies(rt, a.h(0));
           return rt::ret_int(kSuccess);
         });
  r.bind("Landroid/media/audiopolicy/AudioVolumeGroup;", "native_list_audio_volume_groups", "(Ljava/util/ArrayList;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) return rt::ret_int(kBadValue);
           list_volume_groups(rt, a.h(0));
           return rt::ret_int(kSuccess);
         });

  // The volumes (AudioPolicyManager), which the mixers of all the processes follow (audio_flinger.h).
  audio::set_volume_domain(volume_domain);
  r.bind(as, "initStreamVolume", "(III)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    // The error is only logged; a stream without group is left alone.
    if (a.i32(1) >= 0 && a.i32(2) >= 0 && a.i32(0) != kStreamSco) {
      audio::set_stream_min(a.i32(0), a.i32(1));
      audio::set_stream_max(a.i32(0), a.i32(2));
    }
    return command(true);
  });
  r.bind(as, "setStreamVolumeIndex", "(IIZI)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return command(audio::set_stream_index(policy_stream(a.i32(0)), a.i32(1), a.z(2), a.i32(3)));
  });
  r.bind(as, "getStreamVolumeIndex", "(II)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(audio::stream_index(policy_stream(a.i32(0)), a.i32(1)));
  });
  r.bind(as, "getStreamVolumeDB", "(III)F", [](Runtime&, NativeArgs& a) -> uint64_t {
    // The curve of the category of the device: there is a speaker only.
    return rt::ret_float(audio::stream_db(policy_stream(a.i32(0)), a.i32(1)));
  });
  r.bind(as, "setVolumeIndexForAttributes", "(Landroid/media/AudioAttributes;IZI)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) return rt::ret_int(kBadValue);
           return command(audio::set_stream_index(stream_for_attributes(rt, a.h(0)), a.i32(1), a.z(2), a.i32(3)));
         });
  r.bind(as, "getVolumeIndexForAttributes", "(Landroid/media/AudioAttributes;I)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) return rt::ret_int(kBadValue);
           return rt::ret_int(audio::stream_index(stream_for_attributes(rt, a.h(0)), a.i32(1)));
         });
  r.bind(as, "getMinVolumeIndexForAttributes", "(Landroid/media/AudioAttributes;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) return rt::ret_int(kBadValue);
           return rt::ret_int(audio::stream_min(stream_for_attributes(rt, a.h(0))));
         });
  r.bind(as, "getMaxVolumeIndexForAttributes", "(Landroid/media/AudioAttributes;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) return rt::ret_int(kBadValue);
           return rt::ret_int(audio::stream_max(stream_for_attributes(rt, a.h(0))));
         });
  // The groups: the group, the caller's uid, the index, muted, the device. An unknown group is BAD_VALUE.
  r.bind(as, "setVolumeIndexForGroup", "(IIIZI)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return command(audio::set_stream_index(stream_of_group(a.i32(0)), a.i32(2), a.z(3), a.i32(4)));
  });
  r.bind(as, "getVolumeIndexForGroup", "(II)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(audio::stream_index(stream_of_group(a.i32(0)), a.i32(1)));
  });
  r.bind(as, "getMinVolumeIndexForGroup", "(I)I",
         [](Runtime&, NativeArgs& a) -> uint64_t { return rt::ret_int(audio::stream_min(stream_of_group(a.i32(0)))); });
  r.bind(as, "getMaxVolumeIndexForGroup", "(I)I",
         [](Runtime&, NativeArgs& a) -> uint64_t { return rt::ret_int(audio::stream_max(stream_of_group(a.i32(0)))); });
  r.bind(as, "setMinVolumeIndexForGroup", "(II)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return command(audio::set_stream_min(stream_of_group(a.i32(0)), a.i32(1)));
  });
  r.bind(as, "setMaxVolumeIndexForGroup", "(II)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return command(audio::set_stream_max(stream_of_group(a.i32(0)), a.i32(1)));
  });
  r.bind(as, "isStreamActive", "(II)Z", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(audio::stream_active(policy_stream(a.i32(0)), a.i32(1)));
  });
  // The state (audio_mode_t) and the uid of its owner.
  r.bind(as, "setPhoneState", "(II)I",
         [](Runtime&, NativeArgs& a) -> uint64_t { return command(audio::set_phone_state(a.i32(0))); });
  r.bind(as, "setMasterMute", "(Z)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    audio::set_master_mute(a.z(0));
    return command(true);
  });
  r.bind(as, "getMasterMute", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(audio::master_mute()); });
  r.bind(as, "setMasterVolume", "(F)I",
         [](Runtime&, NativeArgs& a) -> uint64_t { return command(audio::set_master_volume(a.f32(0))); });
  r.bind(as, "getMasterVolume", "()F",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_float(audio::master_volume()); });
  // For the probe of the volumes: what this process has mixed.
  r.bind("Laa/host/VolumeProbe;", "takeMixPeak", "()I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(audio::take_mix_peak()); });

  const char* at = "Landroid/media/AudioTrack;";
  r.bind(at, "native_setup",
         "(Ljava/lang/Object;Ljava/lang/Object;[ILjava/lang/Object;III[ILandroid/os/Parcel;JZILjava/lang/Object;"
         "Ljava/lang/String;Ljava/lang/String;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           Handle thiz = a.h(0), weak = a.h(1), attributes = a.h(2), rates = a.h(3), masks = a.h(4);
           int32_t encoding = a.i32(5), size = a.i32(6), mode = a.i32(7);
           Handle session = a.h(8);
           if (session == kNull || attributes == kNull || rates == kNull) return rt::ret_int(kError);
           int32_t rate;
           std::memcpy(&rate, rt.array(rates, "int[]").data.data(), 4);
           int32_t channels = masks != kNull ? int_field(rt, masks, "mChannelCount") : 0;
           if (channels < 1 || channels > 2) return rt::ret_int(kSetupInvalidChannelMask);
           auto format = native_format(encoding);
           if (!format) return rt::ret_int(kSetupInvalidFormat);
           if (mode != kModeStatic && mode != kModeStream) return rt::ret_int(kSetupNativeInitFailed);
           audio::TrackParams p;
           p.sample_rate = uint32_t(rate > 0 ? rate : int32_t(audio::kOutputSampleRate));
           p.channels = uint32_t(channels);
           p.format = *format;
           p.frame_count = size_t(std::max(size, 0)) / (p.channels * audio::bytes_per_sample(p.format));
           p.is_static = mode == kModeStatic;
           p.stream = stream_for_attributes(rt, attributes);
           if (p.frame_count == 0) return rt::ret_int(kSetupNativeInitFailed);
           auto e = std::make_shared<TrackEntry>();
           e->track = audio::create_track(p);
           e->weak_this = rt::GlobalRef(rt, weak);
           rt::ArrayObject& s = rt.array(session, "int[]");
           int32_t requested;
           std::memcpy(&requested, s.data.data(), 4);
           e->session = requested > 0 ? requested : new_session();
           std::memcpy(s.data.data(), &e->session, 4);
           int32_t actual = int32_t(p.sample_rate);
           std::memcpy(rt.array(rates, "int[]").data.data(), &actual, 4);
           listen(rt, e);
           set_long_field(rt, thiz, "mNativeTrackInJavaObj", tracks().add(e));
           set_int_field(rt, thiz, "mStreamType", p.stream);
           return rt::ret_int(kSuccess);
         });
  auto release = [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t h = long_field(rt, a.h(0), "mNativeTrackInJavaObj");
    if (auto e = tracks().get(h)) audio::release_track(e->track);
    if (h != 0) tracks().remove(h);
    set_long_field(rt, a.h(0), "mNativeTrackInJavaObj", 0);
    return 0;
  };
  r.bind(at, "native_release", "()V", release);
  r.bind(at, "native_finalize", "()V", release);
  r.bind(at, "native_start", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "start()")->track->start();
    return 0;
  });
  r.bind(at, "native_stop", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "stop()")->track->stop();
    return 0;
  });
  r.bind(at, "native_pause", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "pause()")->track->pause();
    return 0;
  });
  r.bind(at, "native_flush", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (auto e = entry_or_null(rt, a.h(0))) e->track->flush();
    return 0;
  });
  r.bind(at, "native_write_byte", "([BIIIZ)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return write_array<int8_t>(rt, a, "byte[]"); });
  r.bind(at, "native_write_short", "([SIIIZ)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return write_array<int16_t>(rt, a, "short[]"); });
  r.bind(at, "native_write_float", "([FIIIZ)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return write_array<float>(rt, a, "float[]"); });
  // A direct ByteBuffer: its emulated native memory, from `position`.
  r.bind(at, "native_write_native_bytes", "(Ljava/nio/ByteBuffer;IIIZ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry(rt, a.h(0), "write()");
    rt::Object& buffer = rt.nonnull(a.h(1), "buffer");
    rt::Field* address = find_field(buffer.klass, "address", "J");
    int64_t at_addr = address && !address->is_static()
                          ? int64_t(uint64_t(buffer.fields.at(address->slot)) |
                                    (uint64_t(buffer.fields.at(address->slot + 1)) << 32))
                          : 0;
    int32_t position = a.i32(2), size = a.i32(3);
    if (!is_native_address(at_addr) || position < 0 || size < 0) return rt::ret_int(kBadValue);
    auto data = [&rt, at_addr, position, size]() -> const uint8_t* {
      return native_span(rt, at_addr + position, uint64_t(size)).data();
    };
    return rt::ret_int(write_bytes(rt, e, data, size_t(size), a.z(5)));
  });
  r.bind(at, "native_setVolume", "(FF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "setVolume()")->track->set_volume(a.f32(1), a.f32(2));
    return 0;
  });
  r.bind(at, "native_get_buffer_capacity_frames", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getBufferCapacityInFrames()")->track->params().frame_count));
  });
  r.bind(at, "native_get_buffer_size_frames", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getBufferSizeInFrames()")->track->params().frame_count));
  });
  // AudioTrack::setBufferSizeInFrames: the whole buffer stays in use here; its size is answered.
  r.bind(at, "native_set_buffer_size_frames", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry(rt, a.h(0), "setBufferSizeInFrames()");
    if (e->track->params().is_static) return rt::ret_int(kInvalidOperation);
    return rt::ret_int(int32_t(e->track->params().frame_count));
  });
  r.bind(at, "native_get_marker_pos", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getMarkerPosition()")->track->marker()));
  });
  r.bind(at, "native_set_marker_pos", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "setMarkerPosition()")->track->set_marker(uint32_t(a.i32(1)));
    return rt::ret_int(kSuccess);
  });
  r.bind(at, "native_get_pos_update_period", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getPositionUpdatePeriod()")->track->update_period()));
  });
  r.bind(at, "native_set_pos_update_period", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "setPositionUpdatePeriod()")->track->set_update_period(uint32_t(a.i32(1)));
    return rt::ret_int(kSuccess);
  });
  r.bind(at, "native_get_position", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getPosition()")->track->position()));
  });
  r.bind(at, "native_set_position", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bool ok = entry(rt, a.h(0), "setPosition()")->track->set_position(uint32_t(a.i32(1)));
    return rt::ret_int(ok ? kSuccess : kInvalidOperation);
  });
  r.bind(at, "native_set_loop", "(III)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bool ok = entry(rt, a.h(0), "setLoop()")->track->set_loop(uint32_t(a.i32(1)), uint32_t(a.i32(2)), a.i32(3));
    return rt::ret_int(ok ? kSuccess : kInvalidOperation);
  });
  r.bind(at, "native_reload_static", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    bool ok = entry(rt, a.h(0), "reloadStaticData()")->track->reload_static();
    return rt::ret_int(ok ? kSuccess : kInvalidOperation);
  });
  // AudioTrack::latency: the output's (20 ms) plus the buffer's duration.
  r.bind(at, "native_get_latency", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto& p = entry(rt, a.h(0), "latency()")->track->params();
    return rt::ret_int(int32_t(20 + (1000 * p.frame_count) / p.sample_rate));
  });
  r.bind(at, "native_get_underrun_count", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getUnderrunCount()")->track->underruns()));
  });
  r.bind(at, "native_get_flags", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "getFlags()");
    return rt::ret_int(0);  // AUDIO_OUTPUT_FLAG_NONE
  });
  r.bind(at, "native_get_written_frames_count", "()J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(int64_t(entry(rt, a.h(0), "getWrittenFramesCount()")->track->written_frames()));
  });
  // AudioTrack::getTimestamp: the head and when it was there; WOULD_BLOCK before frames played.
  r.bind(at, "native_get_timestamp", "([J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry(rt, a.h(0), "getTimestamp()");
    if (a.h(1) == kNull) return rt::ret_int(kBadValue);
    uint32_t pos = e->track->position();
    if (pos == 0) return rt::ret_int(kWouldBlock);
    int64_t values[2] = {int64_t(pos), clock::monotonic_nanos()};
    rt::ArrayObject& arr = rt.array(a.h(1), "long[]");
    if (arr.length < 2) return rt::ret_int(kBadValue);
    std::memcpy(arr.data.data(), values, sizeof values);
    return rt::ret_int(kSuccess);
  });
  r.bind(at, "native_get_playback_rate", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getPlaybackRate()")->track->params().sample_rate));
  });
  r.bind(at, "native_set_playback_rate", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "setSampleRate()");
    return rt::ret_int(kInvalidOperation);
  });
  r.bind(at, "native_get_min_buff_size", "(III)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t rate = a.i32(0), channels = a.i32(1);
    auto format = native_format(a.i32(2));
    if (rate <= 0 || channels <= 0 || !format) return rt::ret_int(kError);
    return rt::ret_int(min_frame_count(rate) * channels * int32_t(audio::bytes_per_sample(*format)));
  });
  r.bind(at, "native_get_output_sample_rate", "(I)I", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_int(int32_t(audio::kOutputSampleRate));
  });
  r.bind(at, "native_getPortId", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(0); });
  r.bind(at, "native_setPlayerIId", "(I)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(at, "native_setLogSessionId", "(Ljava/lang/String;)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(at, "native_attachAuxEffect", "(I)I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(kSuccess); });
  r.bind(at, "native_setAuxEffectSendLevel", "(F)I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(kSuccess); });
  r.bind(at, "native_enableDeviceCallback", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(at, "native_disableDeviceCallback", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(at, "native_setOutputDevice", "(I)Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_bool(true); });
  r.bind(at, "native_getRoutedDeviceIds", "()[I", [](Runtime& rt, NativeArgs&) -> uint64_t {
    return rt::ret_obj(rt.new_array("[I", 0));
  });
  r.bind(at, "native_getStartThresholdInFrames", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getStartThresholdInFrames()")->track->params().frame_count));
  });
}

}  // namespace aa::bridge
