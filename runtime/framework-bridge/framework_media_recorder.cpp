// android.media.MediaRecorder natives (android_media_MediaRecorder.cpp, mediarecorder.cpp and MediaRecorderClient.cpp of
// android-17.0.0_r1) on the recorder of media_recorder.h.
//
// - The states are the client's (mediarecorder.cpp), with the exceptions its JNI makes of them.
// - The sound comes from the microphone of audio_capture.h, by the way of AudioRecord: the application's permission is
//   asked for with the source, and the audio policy of the system (audio_input.h) opens the input, follows the operation
//   RECORD_AUDIO and silences it; it lets go of the input when the process dies.
// - VideoSource.SURFACE: getSurface gives the encoder's input surface, or a persistent one is taken. VideoSource.CAMERA: that
//   surface is given to the camera (aa.host.LegacyCamera, as CameraSource.cpp), the application's or one of the recorder's
//   own, when the recording starts; without a camera, or without a preview, it does not start.
// - As on Android, reset, release and the finalizer finish the file of a recording in progress.
//
// Limits: the recorder is in the application's process, not in a media server: a process killed while it records leaves
// a file without its index. No choice of the microphone, whose routing never changes.
//
// Handle table: 0x1156 (one entry per recorder, in MediaRecorder.mNativeContext).
#include <algorithm>
#include <bit>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>

#include "common/clock.h"
#include "common/log.h"
#include "framework-bridge/audio_capture.h"
#include "framework-bridge/audio_input.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/media_recorder.h"
#include "framework-bridge/video_input.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using media::Recording;
using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kTag = "MediaRecorder";
constexpr const char* kClass = "Landroid/media/MediaRecorder;";
constexpr const char* kIllegalState = "Ljava/lang/IllegalStateException;";
constexpr const char* kIllegalArgument = "Ljava/lang/IllegalArgumentException;";
constexpr const char* kRuntimeException = "Ljava/lang/RuntimeException;";
constexpr const char* kIoException = "Ljava/io/IOException;";

constexpr int32_t kOk = media::kRecorderOk, kBadValue = media::kRecorderBadValue, kInvalidOperation = media::kRecorderInvalidOperation,
                  kUnknownError = media::kRecorderUnknownError, kPermissionDenied = media::kRecorderPermissionDenied,
                  kNoInit = media::kRecorderNoInit;

// MediaRecorder.VideoSource and AudioSource; audio_source_t's privileged ones.
constexpr int32_t kNoVideoSource = -1, kVideoSurface = 2, kVideoSourceEnd = 3;
constexpr int32_t kMic = 1, kVoiceUplink = 2, kVoiceCall = 4, kCamcorder = 5, kVoiceCommunication = 7, kRemoteSubmix = 8,
                  kAudioSourceEnd = 11, kFmTuner = 1998;
constexpr int32_t kFlagCapturePrivate = 0x2000;  // AUDIO_FLAG_CAPTURE_PRIVATE

enum class State { kError, kIdle, kInitialized, kConfigured, kPrepared, kRecording };

struct Entry {
  // Held for each call of the application, without the runtime's lock when it has to wait.
  std::mutex op;
  bool released = false;
  rt::GlobalRef weak_this;    // the WeakReference given to native_setup
  rt::GlobalRef attribution;  // a copy of its Parcel

  // mediarecorder.cpp
  State state = State::kIdle;
  bool audio_source_set = false, video_source_set = false, audio_encoder_set = false, video_encoder_set = false, output_set = false;

  // StagefrightRecorder.cpp
  media::RecorderSettings settings;
  int32_t audio_source = -1, video_source = kNoVideoSource;
  int32_t privacy = -1;  // -1: by the source
  std::unique_ptr<media::MuxerSink> output;
  std::shared_ptr<VideoInput> persistent;
  std::shared_ptr<VideoInput> input;  // its own surface
  int64_t surface = 0;                // a reference of the native Surface over it
  std::unique_ptr<Recording> recording;
  bool recorded_sound = false;  // there is, or was since the last reset, a microphone (mAudioSourceNode)
  InputClient client;
  bool has_client = false, client_started = false;
  rt::GlobalRef camera;   // VideoSource.CAMERA: an aa.host.LegacyCamera
  rt::GlobalRef preview;  // MediaRecorder.setPreviewDisplay
  bool camera_started = false;

  int64_t resumed_at = 0, paused_at = 0;  // nanoseconds, 0: not so now
  int64_t recorded_nanos = 0, paused_nanos = 0;
  int32_t pauses = 0;
};

