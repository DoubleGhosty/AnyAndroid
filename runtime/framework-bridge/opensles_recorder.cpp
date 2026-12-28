// The audio recorder of libOpenSLES (SL_OBJECTID_AUDIORECORDER), from the default audio input to a buffer queue of PCM,
// after frameworks/wilhelm at android-17.0.0_r1 (android/AudioRecorder_to_android.cpp, itf/IRecord.cpp,
// itf/IBufferQueue.cpp, itf/IAndroidConfiguration.cpp). It records with opensles_record.h, whose thread fills the queue's
// buffers and calls its callback as soon as one is full; what comes while the queue is empty waits in the recording.
//
// As in wilhelm: pausing is stopping, an event mask or a marker counts for the recording only when it is set after
// Realize, and SL_RECORDEVENT_HEADATLIMIT, _HEADMOVING and _BUFFER_FULL never come.
//
// Not done: the effects (echo, gain, noise), which this device does not have, and AcquireJavaProxy.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/opensles_data.h"
#include "framework-bridge/opensles_objects.h"
#include "framework-bridge/opensles_record.h"

namespace aa::bridge::sles {

namespace {

constexpr uint32_t kStopped = 1, kRecording = 3;  // SL_RECORDSTATE_*; 2 is PAUSED
constexpr uint32_t kHeadAtMarker = 2, kHeadAtNewPosition = 4, kHeadStalled = 0x10, kAllRecordEvents = 0x3F;  // SL_RECORDEVENT_*

// SL_ANDROID_RECORDING_PRESET_* and the audio sources they stand for.
struct Preset {
  uint32_t preset;
  int32_t source;
};
constexpr Preset kPresets[] = {{1, 0}, {2, 5}, {3, 6}, {4, 7}, {5, 9}};

// SLAudioEncoderSettings: kept, and of no effect on a queue of PCM.
struct EncoderSettings {
  uint32_t values[12];
};

struct Recorder final : Object {
  using Object::Object;
  uint32_t realize() override;
  void on_destroy() override {
    if (record) record->destroy();
  }

  uint32_t rate() const { return format.rate_mhz / 1000; }
  // With the lock.
  void use_event_mask();

  // From the recording's thread.
  size_t more_data(const uint8_t* data, size_t size);
  void tell_record_event(uint32_t event, bool masked);

  PcmFormat format{};
  std::shared_ptr<audio::ClientRecord> record;  // from Realize to Destroy

  // SLRecordItf
  uint32_t record_state = kStopped;
  EventCallback* record_callback = nullptr;
  void* record_context = nullptr;
  uint32_t record_events = 0, marker = kTimeUnknown, update_period = 1000;

  // SLAndroidSimpleBufferQueueItf
  struct Buffer {
    uint8_t* data;
    uint32_t size;
  };
  std::deque<Buffer> queue;
  uint32_t queue_size = 0, play_index = 0;
  size_t filled = 0;  // of the first buffer
  QueueCallback* queue_callback = nullptr;
  void* queue_context = nullptr;

