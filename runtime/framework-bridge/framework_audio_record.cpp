// android.media.AudioRecord natives (android_media_AudioRecord.cpp and AudioRecord.cpp of android-17.0.0_r1) on
// the input of audio_capture.h.
//
// native_setup asks the audio policy of the system (aa.host.AudioInput, AudioPolicyService.java) for the input: a
// device without a microphone, or an application without RECORD_AUDIO, leaves the object STATE_UNINITIALIZED, as
// AudioRecord::set does when no input takes the attributes. The policy also starts and stops the operation of the
// permission, and says when the recording hears silence. Reads follow AudioRecord::read: whole frames, a blocking
// one waits with the GIL released while the recording is active. Marker and periodic positions come back from a
// thread of their own, AudioRecord.postEventFromNative.
//
// Limits: PCM only; an index mask takes the channels as a position mask of as many would; no choice of the
// microphone's direction nor field, no shared history (they need a HAL that has them); the routing never changes.
//
// Handle table: 0x1155 (one entry per recorder, in AudioRecord.mNativeAudioRecordHandle).
#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "common/clock.h"
#include "framework-bridge/audio_capture.h"
#include "framework-bridge/audio_input.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/native_memory.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

// AudioRecord.java's status codes and setup errors, and the events it handles.
constexpr int32_t kSuccess = 0, kError = -1, kBadValue = -2, kInvalidOperation = -3, kPermissionDenied = -4, kDeadObject = -6;
constexpr int32_t kSetupZeroFrameCount = -16, kSetupInvalidChannelMask = -17, kSetupInvalidFormat = -18,
                  kSetupNativeInitFailed = -20;
constexpr int32_t kEventMarker = 2, kEventNewPosition = 3;
constexpr uint32_t kChannelInAll = 0x7DFFFC;  // the bits of AudioFormat.CHANNEL_IN_*

// AudioFormat.ENCODING_* (audioFormatToNative); nullopt for what is not linear PCM.
std::optional<audio::Format> native_format(int32_t encoding) {
  switch (encoding) {
    case 1:  // ENCODING_DEFAULT
    case 2: return audio::Format::kPcm16;
    case 3: return audio::Format::kPcm8;
    case 4: return audio::Format::kFloat;
    case 21: return audio::Format::kPcm24;
    case 22: return audio::Format::kPcm32;
    default: return std::nullopt;
  }
}

const char* format_name(audio::Format format) {
  switch (format) {
    case audio::Format::kPcm8: return "AUDIO_FORMAT_PCM_8_BIT";
    case audio::Format::kPcm32: return "AUDIO_FORMAT_PCM_32_BIT";
    case audio::Format::kFloat: return "AUDIO_FORMAT_PCM_FLOAT";
    case audio::Format::kPcm24: return "AUDIO_FORMAT_PCM_24_BIT_PACKED";
    default: return "AUDIO_FORMAT_PCM_16_BIT";
  }
}

std::string source_name(int32_t source) {
  static constexpr const char* kNames[] = {"DEFAULT", "MIC", "VOICE_UPLINK", "VOICE_DOWNLINK", "VOICE_CALL", "CAMCORDER",
                                           "VOICE_RECOGNITION", "VOICE_COMMUNICATION", "REMOTE_SUBMIX", "UNPROCESSED",
                                           "VOICE_PERFORMANCE"};
  if (source >= 0 && source < int32_t(std::size(kNames))) return std::string("AUDIO_SOURCE_") + kNames[source];
  if (source == 1999) return "AUDIO_SOURCE_HOTWORD";
  if (source == 2000) return "AUDIO_SOURCE_ULTRASOUND";
  return std::to_string(source);
}