HandleTable<Entry>& recorders() {
  static auto* t = new HandleTable<Entry>(0x1156);  // never destroyed
  return *t;
}

int64_t native_context(Runtime& rt, Handle thiz) {
  rt::Object& o = rt.nonnull(thiz, "MediaRecorder");
  const rt::Field* f = find_field(o.klass, "mNativeContext", "J");
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

void set_native_context(Runtime& rt, Handle thiz, int64_t v) {
  rt::Object& o = rt.nonnull(thiz, "MediaRecorder");
  const rt::Field* f = find_field(o.klass, "mNativeContext", "J");
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
}

// The recorder of a call, for as long as the call lasts; the IllegalStateException of a released one.
class Call {
 public:
  Call(Runtime& rt, Handle thiz, bool releasing = false) : entry_(recorders().get(native_context(rt, thiz))) {
    if (!entry_) rt.throw_new(kIllegalState, "");
    guard_ = std::unique_lock<std::mutex>(entry_->op, std::try_to_lock);
    if (!guard_.owns_lock()) {
      rt.run_blocking([&] { guard_.lock(); });
    }
    if (entry_->released && !releasing) rt.throw_new(kIllegalState, "");
  }
  Entry* operator->() const { return entry_.get(); }
  Entry& operator*() const { return *entry_; }
  const std::shared_ptr<Entry>& shared() const { return entry_; }

 private:
  std::shared_ptr<Entry> entry_;
  std::unique_lock<std::mutex> guard_;
};

// process_media_recorder_call.
void check(Runtime& rt, int32_t status, const char* exception, const char* message) {
  if (status == kOk) return;
  if (status == kInvalidOperation) rt.throw_new(kIllegalState, "");
  rt.throw_new(exception, message);
}

// --- What the recording tells: JNIMediaRecorderListener, from a thread attached to the runtime ---

struct Event {
  std::weak_ptr<Entry> entry;
  int32_t event, what, extra;
};

struct Callbacks {
  std::mutex lock;
  std::condition_variable wake;
  std::deque<Event> pending;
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
    Event next;
    {
      std::unique_lock<std::mutex> guard(c.lock);
      c.wake.wait(guard, [&] { return !c.pending.empty(); });
      next = std::move(c.pending.front());
      c.pending.pop_front();
    }
    // The scope first: the last reference to an entry, whose GlobalRefs need the lock, may be this one.
    Runtime& rt = *c.rt;
    Runtime::Scope scope(rt, "MediaRecorder");
    const auto e = next.entry.lock();
    if (!e || e->weak_this.get() == kNull) continue;
    try {
      rt.call_static(kClass, "postEventFromNative", "(Ljava/lang/Object;IIILjava/lang/Object;)V",
                     {e->weak_this.get(), uint32_t(next.event), uint32_t(next.what), uint32_t(next.extra), kNull});
    } catch (const rt::JavaThrow&) {
      // JNI's callback: an exception of Java is cleared.
    }
  }
}

Recording::Notify listener(Runtime& rt, const std::shared_ptr<Entry>& e) {
  Callbacks& c = callbacks();
  {
    std::lock_guard<std::mutex> guard(c.lock);
    c.rt = &rt;
    if (!c.started) {
      c.started = true;
      std::thread(callback_loop).detach();
    }
  }
  return [weak = std::weak_ptr<Entry>(e)](int32_t event, int32_t what, int32_t extra) {
    Callbacks& cb = callbacks();
    {
      std::lock_guard<std::mutex> guard(cb.lock);
      cb.pending.push_back({weak, event, what, extra});
    }
    cb.wake.notify_one();
  };
}

// --- StagefrightRecorder ---

constexpr const char* kLegacyCamera = "Laa/host/LegacyCamera;";

rt::Handle java_surface(Runtime& rt, int64_t surface) {
  retain_native_surface(surface);
  return construct(rt, "Landroid/view/Surface;", "(J)V", {uint32_t(uint64_t(surface)), uint32_t(uint64_t(surface) >> 32)});
}

// The camera no longer films; the one the recorder opened is closed.
void stop_camera(Runtime& rt, Entry& e) {
  if (!std::exchange(e.camera_started, false)) return;
  try {
    rt.call_virtual(e.camera.get(), "stopRecording", "()V");
  } catch (const rt::JavaThrow&) {
    log::error(kTag, "the camera did not stop");
  }
  e.camera = {};
}