  // SLAndroidConfigurationItf, SLAudioEncoderItf
  int32_t source = 0;  // DEFAULT
  uint32_t performance = kLatency;
  EncoderSettings encoder{};
};

// android_audioRecorder_useRecordEventMask.
void Recorder::use_event_mask() {
  if (!record) return;
  const auto frames = [this](uint32_t ms) { return uint32_t(uint64_t(ms) * rate() / 1000); };
  record->set_marker((record_events & kHeadAtMarker) && marker != kTimeUnknown ? frames(marker) : 0);
  record->set_update_period((record_events & kHeadAtNewPosition) ? frames(update_period) : 0);
}

void Recorder::tell_record_event(uint32_t event, bool masked) {
  std::unique_lock<std::mutex> guard(lock);
  EventCallback* callback = masked && !(record_events & event) ? nullptr : record_callback;
  void* context = record_context;
  if (state == ObjectState::kDestroying) return;
  guard.unlock();
  if (callback) callback(itf(k_RECORD), context, event);
}

// audioRecorder_handleMoreData_lockRecord.
size_t Recorder::more_data(const uint8_t* data, size_t size) {
  std::unique_lock<std::mutex> guard(lock);
  if (queue.empty() || state == ObjectState::kDestroying) return 0;
  const Buffer front = queue.front();
  const size_t n = std::min(size, front.size - filled);
  std::memcpy(front.data + filled, data, n);
  filled += n;
  if (filled < front.size) return n;
  filled = 0;
  queue.pop_front();
  play_index++;
  QueueCallback* callback = queue_callback;
  void* context = queue_context;
  guard.unlock();
  if (callback) callback(itf(k_ANDROIDSIMPLEBUFFERQUEUE), context);
  return n;
}

// android_audioRecorder_realize.
uint32_t Recorder::realize() {
  InputRequest request;
  request.source = source;
  request.sample_rate = rate();
  request.format = sample_format(format);
  // The places of the channels are ignored: only their count matters, or their indices.
  if (format.mask & audio::kIndexMask || format.channels > 2) {
    request.channel_mask = format.mask & audio::kIndexMask ? format.mask & ~audio::kIndexMask : (1u << format.channels) - 1;
    request.index_mask = true;
  } else {
    request.channel_mask = format.channels == 1 ? 0x10 : 0xC;  // AUDIO_CHANNEL_IN_MONO, _STEREO
    log_info("Emulating old channel mask behavior (ignoring positional mask %#x, using default mask %#x based on channel count of %u)",
             format.mask, request.channel_mask, format.channels);
  }

  audio::ClientRecord::Callbacks callbacks;
  callbacks.more_data = [this](uint8_t* data, size_t size) { return more_data(data, size); };
  callbacks.marker = [this] { tell_record_event(kHeadAtMarker, false); };
  callbacks.new_position = [this] { tell_record_event(kHeadAtNewPosition, false); };
  callbacks.overrun = [this] { tell_record_event(kHeadStalled, true); };
  int32_t status = kInputError;
  record = audio::ClientRecord::create(request, 0, std::move(callbacks), shared_from_this(), status);
  if (!record) {
    log_error("android_audioRecorder_realize(%p) error creating AudioRecord object; status %d", static_cast<void*>(this), status);
    return kContentUnsupported;
  }
  // No input here is fast.
  if (performance == kLatency || performance == kLatencyEffects) performance = kNone;
  return kSuccess;
}

Recorder& recorder(const Itf* self) { return of<Recorder>(self); }

// A getter: NULL is refused, the value read with the lock.
template <typename T, typename Get>
uint32_t get(const Itf* self, T* out, Get value) {
  if (!out) return kParameterInvalid;
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  *out = T(value(r));
  return kSuccess;
}

// --- SLRecordItf ----------------------------------------------------------------------------------

uint32_t AA_SYSV record_set_state(const Itf* self, uint32_t state) {
  if (state < kStopped || state > kRecording) return kParameterInvalid;
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  r.record_state = state;
  if (!r.record) return kSuccess;
  if (state != kRecording) {
    r.record->stop();
  } else if (const int32_t status = r.record->start(); status != kInputOk) {
    log_error("[AnyAndroid] SetRecordState: the recording does not start, status %d", status);  // wilhelm says nothing
  }
  return kSuccess;
}
uint32_t AA_SYSV record_get_state(const Itf* self, uint32_t* out) {
  return get(self, out, [](Recorder& r) { return r.record_state; });
}
uint32_t AA_SYSV record_set_duration_limit(const Itf*, uint32_t) { return kSuccess; }
uint32_t AA_SYSV record_get_position(const Itf* self, uint32_t* out) {
  return get(self, out, [](Recorder& r) { return r.record ? uint64_t(r.record->position()) * 1000 / r.rate() : 0; });
}
uint32_t AA_SYSV record_register_callback(const Itf* self, EventCallback* callback, void* context) {
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  r.record_callback = callback;
  r.record_context = context;
  return kSuccess;
}
uint32_t AA_SYSV record_set_events(const Itf* self, uint32_t events) {
  if (events & ~kAllRecordEvents) return kParameterInvalid;
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  if (r.record_events == events) return kSuccess;
  r.record_events = events;
  r.use_event_mask();
  return kSuccess;
}
uint32_t AA_SYSV record_get_events(const Itf* self, uint32_t* out) {
  return get(self, out, [](Recorder& r) { return r.record_events; });
}
void set_marker(Recorder& r, uint32_t ms) {
  std::lock_guard<std::mutex> guard(r.lock);
  if (r.marker == ms) return;
  r.marker = ms;
  if (r.record_events & kHeadAtMarker) r.use_event_mask();
}
uint32_t AA_SYSV record_set_marker(const Itf* self, uint32_t ms) {
  if (ms == kTimeUnknown) return kParameterInvalid;
  set_marker(recorder(self), ms);
  return kSuccess;
}
uint32_t AA_SYSV record_clear_marker(const Itf* self) {
  set_marker(recorder(self), kTimeUnknown);
  return kSuccess;
}
uint32_t AA_SYSV record_get_marker(const Itf* self, uint32_t* out) {
  const uint32_t result = get(self, out, [](Recorder& r) { return r.marker; });
  return result == kSuccess && *out == kTimeUnknown ? uint32_t(kPreconditionsViolated) : result;
}
uint32_t AA_SYSV record_set_period(const Itf* self, uint32_t ms) {
  if (ms == 0) return kParameterInvalid;
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  if (r.update_period == ms) return kSuccess;
  r.update_period = ms;
  r.use_event_mask();
  return kSuccess;
}
uint32_t AA_SYSV record_get_period(const Itf* self, uint32_t* out) {
  return get(self, out, [](Recorder& r) { return r.update_period; });
}
void* const kRecordTable[] = {addr(&record_set_state), addr(&record_get_state), addr(&record_set_duration_limit),
                              addr(&record_get_position), addr(&record_register_callback), addr(&record_set_events),
                              addr(&record_get_events), addr(&record_set_marker), addr(&record_clear_marker),
                              addr(&record_get_marker), addr(&record_set_period), addr(&record_get_period)};

// --- SLAndroidSimpleBufferQueueItf ----------------------------------------------------------------

uint32_t AA_SYSV queue_enqueue(const Itf* self, void* data, uint32_t size) {
  if (!data || size == 0) return kParameterInvalid;
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  if (r.queue.size() >= r.queue_size) return kBufferInsufficient;
  r.queue.push_back({static_cast<uint8_t*>(data), size});
  return kSuccess;
}
uint32_t AA_SYSV queue_clear(const Itf* self) {
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  r.queue.clear();
  r.play_index = 0;
  r.filled = 0;
  return kSuccess;
}
uint32_t AA_SYSV queue_get_state(const Itf* self, QueueState* out) {
  return get(self, out, [](Recorder& r) { return QueueState{uint32_t(r.queue.size()), r.play_index}; });
}
uint32_t AA_SYSV queue_register_callback(const Itf* self, QueueCallback* callback, void* context) {
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  if (r.record_state != kStopped) return kPreconditionsViolated;
  r.queue_callback = callback;
  r.queue_context = context;
  return kSuccess;
}
void* const kQueueTable[] = {addr(&queue_enqueue), addr(&queue_clear), addr(&queue_get_state), addr(&queue_register_callback)};

// --- SLAudioEncoderItf ----------------------------------------------------------------------------

uint32_t AA_SYSV encoder_set(const Itf* self, const EncoderSettings* settings) {
  if (!settings) return kParameterInvalid;
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  r.encoder = *settings;
  return kSuccess;
}
uint32_t AA_SYSV encoder_get(const Itf* self, EncoderSettings* out) {
  return get(self, out, [](Recorder& r) { return r.encoder; });
}
void* const kEncoderTable[] = {addr(&encoder_set), addr(&encoder_get)};

// --- SLAndroidConfigurationItf --------------------------------------------------------------------

constexpr std::string_view kPresetKey = "androidRecordingPreset", kPerformanceKey = "androidPerformanceMode";

uint32_t AA_SYSV config_set(const Itf* self, const char* key, const void* value, uint32_t size) {
  if (!key || !value || size == 0) return kParameterInvalid;
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  const bool preset = key == kPresetKey;
  if (!preset && key != kPerformanceKey) {
    log_error("Configuration error: unknown key");
    return kParameterInvalid;
  }
  if (size < 4) {
    log_error("Configuration error: value size too low to store valid value");
    return kBufferInsufficient;
  }
  uint32_t v;
  std::memcpy(&v, value, 4);
  const auto* known_preset = std::find_if(std::begin(kPresets), std::end(kPresets), [v](const Preset& p) { return p.preset == v; });
  const bool known = preset ? known_preset != std::end(kPresets) : v <= kPowerSaving;
  if (!known) {
    log_error(preset ? "Cannot set recording preset: unknown or invalid preset" : "Cannot set performance mode: unknown or invalid mode");
  }
  if (r.state != ObjectState::kUnrealized) {
    log_error(preset ? "Cannot set recording preset: audio recorder already realized"
                     : "Cannot set performance mode in: player/recorder realized");
    return kPreconditionsViolated;
  }
  // An unknown value is refused, and the default taken.
  if (preset) {
    r.source = known ? known_preset->source : 0;
  } else {
    r.performance = known ? v : uint32_t(kLatency);
  }
  return known ? kSuccess : kParameterInvalid;
}
uint32_t AA_SYSV config_get(const Itf* self, const char* key, uint32_t* size, void* value) {
  if (!key || !size) return kParameterInvalid;
  Recorder& r = recorder(self);
  std::lock_guard<std::mutex> guard(r.lock);
  const bool preset = key == kPresetKey;
  if (!preset && key != kPerformanceKey) {
    log_error("Configuration error: unknown key");
    return kParameterInvalid;
  }
  uint32_t result = kSuccess;
  if (value && *size < 4) {
    log_error("Configuration error: value size too low to store valid value");
    result = kBufferInsufficient;
  } else if (value) {
    uint32_t v = r.performance;
    if (preset) v = std::find_if(std::begin(kPresets), std::end(kPresets), [&](const Preset& p) { return p.source == r.source; })->preset;
    std::memcpy(value, &v, 4);
  }
  *size = 4;
  return result;
}
uint32_t AA_SYSV config_acquire_proxy(const Itf*, uint32_t type, void** proxy) {
  if (!proxy || type != 1) return kParameterInvalid;
  log_error("[AnyAndroid] AcquireJavaProxy: no routing for this recorder");
  return kFeatureUnsupported;
}
uint32_t AA_SYSV config_release_proxy(const Itf*, uint32_t) { return kParameterInvalid; }
void* const kConfigurationTable[] = {addr(&config_set), addr(&config_get), addr(&config_acquire_proxy), addr(&config_release_proxy)};

constexpr InterfaceSlot kRecorderInterfaces[] = {
    {k_OBJECT, Kind::kImplicitPrerealize, kObjectTable},
    {k_DYNAMICINTERFACEMANAGEMENT, Kind::kImplicit, kDynamicInterfaceTable},
    {k_RECORD, Kind::kImplicit, kRecordTable},
    {k_AUDIOENCODER, Kind::kExplicit, kEncoderTable},
    {k_BASSBOOST, Kind::kUnavailable, nullptr},
    {k_DYNAMICSOURCE, Kind::kUnavailable, nullptr},
    {k_EQUALIZER, Kind::kUnavailable, nullptr},
    {k_VISUALIZATION, Kind::kUnavailable, nullptr},
    {k_VOLUME, Kind::kUnavailable, nullptr},
    {k_ANDROIDSIMPLEBUFFERQUEUE, Kind::kExplicit, kQueueTable},
    {k_ANDROIDCONFIGURATION, Kind::kExplicitPrerealize, kConfigurationTable},
    {k_ANDROIDACOUSTICECHOCANCELLATION, Kind::kExplicit, nullptr, false},
    {k_ANDROIDAUTOMATICGAINCONTROL, Kind::kExplicit, nullptr, false},
    {k_ANDROIDNOISESUPPRESSION, Kind::kExplicit, nullptr, false},
};
static_assert(std::size(kRecorderInterfaces) <= kMaxInterfaces);

// checkDataSource, checkDataSink, android_audioRecorder_checkSourceSink.
uint32_t check_source_and_sink(Recorder& r, const DataSource* source, const DataSource* sink) {
  if (!source) {
    log_error("%s: data source cannot be NULL", "pAudioSrc");
    return kParameterInvalid;
  }
  uint32_t result = check_locator("pAudioSrc", source->locator, kMayBeIoDevice, nullptr);  // its format is ignored
  if (result != kSuccess) return result;
  if (!sink) {
    log_error("%s: data sink cannot be NULL", "pAudioSnk");
    return kParameterInvalid;
  }
  result = check_locator("pAudioSnk", sink->locator, kMayBeUri | kMayBeAndroidSimpleBufferQueue, nullptr);
  if (result != kSuccess) return result;
  const bool queue = type_of(sink->locator) == kAndroidSimpleBufferQueue;
  result = check_format("pAudioSnk", sink->format, false, queue, &r.format);
  if (result != kSuccess) return result;

  if (!queue) {
    log_error("Cannot create AudioRecorder: data sink must be SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE");
    result = kParameterInvalid;
  } else {
    result = check_samples("recorder", r.format);
    if (result == kSuccess && static_cast<const DeviceLocator*>(source->locator)->device_type != kAudioInput) {
      log_error("Cannot create AudioRecorder: data source device type must be SL_IODEVICE_AUDIOINPUT");
      result = kParameterInvalid;
    }
  }
  if (result != kSuccess) {
    log_error("Cannot create AudioRecorder: invalid source or sink");
    return result;
  }
  r.queue_size = static_cast<const QueueLocator*>(sink->locator)->buffers;
  return kSuccess;
}

}  // namespace

const Class kAudioRecorderClass = {"AudioRecorder", kAudioRecorderId, kRecorderInterfaces};

uint32_t AA_SYSV create_audio_recorder(const Itf* self, const Itf** out, const DataSource* source, const DataSource* sink,
                                       uint32_t count, const InterfaceId* const* ids, const uint32_t* required) {
  if (!out) return kParameterInvalid;
  *out = nullptr;
  uint32_t exposed = 0;
  uint32_t result = check_interfaces(kAudioRecorderClass, count, ids, required, &exposed, nullptr);
  if (result != kSuccess) return result;
  auto engine = std::static_pointer_cast<Engine>(self->object->shared_from_this());
  auto r = std::make_shared<Recorder>(kAudioRecorderClass, exposed, std::move(engine));
  if (!publish(r)) return kMemoryFailure;
  result = check_source_and_sink(*r, source, sink);
  if (result != kSuccess) {
    unpublish(*r);
    return result;
  }
  *out = &r->itfs[0];
  return kSuccess;
}

}  // namespace aa::bridge::sles