// AudioRecord::getMinFrameCount over the get_input_buffer_size of the usual HALs: 20 ms, rounded up
// to 32 bytes, twice (one half is written while the other is read).
int32_t min_buffer_size(int32_t rate, int32_t channels, int32_t encoding) {
  const auto format = encoding == 1 ? std::nullopt : native_format(encoding);
  const int32_t frame = format && channels > 0 && channels <= 8 ? channels * int32_t(audio::bytes_per_sample(*format)) : 0;
  if (frame == 0 || rate < 4000 || rate > 192000) return 0;
  const int32_t size = (rate * 20 / 1000 * frame + 31) / 32 * 32;
  return size * 2 / frame * frame;
}

struct RecordEntry {
  std::unique_ptr<audio::Record> record;
  rt::GlobalRef weak_this;  // the WeakReference given to native_setup
  InputClient client;
  int32_t source = 0;
  uint32_t channel_mask = 0;
  std::string log_session;
  // Whether a marker or a period was asked for: read by the input's thread, which must not hold the entry.
  std::shared_ptr<std::atomic<bool>> wants_events = std::make_shared<std::atomic<bool>>(false);
  // AudioRecord::MediaMetrics
  int64_t started_at = 0, recorded_nanos = 0, starts = 0;
};

HandleTable<RecordEntry>& records() {
  static auto* t = new HandleTable<RecordEntry>(0x1155);  // never destroyed
  return *t;
}

rt::Field& field_of(Runtime& rt, Handle obj, const char* name, const char* type) {
  rt::Field* f = find_field(rt.nonnull(obj, name).klass, name, type);
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return *f;
}

int32_t int_field(Runtime& rt, Handle obj, const char* name) {
  const uint32_t slot = field_of(rt, obj, name, "I").slot;
  return int32_t(rt.nonnull(obj, name).fields.at(slot));
}

int64_t long_field(Runtime& rt, Handle obj, const char* name) {
  const uint32_t slot = field_of(rt, obj, name, "J").slot;
  rt::Object& o = rt.nonnull(obj, name);
  return int64_t(uint64_t(o.fields.at(slot)) | (uint64_t(o.fields.at(slot + 1)) << 32));
}

void set_long_field(Runtime& rt, Handle obj, const char* name, int64_t v) {
  const uint32_t slot = field_of(rt, obj, name, "J").slot;
  rt::Object& o = rt.nonnull(obj, name);
  o.fields.at(slot) = uint32_t(uint64_t(v));
  o.fields.at(slot + 1) = uint32_t(uint64_t(v) >> 32);
}

// getAudioRecord: null for a released recorder, or the IllegalStateException of the native.
std::shared_ptr<RecordEntry> entry_or_null(Runtime& rt, Handle thiz) {
  return records().get(long_field(rt, thiz, "mNativeAudioRecordHandle"));
}

std::shared_ptr<RecordEntry> entry(Runtime& rt, Handle thiz, const char* what) {
  auto e = entry_or_null(rt, thiz);
  if (!e) {
    const std::string message = std::string("Unable to retrieve AudioRecord pointer for ") + what;
    rt.throw_new("Ljava/lang/IllegalStateException;", *what ? message.c_str() : "");
  }
  return e;
}

// AudioRecordJNIStorage's callbacks: from a thread attached to the runtime.
struct Callbacks {
  std::mutex lock;
  std::condition_variable wake;
  std::deque<std::weak_ptr<RecordEntry>> pending;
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
    std::weak_ptr<RecordEntry> next;
    {
      std::unique_lock<std::mutex> guard(c.lock);
      c.wake.wait(guard, [&] { return !c.pending.empty(); });
      next = c.pending.front();
      c.pending.pop_front();
    }
    // The scope first: the last reference to an entry, whose GlobalRef needs the lock, may be this one.
    Runtime& rt = *c.rt;
    Runtime::Scope scope(rt, "AudioRecordThread");
    auto e = next.lock();
    if (!e) continue;
    for (const auto& event : e->record->take_events()) {
      if (event.kind == audio::RecordEvent::Kind::kOverrun) continue;  // EVENT_OVERRUN: not posted to Java
      const int32_t what = event.kind == audio::RecordEvent::Kind::kMarker ? kEventMarker : kEventNewPosition;
      try {
        rt.call_static("Landroid/media/AudioRecord;", "postEventFromNative", "(Ljava/lang/Object;IIILjava/lang/Object;)V",
                       {e->weak_this.get(), uint32_t(what), event.position, 0u, kNull});
      } catch (const rt::JavaThrow&) {
        // JNI's callback: an exception of Java is cleared.
      }
    }
  }
}