// setupCameraSource, then CameraSource::start: once the encoder is there to take the pictures.
bool start_camera(Runtime& rt, Entry& e) {
  try {
    if (e.camera.get() == kNull) {
      e.camera = rt::GlobalRef(
          rt, Handle(rt.call_static(kLegacyCamera, "openForRecorder", "(Landroid/os/Parcel;)Laa/host/LegacyCamera;", {e.attribution.get()})));
      if (e.camera.get() == kNull) return false;
    }
    const media::RecorderSettings& s = e.settings;
    const int64_t interval = s.capture_fps_enabled && s.capture_fps < s.frame_rate ? int64_t(1e9 / s.capture_fps) : 0;
    e.camera_started = true;
    rt::GlobalRef film(rt, java_surface(rt, e.surface));
    return rt.call_virtual(e.camera.get(), "startRecording", "(Landroid/view/Surface;Landroid/view/Surface;IIIJ)Z",
                           {film.get(), e.preview.get(), uint32_t(s.width), uint32_t(s.height), uint32_t(s.frame_rate),
                            uint32_t(uint64_t(interval)), uint32_t(uint64_t(interval) >> 32)}) != 0;
  } catch (const rt::JavaThrow&) {
    return false;
  }
}

// StagefrightRecorder::stop: the file is finished, and the microphone, the surface and the descriptor let go. True when
// the file is good.
bool finish(Runtime& rt, Entry& e) {
  bool good = true;
  stop_camera(rt, e);
  if (e.recording) {
    const bool recorded = e.state == State::kRecording;
    auto recording = std::move(e.recording);
    rt.run_blocking([&] {
      if (recorded) good = recording->stop();
      recording = nullptr;
    });
  }
  if (e.has_client) {
    if (e.client_started) input_stop(rt, e.client);
    input_release(rt, e.client);
    e.has_client = e.client_started = false;
  }
  if (e.surface) release_native_surface(std::exchange(e.surface, 0));
  if (auto input = std::exchange(e.input, nullptr)) input->close();
  e.persistent = nullptr;
  e.output = nullptr;
  const int64_t now = clock::monotonic_nanos();
  if (e.resumed_at != 0) e.recorded_nanos += now - e.resumed_at;
  if (e.paused_at != 0) e.paused_nanos += now - e.paused_at;
  e.resumed_at = e.paused_at = 0;
  return good;
}

// prepareInternal: the encoders, and the microphone's input.
int32_t prepare_recording(Runtime& rt, Entry& e) {
  if (!e.output) return kInvalidOperation;
  if (e.video_source < 0 && e.audio_source < 0) return kInvalidOperation;
  std::shared_ptr<VideoInput> input;
  if (e.video_source >= 0) {
    if (e.video_source != kVideoSurface && e.settings.frame_rate < 0) {
      try {
        e.settings.frame_rate = int32_t(rt.call_static(kLegacyCamera, "frameRate", "()I", {}));
      } catch (const rt::JavaThrow&) {  // no camera: it is told when it starts
      }
    }
    if (e.video_source == kVideoSurface) input = e.persistent;
    if (!input) {
      e.input = input = VideoInput::create();
      e.surface = consumer_surface(input);
    }
  }
  std::string error;
  std::unique_ptr<Recording> recording;
  // An encoder is tried before it is first used.
  rt.run_blocking([&] { recording = Recording::create(e.settings, e.audio_source >= 0, input, &error); });
  if (!recording) {
    log::error(kTag, error);
    return kUnknownError;
  }
  if (recording->has_sound()) {
    InputRequest request;
    request.attribution = e.attribution.get();
    request.source = e.audio_source;
    const bool of_source = e.audio_source == kVoiceCommunication || e.audio_source == kCamcorder;
    if (e.privacy >= 0 && (e.audio_source == kRemoteSubmix || e.audio_source == kFmTuner ||
                           (e.audio_source >= kVoiceUplink && e.audio_source <= kVoiceCall))) {
      log::error(kTag, "Cannot request private capture with source: " + std::to_string(e.audio_source));
      return kUnknownError;
    }
    if (e.privacy < 0 ? of_source : e.privacy != 0) request.flags = kFlagCapturePrivate;
    audio::RecordParams p = recording->sound_params();
    request.sample_rate = p.sample_rate;
    request.channel_mask = p.channels == 2 ? 12 : 16;  // CHANNEL_IN_STEREO, CHANNEL_IN_MONO
    request.format = p.format;
    if (input_open(rt, request, e.client) != kInputOk) {
      log::error(kTag, "audio source is not initialized");
      return kUnknownError;
    }
    e.has_client = e.recorded_sound = true;
    p.port = e.client.port;
    recording->set_sound(std::make_unique<audio::Record>(p));
  }
  e.recording = std::move(recording);
  return kOk;
}

int32_t start_recording(Runtime& rt, const std::shared_ptr<Entry>& shared) {
  Entry& e = *shared;
  if (!e.output) return kInvalidOperation;
  if (e.video_source != kVideoSurface) {
    if (const int32_t status = prepare_recording(rt, e); status != kOk) return status;
  }
  if (!e.recording) return kUnknownError;
  if (e.has_client) {
    if (input_start(rt, e.client) != kInputOk) return kUnknownError;
    e.client_started = true;
  }
  if (e.video_source >= 0 && e.video_source != kVideoSurface && !start_camera(rt, e)) {
    log::error(kTag, "the camera does not record");
    return kUnknownError;
  }
  const std::string release = system_property("ro.build.version.release").value_or(std::string());
  bool started = false;
  auto notify = listener(rt, shared);
  rt.run_blocking([&] { started = e.recording->start(std::move(e.output), release, std::move(notify)); });
  if (!started) return kUnknownError;
  if (e.has_client) input_started(rt, e.client);
  e.recorded_nanos = e.paused_nanos = 0;
  e.pauses = 0;
  e.resumed_at = clock::monotonic_nanos();
  return kOk;
}

// The state after a call to the recorder: a failure is fatal.
int32_t after(Entry& e, int32_t status) {
  if (status != kOk) e.state = State::kError;
  return status;
}

void clean_up(Entry& e) {
  e.audio_source_set = e.video_source_set = e.audio_encoder_set = e.video_encoder_set = e.output_set = false;
}

void reset(Runtime& rt, Entry& e) {
  clean_up(e);
  finish(rt, e);
  e.settings = {};
  e.audio_source = e.privacy = -1;
  e.video_source = kNoVideoSource;
  e.camera = {};
  e.preview = {};
  e.recorded_sound = false;
  e.recorded_nanos = e.paused_nanos = 0;
  e.pauses = 0;
  e.state = State::kIdle;
}

// --- mediarecorder.cpp ---

// Where the recording goes: the file behind the application's descriptor, which it may close. The recording's threads write
// and let go of it without the runtime's lock, which guards the table of descriptors: the table is not used. A pipe or a
// socket takes what follows what it has, which is all an ADTS file asks for.
class RecordedFile final : public media::MuxerSink {
 public:
  explicit RecordedFile(std::shared_ptr<vfs::OpenFile> file) : file_(std::move(file)) {}
  bool write_at(uint64_t offset, std::span<const uint8_t> data) override {
    const bool stream = !file_->seekable();
    try {
      while (!data.empty()) {
        if (stream && offset != streamed_) return false;
        const size_t n = file_->write(offset, data);
        if (n == 0) return false;
        offset += n;
        streamed_ += n;
        data = data.subspan(n);
      }
    } catch (const vfs::VfsError& e) {
      log::error(kTag, "write failed: errno " + std::to_string(e.err));
      return false;
    }
    return true;
  }

 private:
  std::shared_ptr<vfs::OpenFile> file_;
  uint64_t streamed_ = 0;
};

// The descriptor the application gives, emptied.
int32_t open_output(int32_t fd, std::unique_ptr<media::MuxerSink>& out) {
  try {
    if ((libcore_vfs().open_flags(fd) & 3) == 0) {
      log::error(kTag, "File descriptor is not in read-write mode or write-only mode");
      return kBadValue;
    }
    out = std::make_unique<RecordedFile>(libcore_vfs().open_file(fd));
  } catch (const vfs::VfsError&) {
    return kBadValue;
  }
  try {
    libcore_vfs().ftruncate(fd, 0);
  } catch (const vfs::VfsError&) {  // a pipe, a socket: StagefrightRecorder::setOutputFile does not look at it
  }
  return kOk;
}

uint64_t setup(Runtime& rt, NativeArgs& a) {
  const Handle thiz = a.h(0), weak = a.h(1), parcel = a.h(3);
  rt.nonnull(a.h(2), "packageName");
  auto e = std::make_shared<Entry>();
  e->weak_this = rt::GlobalRef(rt, weak);
  if (parcel != kNull) {
    // The caller recycles its own.
    e->attribution = rt::GlobalRef(rt, Handle(rt.call_static("Landroid/os/Parcel;", "obtain", "()Landroid/os/Parcel;", {})));
    const auto size = uint32_t(rt.call_virtual(parcel, "dataSize", "()I"));
    rt.call_virtual(e->attribution.get(), "appendFrom", "(Landroid/os/Parcel;II)V", {parcel, 0u, size});
  }
  set_native_context(rt, thiz, recorders().add(std::move(e)));
  return 0;
}