void listen(Runtime& rt, const std::shared_ptr<RecordEntry>& e) {
  Callbacks& c = callbacks();
  {
    std::lock_guard<std::mutex> guard(c.lock);
    c.rt = &rt;
    if (!c.started) {
      c.started = true;
      std::thread(callback_loop).detach();
    }
  }
  // Called after each batch of frames.
  e->record->set_listener([weak = std::weak_ptr<RecordEntry>(e), wanted = e->wants_events] {
    if (!*wanted) return;
    Callbacks& cb = callbacks();
    {
      std::lock_guard<std::mutex> guard(cb.lock);
      cb.pending.push_back(weak);
    }
    cb.wake.notify_one();
  });
}

void stop(Runtime& rt, RecordEntry& e) {
  if (!e.record->active() && e.started_at == 0) return;
  rt.run_blocking([&] { e.record->stop(); });
  if (e.started_at != 0) e.recorded_nanos += clock::monotonic_nanos() - e.started_at;
  e.started_at = 0;
  input_stop(rt, e.client);
}

// AudioRecord::read: whole frames, all of them when it blocks and the recording is active.
int32_t read_bytes(Runtime& rt, const std::shared_ptr<RecordEntry>& e, const std::function<uint8_t*()>& data, size_t bytes,
                   bool blocking) {
  audio::Record& record = *e->record;
  const size_t frame = record.frame_size();
  size_t done = 0;
  while (done + frame <= bytes) {
    const size_t n = record.read(data() + done, bytes - done);
    done += n;
    if (n != 0) continue;
    if (record.dead()) return done != 0 ? int32_t(done) : kDeadObject;
    if (!blocking || !record.active()) break;
    rt.run_blocking([&] { record.wait(1, 100); });
  }
  return int32_t(done);
}

template <typename Elem>
uint64_t read_array(Runtime& rt, NativeArgs& a, const char* what) {
  auto e = entry_or_null(rt, a.h(0));
  if (!e) return rt::ret_int(kInvalidOperation);
  const Handle array = a.h(1);
  if (array == kNull) return rt::ret_int(kBadValue);
  const int32_t offset = a.i32(2), size = a.i32(3);
  // AudioRecord.java has checked them already.
  if (offset < 0 || size < 0 || uint64_t(offset) + uint64_t(size) > rt.array(array, what).length) return rt::ret_int(kBadValue);
  // The array is looked up again after each wait: the data stays with the array object.
  auto data = [&rt, array, offset, what] { return rt.array(array, what).data.data() + size_t(offset) * sizeof(Elem); };
  const int32_t read = read_bytes(rt, e, data, size_t(size) * sizeof(Elem), a.z(4));
  return rt::ret_int(read < 0 ? read : read / int32_t(sizeof(Elem)));
}