uint64_t release(Runtime& rt, NativeArgs& a) {
  const int64_t handle = native_context(rt, a.h(0));
  if (!recorders().get(handle)) return 0;
  {
    Call e(rt, a.h(0), true);
    if (e->released) return 0;  // by another thread meanwhile
    e->released = true;
    set_native_context(rt, a.h(0), 0);
    finish(rt, *e);
    e->state = State::kError;
    if (e->attribution.get() != kNull) rt.call_virtual(e->attribution.get(), "recycle", "()V");
    e->attribution = {};
    e->weak_this = {};
    e->camera = {};
    e->preview = {};
  }
  recorders().remove(handle);
  return 0;
}

uint64_t set_video_source(Runtime& rt, NativeArgs& a) {
  const int32_t source = a.i32(1);
  if (source < 0 || source >= kVideoSourceEnd) rt.throw_new(kIllegalArgument, "Invalid video source");
  Call e(rt, a.h(0));
  const auto set = [&]() -> int32_t {
    if (e->video_source_set) return kInvalidOperation;
    if (e->state == State::kIdle) e->state = State::kInitialized;
    if (e->state != State::kInitialized) return kInvalidOperation;
    if (source != kVideoSurface && !input_allowed(rt, e->attribution.get(), "android.permission.CAMERA")) {
      log::error(kTag, "Request requires android.permission.CAMERA");
      return after(*e, kPermissionDenied);
    }
    e->video_source = source;
    e->video_source_set = true;
    return kOk;
  };
  check(rt, set(), kRuntimeException, "setVideoSource failed.");
  return 0;
}

uint64_t set_audio_source(Runtime& rt, NativeArgs& a) {
  const int32_t source = a.i32(1);
  if (source < 0 || (source >= kAudioSourceEnd && source != kFmTuner)) rt.throw_new(kIllegalArgument, "Invalid audio source");
  Call e(rt, a.h(0));
  const auto set = [&]() -> int32_t {
    if (e->state == State::kIdle) e->state = State::kInitialized;
    if (e->audio_source_set || e->state != State::kInitialized) return kInvalidOperation;
    const auto allowed = [&](const char* permission) { return input_allowed(rt, e->attribution.get(), permission); };
    const bool privileged = source == kFmTuner || source == kRemoteSubmix;
    if (!allowed("android.permission.RECORD_AUDIO") ||
        (privileged && !allowed("android.permission.CAPTURE_AUDIO_OUTPUT") &&
         !allowed(source == kFmTuner ? "android.permission.CAPTURE_TUNER_AUDIO_INPUT" : "android.permission.MODIFY_AUDIO_ROUTING"))) {
      log::error(kTag, "setAudioSource: permission denied");
      return after(*e, kPermissionDenied);
    }
    e->audio_source = source == 0 ? kMic : source;
    e->privacy = -1;
    e->audio_source_set = true;
    return kOk;
  };
  check(rt, set(), kRuntimeException, "setAudioSource failed.");
  return 0;
}

uint64_t set_output_file(Runtime& rt, NativeArgs& a) {
  if (a.h(1) == kNull) rt.throw_new(kIllegalArgument, "");
  const int32_t fd = fd_of(rt, a.h(1));
  Call e(rt, a.h(0));
  if (e->output_set || e->state != State::kConfigured) check(rt, kInvalidOperation, kIoException, "");
  check(rt, open_output(fd, e->output), kIoException, "setOutputFile failed.");
  e->output_set = true;
  return 0;
}

uint64_t set_next_output_file(Runtime& rt, NativeArgs& a) {
  if (a.h(1) == kNull) rt.throw_new(kIllegalArgument, "");
  const int32_t fd = fd_of(rt, a.h(1));
  Call e(rt, a.h(0));
  // Only for MP4, once there is a writer.
  if (e->settings.output_format != media::kRecordMpeg4 || !e->recording) check(rt, kInvalidOperation, kIoException, "");
  std::unique_ptr<media::MuxerSink> next;
  check(rt, open_output(fd, next), kIoException, "setOutputFile failed.");
  bool taken = false;
  rt.run_blocking([&] { taken = e->recording->set_next_file(std::move(next)); });
  check(rt, taken ? kOk : kInvalidOperation, kIoException, "");
  return 0;
}

uint64_t prepare(Runtime& rt, NativeArgs& a) {
  Call e(rt, a.h(0));
  {
    // setPreviewSurface is the camera's: with another source, it changes nothing.
    rt::Object& o = rt.nonnull(a.h(0), "MediaRecorder");
    e->preview = rt::GlobalRef(rt, Handle(o.fields.at(find_field(o.klass, "mSurface", "Landroid/view/Surface;")->slot)));
  }
  const auto run = [&]() -> int32_t {
    if (e->state != State::kConfigured || e->audio_source_set != e->audio_encoder_set || e->video_source_set != e->video_encoder_set) {
      return kInvalidOperation;
    }
    // A recording of anything else is prepared when it starts.
    if (after(*e, e->video_source == kVideoSurface ? prepare_recording(rt, *e) : kOk) != kOk) return kUnknownError;
    e->state = State::kPrepared;
    return kOk;
  };
  check(rt, run(), kIoException, "prepare failed.");
  return 0;
}

uint64_t metrics(Runtime& rt, NativeArgs& a) {
  Call e(rt, a.h(0));
  const media::RecorderSettings& s = e->settings;
  rt::GlobalRef bundle(rt, construct(rt, "Landroid/os/PersistableBundle;", "()V", {}));
  const auto key_of = [&](const char* key) { return rt.new_string_utf8(std::string("android.media.mediarecorder.") + key); };
  const auto put_int = [&](const char* key, int32_t value) {
    rt::GlobalRef k(rt, key_of(key));
    rt.call_virtual(bundle.get(), "putInt", "(Ljava/lang/String;I)V", {k.get(), uint32_t(value)});
  };
  const auto put_wide = [&](const char* key, const char* method, const char* signature, uint64_t bits) {
    rt::GlobalRef k(rt, key_of(key));
    rt.call_virtual(bundle.get(), method, signature, {k.get(), uint32_t(bits), uint32_t(bits >> 32)});
  };
  {
    rt::GlobalRef k(rt, key_of("log-session-id")), v(rt, rt.new_string_utf8(s.log_session));
    rt.call_virtual(bundle.get(), "putString", "(Ljava/lang/String;Ljava/lang/String;)V", {k.get(), v.get()});
  }
  put_int("height", s.height);
  put_int("width", s.width);
  put_int("frame-rate", s.frame_rate);
  put_int("video-bitrate", s.video_bitrate);
  put_int("audio-samplerate", s.sample_rate);
  put_int("audio-channels", s.channels);
  put_int("audio-bitrate", s.audio_bitrate);
  put_int("video-iframe-interval", s.key_interval_s);
  if (s.movie_time_scale != -1) put_int("movie-timescale", s.movie_time_scale);
  if (s.audio_time_scale != -1) put_int("audio-timescale", s.audio_time_scale);
  if (s.video_time_scale != -1) put_int("video-timescale", s.video_time_scale);
  put_int("video-encoder-profile", s.video_profile);
  put_int("video-encoder-level", s.video_level);
  put_int("capture-fpsenable", s.capture_fps_enabled ? 1 : 0);
  put_wide("capture-fps", "putDouble", "(Ljava/lang/String;D)V", std::bit_cast<uint64_t>(s.capture_fps));
  put_int("rotation", s.rotation);
  put_wide("durationMs", "putLong", "(Ljava/lang/String;J)V", uint64_t((e->recorded_nanos + 500000) / 1000000));
  if (e->pauses != 0) {
    put_wide("pausedMs", "putLong", "(Ljava/lang/String;J)V", uint64_t((e->paused_nanos + 500000) / 1000000));
    put_int("NPauses", e->pauses);
  }
  return rt::ret_obj(bundle.get());
}

// A native that gives the recorder parameters, with the message of its failure.
void set_parameters(Runtime& rt, Handle thiz, const std::string& text, const char* message) {
  Call e(rt, thiz);
  const bool refused = e->state == State::kPrepared || e->state == State::kRecording || e->state == State::kError;
  check(rt, refused ? kInvalidOperation : e->settings.set_parameters(text), kRuntimeException, message);
}

}  // namespace