uint64_t setup(Runtime& rt, NativeArgs& a) {
  const Handle thiz = a.h(0), weak = a.h(1), attributes = a.h(2), rates = a.h(3), masks = a.h(4), session = a.h(7);
  if (session == kNull) return rt::ret_int(kError);
  if (attributes == kNull || rates == kNull) return rt::ret_int(kError);
  audio::RecordParams p;
  int32_t rate, requested_session;
  std::memcpy(&rate, rt.array(rates, "int[]").data.data(), 4);
  std::memcpy(&requested_session, rt.array(session, "int[]").data.data(), 4);

  const uint32_t index = masks != kNull ? uint32_t(int_field(rt, masks, "mIndexMask")) : 0;
  const uint32_t position = masks != kNull ? uint32_t(int_field(rt, masks, "mPositionMask")) : 0;
  const uint32_t mask = index != 0 ? index : position;
  if (mask == 0 || (index == 0 && (position & ~kChannelInAll) != 0)) return rt::ret_int(kSetupInvalidChannelMask);
  p.channels = uint32_t(std::popcount(mask));
  p.index_mask = index;
  const auto format = native_format(a.i32(5));
  if (!format) return rt::ret_int(kSetupInvalidFormat);
  p.format = *format;
  const int32_t size = a.i32(6);
  if (size == 0) return rt::ret_int(kSetupZeroFrameCount);
  size_t notification = 0;
  p.sample_rate = uint32_t(std::max(rate, 0));
  if (p.sample_rate < 4000 || p.sample_rate > 192000 || size < 0) return rt::ret_int(kSetupNativeInitFailed);
  p.frame_count = audio::record_frame_count(
      p.sample_rate, size_t(size) / (p.channels * audio::bytes_per_sample(p.format)), notification);

  InputRequest request;
  request.attribution = a.h(8);
  request.source = int_field(rt, attributes, "mSource");
  request.flags = int_field(rt, attributes, "mFlags");
  request.session = requested_session;
  request.sample_rate = p.sample_rate;
  request.channel_mask = mask;
  request.index_mask = index != 0;
  request.format = p.format;
  auto e = std::make_shared<RecordEntry>();
  if (input_open(rt, request, e->client) != kInputOk) return rt::ret_int(kSetupNativeInitFailed);
  p.port = e->client.port;
  e->record = std::make_unique<audio::Record>(p);
  e->weak_this = rt::GlobalRef(rt, weak);
  e->source = request.source;
  e->channel_mask = mask;
  std::memcpy(rt.array(session, "int[]").data.data(), &e->client.session, 4);
  listen(rt, e);
  set_long_field(rt, thiz, "mNativeAudioRecordHandle", records().add(e));
  return rt::ret_int(kSuccess);
}

uint64_t release(Runtime& rt, NativeArgs& a) {
  const Handle thiz = a.h(0);
  const int64_t handle = long_field(rt, thiz, "mNativeAudioRecordHandle");
  set_long_field(rt, thiz, "mNativeAudioRecordHandle", 0);
  auto e = records().get(handle);
  if (!e) return 0;
  records().remove(handle);
  e->record->set_listener(nullptr);
  stop(rt, *e);
  input_release(rt, e->client);
  return 0;
}

uint64_t metrics(Runtime& rt, NativeArgs& a) {
  auto e = entry(rt, a.h(0), "");
  const audio::RecordParams& p = e->record->params();
  rt::GlobalRef bundle(rt, construct(rt, "Landroid/os/PersistableBundle;", "()V", {}));
  auto put_string = [&](const char* key, const std::string& value) {
    rt::GlobalRef k(rt, rt.new_string_utf8(std::string("android.media.audiorecord.") + key)), v(rt, rt.new_string_utf8(value));
    rt.call_virtual(bundle.get(), "putString", "(Ljava/lang/String;Ljava/lang/String;)V", {k.get(), v.get()});
  };
  auto put_int = [&](const char* key, int32_t value) {
    rt::GlobalRef k(rt, rt.new_string_utf8(std::string("android.media.audiorecord.") + key));
    rt.call_virtual(bundle.get(), "putInt", "(Ljava/lang/String;I)V", {k.get(), uint32_t(value)});
  };
  auto put_wide = [&](const char* key, const char* method, const char* signature, uint64_t bits) {
    rt::GlobalRef k(rt, rt.new_string_utf8(std::string("android.media.audiorecord.") + key));
    rt.call_virtual(bundle.get(), method, signature, {k.get(), uint32_t(bits), uint32_t(bits >> 32)});
  };
  put_string("encoding", format_name(p.format));
  put_string("source", source_name(e->source));
  put_int("latency", int32_t(1000 * p.frame_count / p.sample_rate));
  put_int("samplerate", int32_t(p.sample_rate));
  put_int("channels", int32_t(p.channels));
  put_int("portId", e->client.port);
  put_int("frameCount", int32_t(p.frame_count));
  put_wide("channelMask", "putLong", "(Ljava/lang/String;J)V", e->channel_mask);
  const int64_t running = e->started_at != 0 ? clock::monotonic_nanos() - e->started_at : 0;
  put_wide("durationMs", "putDouble", "(Ljava/lang/String;D)V", std::bit_cast<uint64_t>(double(e->recorded_nanos + running) * 1e-6));
  put_wide("startCount", "putLong", "(Ljava/lang/String;J)V", uint64_t(e->starts));
  put_string("logSessionId", e->log_session);
  return rt::ret_obj(bundle.get());
}

}  // namespace

void register_framework_audio_record(rt::NativeRegistry& r) {
  const char* c = "Landroid/media/AudioRecord;";
  // AudioRecord reads the sources MediaRecorder knows, whose class initializer looks up its fields; the
  // rest of MediaRecorder is not done.
  r.bind("Landroid/media/MediaRecorder;", "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(c, "native_get_min_buff_size", "(III)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(min_buffer_size(a.i32(0), a.i32(1), a.i32(2)));
  });
  r.bind(c, "native_setup", "(Ljava/lang/Object;Ljava/lang/Object;[ILjava/lang/Object;II[ILandroid/os/Parcel;JII)I", setup);
  r.bind(c, "native_release", "()V", release);
  r.bind(c, "native_finalize", "()V", release);

  // AudioRecord::start: the policy first (the permission, its operation), then the device.
  r.bind(c, "native_start", "(II)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry(rt, a.h(0), "");
    if (e->record->active()) return rt::ret_int(kSuccess);
    if (e->started_at != 0) stop(rt, *e);  // the device went away while it recorded
    if (const int32_t status = input_start(rt, e->client); status != kSuccess) return rt::ret_int(status);
    bool started = false;
    rt.run_blocking([&] { started = e->record->start(); });
    if (!started) {
      input_stop(rt, e->client);
      return rt::ret_int(kInvalidOperation);
    }
    e->started_at = clock::monotonic_nanos();
    e->starts++;
    input_started(rt, e->client);
    return rt::ret_int(kSuccess);
  });
  r.bind(c, "native_stop", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    stop(rt, *entry(rt, a.h(0), ""));
    return 0;
  });

  r.bind(c, "native_read_in_byte_array", "([BIIZ)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return read_array<int8_t>(rt, a, "byte[]"); });
  r.bind(c, "native_read_in_short_array", "([SIIZ)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return read_array<int16_t>(rt, a, "short[]"); });
  r.bind(c, "native_read_in_float_array", "([FIIZ)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return read_array<float>(rt, a, "float[]"); });
  // A direct buffer, from its start whatever its position.
  r.bind(c, "native_read_in_direct_buffer", "(Ljava/lang/Object;IZ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_or_null(rt, a.h(0));
    if (!e) return rt::ret_int(kInvalidOperation);
    if (a.h(1) == kNull) return rt::ret_int(kBadValue);
    const int64_t address = long_field(rt, a.h(1), "address");
    if (!is_native_address(address) || a.i32(2) < 0) return rt::ret_int(kBadValue);
    const size_t size = size_t(std::min(int_field(rt, a.h(1), "capacity"), a.i32(2)));
    auto data = [&rt, address, size] { return native_span(rt, address, size, true).data(); };
    return rt::ret_int(read_bytes(rt, e, data, size, a.z(3)));
  });

  r.bind(c, "native_get_buffer_size_in_frames", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "frameCount()")->record->params().frame_count));
  });
  r.bind(c, "native_set_marker_pos", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry(rt, a.h(0), "setMarkerPosition()");
    e->record->set_marker(uint32_t(a.i32(1)));
    *e->wants_events = e->record->marker() != 0 || e->record->update_period() != 0;
    return rt::ret_int(kSuccess);
  });
  r.bind(c, "native_get_marker_pos", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getMarkerPosition()")->record->marker()));
  });
  r.bind(c, "native_set_pos_update_period", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry(rt, a.h(0), "setPositionUpdatePeriod()");
    e->record->set_update_period(uint32_t(a.i32(1)));
    *e->wants_events = e->record->marker() != 0 || e->record->update_period() != 0;
    return rt::ret_int(kSuccess);
  });
  r.bind(c, "native_get_pos_update_period", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(entry(rt, a.h(0), "getPositionUpdatePeriod()")->record->update_period()));
  });
  // Both time bases (AudioTimestamp.TIMEBASE_MONOTONIC, _BOOTTIME) are the same clock here (SystemClock).
  r.bind(c, "native_get_timestamp", "(Landroid/media/AudioTimestamp;I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry(rt, a.h(0), "getTimestamp()");
    int64_t frames = 0, when = 0;
    if (!e->record->timestamp(frames, when)) return rt::ret_int(kInvalidOperation);
    set_long_field(rt, a.h(1), "framePosition", frames);
    set_long_field(rt, a.h(1), "nanoTime", when);
    return rt::ret_int(kSuccess);
  });
  r.bind(c, "native_getMetrics", "()Landroid/os/PersistableBundle;", metrics);
  r.bind(c, "native_getPortId", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(entry(rt, a.h(0), "getId()")->client.port);
  });
  r.bind(c, "native_setLogSessionId", "(Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "setLogSessionId()")->log_session = a.h(1) != kNull ? rt.string_utf8(a.h(1)) : std::string();
    return 0;
  });

  // The device: the microphone, whatever is asked for.
  r.bind(c, "native_setInputDevice", "(I)Z",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return rt::ret_bool(entry_or_null(rt, a.h(0)) != nullptr); });
  r.bind(c, "native_getRoutedDeviceIds", "()[I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_or_null(rt, a.h(0));
    if (!e) return rt::ret_obj(kNull);
    const Handle ids = rt.new_array("[I", 1);
    std::memcpy(rt.array(ids, "int[]").data.data(), &e->client.device, 4);
    return rt::ret_obj(ids);
  });
  auto quiet = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  r.bind(c, "native_enableDeviceCallback", "()V", quiet);
  r.bind(c, "native_disableDeviceCallback", "()V", quiet);

  // What the HAL of a microphone without description, direction nor field answers: INVALID_OPERATION. AudioRecord
  // then describes the device it records from (getActiveMicrophones).
  r.bind(c, "native_get_active_microphones", "(Ljava/util/ArrayList;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == kNull) return rt::ret_int(kBadValue);
    entry(rt, a.h(0), "getActiveMicrophones()");
    return rt::ret_int(kInvalidOperation);
  });
  r.bind(c, "native_set_preferred_microphone_direction", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "setPreferredMicrophoneDirection()");
    return rt::ret_int(kInvalidOperation);
  });
  r.bind(c, "native_set_preferred_microphone_field_dimension", "(F)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "setPreferredMicrophoneFieldDimension()");
    return rt::ret_int(kInvalidOperation);
  });
  // CAPTURE_AUDIO_HOTWORD, which no application holds here.
  r.bind(c, "native_shareAudioHistory", "(Ljava/lang/String;J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry(rt, a.h(0), "setLogSessionId()");
    if (a.h(1) == kNull) rt.throw_new("Ljava/lang/IllegalArgumentException;", "package name cannot be null");
    return rt::ret_int(kPermissionDenied);
  });
}

}  // namespace aa::bridge