void register_framework_media_recorder(rt::NativeRegistry& r) {
  const char* c = kClass;
  r.bind(c, "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(c, "native_setup", "(Ljava/lang/Object;Ljava/lang/String;Landroid/os/Parcel;)V", setup);
  r.bind(c, "native_release", "()V", release);
  r.bind(c, "native_finalize", "()V", release);
  r.bind(c, "native_reset", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    reset(rt, *e);
    return 0;
  });

  r.bind(c, "setCamera", "(Landroid/hardware/Camera;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == kNull) rt.throw_new("Ljava/lang/NullPointerException;", "camera object is a NULL pointer");
    rt::GlobalRef camera(rt, Handle(rt.call_static(kLegacyCamera, "of", "(Landroid/hardware/Camera;)Laa/host/LegacyCamera;", {a.h(1)})));
    Call e(rt, a.h(0));
    if (e->state != State::kIdle) check(rt, kInvalidOperation, kRuntimeException, "");
    e->camera = std::move(camera);
    return 0;
  });
  r.bind(c, "setVideoSource", "(I)V", set_video_source);
  r.bind(c, "setAudioSource", "(I)V", set_audio_source);
  r.bind(c, "setPrivacySensitive", "(Z)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (e->state != State::kInitialized || !e->audio_source_set) check(rt, kInvalidOperation, kRuntimeException, "");
    e->privacy = a.z(1) ? 1 : 0;
    return 0;
  });
  r.bind(c, "isPrivacySensitive", "()Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (e->state != State::kInitialized || !e->audio_source_set) check(rt, kInvalidOperation, kRuntimeException, "");
    const bool of_source = e->audio_source == kVoiceCommunication || e->audio_source == kCamcorder;
    return rt::ret_bool(e->privacy < 0 ? of_source : e->privacy != 0);
  });
  r.bind(c, "setOutputFormat", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t format = a.i32(1);
    if (format < 0 || format >= media::kRecordFormatEnd) rt.throw_new(kIllegalArgument, "Invalid output format");
    Call e(rt, a.h(0));
    // Formats 3 to 6 are of sound alone.
    if (e->state != State::kInitialized || (e->video_source_set && format >= 3 && format < 7)) {
      check(rt, kInvalidOperation, kRuntimeException, "");
    }
    e->settings.output_format = format == 0 ? media::kRecordThreeGpp : format;
    e->state = State::kConfigured;
    return 0;
  });
  r.bind(c, "setVideoEncoder", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t encoder = a.i32(1);
    if (encoder < 0 || encoder >= media::kRecordVideoEncoderEnd) rt.throw_new(kIllegalArgument, "Invalid video encoder");
    Call e(rt, a.h(0));
    if (!e->video_source_set || e->video_encoder_set || e->state != State::kConfigured) check(rt, kInvalidOperation, kRuntimeException, "");
    e->settings.video_encoder = encoder;
    e->video_encoder_set = true;
    return 0;
  });
  r.bind(c, "setAudioEncoder", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t encoder = a.i32(1);
    if (encoder < 0 || encoder >= media::kRecordAudioEncoderEnd) rt.throw_new(kIllegalArgument, "Invalid audio encoder");
    Call e(rt, a.h(0));
    if (!e->audio_source_set || e->audio_encoder_set || e->state != State::kConfigured) check(rt, kInvalidOperation, kRuntimeException, "");
    e->settings.audio_encoder = encoder == 0 ? media::kRecordAmrNb : encoder;
    e->audio_encoder_set = true;
    return 0;
  });
  r.bind(c, "setVideoSize", "(II)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (a.i32(1) <= 0 || a.i32(2) <= 0) rt.throw_new(kIllegalArgument, "invalid video size");
    if (e->state != State::kConfigured || !e->video_source_set) check(rt, kInvalidOperation, kRuntimeException, "");
    e->settings.width = a.i32(1);
    e->settings.height = a.i32(2);
    return 0;
  });
  r.bind(c, "setVideoFrameRate", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (a.i32(1) <= 0) rt.throw_new(kIllegalArgument, "invalid frame rate");
    if (e->state != State::kConfigured || !e->video_source_set) check(rt, kInvalidOperation, kRuntimeException, "");
    check(rt, after(*e, a.i32(1) > 1000 ? kBadValue : kOk), kRuntimeException, "setVideoFrameRate failed.");
    e->settings.frame_rate = a.i32(1);
    return 0;
  });
  r.bind(c, "setParameter", "(Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) != kNull) set_parameters(rt, a.h(0), rt.string_utf8(a.h(1)), "setParameter failed.");
    return 0;
  });
  r.bind(c, "setMaxDuration", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    set_parameters(rt, a.h(0), "max-duration=" + std::to_string(a.i32(1)), "setMaxDuration failed.");
    return 0;
  });
  r.bind(c, "setMaxFileSize", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    set_parameters(rt, a.h(0), "max-filesize=" + std::to_string(a.i64(1)), "setMaxFileSize failed.");
    return 0;
  });
  r.bind(c, "_setOutputFile", "(Ljava/io/FileDescriptor;)V", set_output_file);
  r.bind(c, "_setNextOutputFile", "(Ljava/io/FileDescriptor;)V", set_next_output_file);
  r.bind(c, "native_setInputSurface", "(Landroid/view/Surface;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (e->state == State::kPrepared || e->state == State::kRecording) check(rt, kInvalidOperation, kIllegalArgument, "");
    // MediaCodec.PersistentSurface's mPersistentObject; Java has checked the class.
    const rt::Object& o = rt.nonnull(a.h(1), "surface");
    const rt::Field* f = find_field(o.klass, "mPersistentObject", "J");
    const int64_t native = f ? int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32)) : 0;
    auto input = native ? std::dynamic_pointer_cast<VideoInput>(native_surface_consumer(native)) : nullptr;
    if (!input) check(rt, kBadValue, kIllegalArgument, "native_setInputSurface failed.");
    e->persistent = std::move(input);
    return 0;
  });

  r.bind(c, "_prepare", "()V", prepare);
  r.bind(c, "getSurface", "()Landroid/view/Surface;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (!e->surface || !e->recording) rt.throw_new(kIllegalState, "failed to get surface");
    return rt::ret_obj(java_surface(rt, e->surface));
  });
  r.bind(c, "start", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (e->state != State::kPrepared) check(rt, kInvalidOperation, kRuntimeException, "");
    const int32_t status = after(*e, start_recording(rt, e.shared()));
    if (status != kOk) finish(rt, *e);  // the microphone is let go at once
    check(rt, status, kRuntimeException, "start failed.");
    e->state = State::kRecording;
    return 0;
  });
  r.bind(c, "stop", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (e->state != State::kRecording) check(rt, kInvalidOperation, kRuntimeException, "");
    check(rt, after(*e, finish(rt, *e) ? kOk : media::kRecorderUnknownError), kRuntimeException, "stop failed.");
    clean_up(*e);
    e->state = State::kIdle;
    return 0;
  });
  r.bind(c, "pause", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (e->state != State::kRecording) check(rt, kInvalidOperation, kRuntimeException, "");
    if (e->paused_at != 0) return 0;
    rt.run_blocking([&] { e->recording->pause(); });
    e->paused_at = clock::monotonic_nanos();
    e->recorded_nanos += e->paused_at - e->resumed_at;
    e->resumed_at = 0;
    ++e->pauses;
    return 0;
  });
  r.bind(c, "resume", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (e->state != State::kRecording) check(rt, kInvalidOperation, kRuntimeException, "");
    if (e->paused_at == 0) return 0;
    rt.run_blocking([&] { e->recording->resume(); });
    e->resumed_at = clock::monotonic_nanos();
    e->paused_nanos += e->resumed_at - e->paused_at;
    e->paused_at = 0;
    return 0;
  });
  r.bind(c, "getMaxAmplitude", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    if (e->state == State::kError) check(rt, kInvalidOperation, kRuntimeException, "");
    return rt::ret_int(e->recording ? e->recording->max_amplitude() : 0);
  });
  r.bind(c, "native_getMetrics", "()Landroid/os/PersistableBundle;", metrics);

  // The device: the microphone, whatever is asked for.
  r.bind(c, "native_setInputDevice", "(I)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    return rt::ret_bool(true);
  });
  r.bind(c, "native_getRoutedDeviceIds", "()[I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    check(rt, e->recorded_sound ? kOk : kNoInit, kRuntimeException, "getRoutedDeviceIds failed.");
    const Handle ids = rt.new_array("[I", e->client_started ? 1 : 0);
    if (e->client_started) std::memcpy(rt.array(ids, "int[]").data.data(), &e->client.device, 4);
    return rt::ret_obj(ids);
  });
  r.bind(c, "native_enableDeviceCallback", "(Z)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    return 0;
  });
  r.bind(c, "native_getPortId", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    check(rt, e->has_client ? kOk : kNoInit, kRuntimeException, "getPortId failed.");
    return rt::ret_int(e->client.port);
  });

  // As AudioRecord's (framework_audio_record.cpp): no description, direction nor field.
  r.bind(c, "native_getActiveMicrophones", "(Ljava/util/ArrayList;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == kNull) return rt::ret_int(kInputBadValue);
    Call e(rt, a.h(0));
    return rt::ret_int(kInputInvalidOperation);
  });
  const auto no_choice = [](Runtime& rt, NativeArgs& a) -> uint64_t {
    Call e(rt, a.h(0));
    return rt::ret_int(kInputInvalidOperation);
  };
  r.bind(c, "native_setPreferredMicrophoneDirection", "(I)I", no_choice);
  r.bind(c, "native_setPreferredMicrophoneFieldDimension", "(F)I", no_choice);
}

}  // namespace aa::bridge
