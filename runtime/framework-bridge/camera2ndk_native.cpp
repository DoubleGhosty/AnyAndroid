// The manager, the devices and the sessions of libcamera2ndk (the rest: camera2ndk_metadata.cpp), over
// aa.host.NativeCamera, as Android's is over ICameraService and ICameraDeviceUser. After frameworks/av/camera/ndk
// (NdkCameraManager, NdkCameraDevice, NdkCameraCaptureSession and impl/), android-17.0.0_r1.
//
// Locks: a device's, then the runtime's, never the other way round: the callbacks of Java let the runtime's go before
// they take the device's. The application is called back without any, on the looper of its device or of the managers.
//
// Not done: a camera shared by several applications (a system API; ours cannot be), the cameras made of several
// (ours is one), the frames of a zero shutter lag, which come here in the order of all the others.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/log.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/callback_thread.h"
#include "framework-bridge/camera2ndk.h"
#include "framework-bridge/camera_pictures.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/image_planes.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/native_symbols.h"

namespace aa::bridge {

namespace ndk_camera {

namespace {

using rt::Handle;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kTag = "ACameraDevice";
constexpr const char* kJava = "Laa/host/NativeCamera;";
constexpr const char* kJavaMetadata = "Landroid/hardware/camera2/impl/CameraMetadataNative;";
// ICameraService.ERROR_*, and that of an exception which is not one of them.
enum ServiceError { kPermission = 1, kAlreadyExists = 2, kIllegalArgument = 3, kGone = 4, kServiceDisabled = 6, kCameraInUse = 7,
                    kMaxCameras = 8, kDeprecatedHal = 9, kInvalidCall = 10, kOther = 1000 };
// ICameraDeviceCallbacks.ERROR_CAMERA_*.
constexpr int32_t kCameraDisconnected = 0, kCameraDevice = 1, kCameraService = 2, kCameraRequest = 3, kCameraResult = 4, kCameraBuffer = 5;
constexpr int32_t kStateErrorDevice = 4, kStateErrorService = 5;  // ERROR_CAMERA_DEVICE, ERROR_CAMERA_SERVICE of NdkCameraDevice.h
constexpr int32_t kFailureError = 1;                              // CAPTURE_FAILURE_REASON_ERROR
constexpr int32_t kNoSequence = -1;
constexpr int64_t kNoFrames = -1;

struct Device;
struct Session;
struct Core;

struct IdList {  // ACameraIdList
  int32_t count;
  const char** ids;
};
struct StateCallbacks {  // ACameraDevice_StateCallbacks; what follows is for shared cameras, and old applications have not
  void* context;
  void(AA_SYSV* disconnected)(void*, Device*);
  void(AA_SYSV* error)(void*, Device*, int32_t);
};
struct SessionCallbacks {  // ACameraCaptureSession_stateCallbacks
  using Call = void(AA_SYSV*)(void*, Session*);
  void* context;
  Call closed, ready, active;
};
struct Failure {  // ACameraCaptureFailure
  int64_t frame;
  int32_t reason, sequence;
  bool captured;
};
struct LogicalFailure {  // ALogicalCameraCaptureFailure
  Failure failure;
  const char* physical;
};
// The four structs of capture callbacks, which have the same places: `started` has the number of the frame too in a V2,
// `completed` and `failed` what is of the physical cameras in a logical one.
struct CaptureCallbacks {
  void* context;
  union {
    void(AA_SYSV* started)(void*, Session*, const Request*, int64_t);
    void(AA_SYSV* started2)(void*, Session*, const Request*, int64_t, int64_t);
  };
  void(AA_SYSV* progressed)(void*, Session*, Request*, const Metadata*);
  union {
    void(AA_SYSV* completed)(void*, Session*, Request*, const Metadata*);
    void(AA_SYSV* logical_completed)(void*, Session*, Request*, const Metadata*, size_t, const char**, const Metadata**);
  };
  union {
    void(AA_SYSV* failed)(void*, Session*, Request*, Failure*);
    void(AA_SYSV* logical_failed)(void*, Session*, Request*, LogicalFailure*);
  };
  void(AA_SYSV* ended)(void*, Session*, int32_t, int64_t);
  void(AA_SYSV* aborted)(void*, Session*, int32_t);
  void(AA_SYSV* lost)(void*, Session*, Request*, void* window, int64_t);
};
static_assert(sizeof(CaptureCallbacks) == 64 && sizeof(Failure) == 24 && sizeof(LogicalFailure) == 32);

struct Output {  // ACaptureSessionOutput
  void* window;
  bool shared = false;
  std::string physical;
  std::set<void*> others;
  bool operator<(const Output& o) const {
    return std::tie(window, shared, physical, others) < std::tie(o.window, o.shared, o.physical, o.others);
  }
};
struct Container {  // ACaptureSessionOutputContainer
  std::set<Output> outputs;
};

// What a method of NativeCamera answered.
struct Answer {
  int32_t error = kOther;  // 0: none
  int64_t value = 0;
  explicit operator bool() const { return error == 0; }
};
Answer answer_of(int64_t v) {
  const int64_t error = v < 0 ? v - INT64_MIN : INT64_MAX;
  return error <= kOther ? Answer{int32_t(error), 0} : Answer{0, v};
}

std::vector<uint32_t> words(std::initializer_list<int64_t> longs) {
  std::vector<uint32_t> w;
  for (const int64_t v : longs) w.insert(w.end(), {uint32_t(uint64_t(v)), uint32_t(uint64_t(v) >> 32)});
  return w;
}

// Java's metadata, with these values; and those of one that Java filled.
rt::GlobalRef java_metadata(Runtime& rt, CameraMetadata values = {}) {
  rt::GlobalRef m(rt, construct(rt, kJavaMetadata, "()V", {}));
  if (CameraMetadata* data = java_camera_metadata(image_long(rt, m.get(), "mMetadataPtr"))) *data = std::move(values);
  return m;
}
CameraMetadata values_of(Runtime& rt, const rt::GlobalRef& m) {
  const CameraMetadata* data = java_camera_metadata(image_long(rt, m.get(), "mMetadataPtr"));
  return data ? *data : CameraMetadata{};
}

template <typename T>
Handle java_array(Runtime& rt, const char* type, const std::vector<T>& values) {
  const Handle h = rt.new_array(type, int32_t(values.size()));
  if (!values.empty()) std::memcpy(rt.array(h, type).data.data(), values.data(), values.size() * sizeof(T));
  return h;
}

// --- ACameraCaptureSession, CameraDevice ---

// Its end calls onClosed: whoever may have the last reference lets it go without the lock of the device.
struct Session : std::enable_shared_from_this<Session> {
  Session(const std::shared_ptr<Core>& c, const SessionCallbacks& cbs) : core(c), callbacks(cbs) {}
  ~Session();
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  std::shared_ptr<Core> open_core() const;  // null once the device is closed

  const std::weak_ptr<Core> core;
  const SessionCallbacks callbacks;
  std::atomic<bool> closed{false}, closed_by_app{false};
  // onWindowPrepared; with the lock of the device.
  void* prepared_context = nullptr;
  void(AA_SYSV* prepared)(void*, void* window, Session*) = nullptr;
  std::shared_ptr<Session> self;  // the application's, until ACameraCaptureSession_close
};

struct Holder {  // CallbackHolder
  std::shared_ptr<Session> session;
  std::vector<std::shared_ptr<const Request>> requests;
  bool second = false, logical = false;
  CaptureCallbacks callbacks{};
};

struct Core : std::enable_shared_from_this<Core> {
  Core(std::string i, const StateCallbacks& cbs, const CameraMetadata& characteristics, Device* d)
      : id(std::move(i)), callbacks(cbs), device(d) {
    const auto it = characteristics.entries.find(camera_tag_of("android.lens.info.shadingMapSize").value_or(0));
    if (it != characteristics.entries.end() && it->second.type == 1 && it->second.count() == 2) {
      std::memcpy(shading_map, it->second.bytes.data(), sizeof(shading_map));
    }
  }

  Answer call(const char* name, const char* sig, const std::function<std::vector<uint32_t>(Runtime&)>& args = {}) {
    Answer a;
    with_native_runtime([&](Runtime& rt) {
      a = answer_of(int64_t(rt.call_virtual(java.get(), name, sig, args ? args(rt) : std::vector<uint32_t>{})));
    });
    return a;
  }
  Answer call(const char* name, int32_t argument) {
    return call(name, "(I)J", [&](Runtime&) { return std::vector<uint32_t>{uint32_t(argument)}; });
  }

  // openCamera; the service's error.
  Answer open();
  void close();

  // --- With the lock ---

  int32_t check() const {  // checkCameraClosedOrErrorLocked
    if (closing) return kDisconnected;
    return failure;
  }

  // On the looper, which has the last word on the session.
  void post(std::shared_ptr<Session> session, std::function<void(Session*)> event) {
    looper->post([session = std::move(session), event = std::move(event)] { event(session.get()); });
  }
  void drop(std::shared_ptr<Session> session) {
    if (session) post(std::move(session), [](Session*) {});
  }
  void tell_state(std::shared_ptr<Session> session, SessionCallbacks::Call tell) {
    post(std::move(session), [tell](Session* s) {
      if (tell) tell(s->callbacks.context, s);
    });
  }
  // On the looper, with a copy of the request of a callback.
  void tell_request(const Holder& h, int32_t burst, std::function<void(Session*, const CaptureCallbacks&, Request*)> event) {
    post(h.session, [request = h.requests[size_t(burst)], cbs = h.callbacks, event = std::move(event)](Session* s) {
      Request copy(*request);
      event(s, cbs, &copy);
    });
  }

  int32_t stop_repeating();
  int32_t flush(const std::shared_ptr<Session>& session);
  int32_t wait_until_idle();
  int32_t configure(const Container& container, const Request* parameters);
  int32_t submit(const std::shared_ptr<Session>& session, const CaptureCallbacks* cbs, bool second, bool logical, int32_t count,
                 Request** requests, int32_t* sequence, bool is_repeating);
  bool give_output(const Output& o, bool all);  // addOutput; false: not a window of ours
  int32_t stream_of(void* window) const {
    for (const auto& [stream, o] : configured) {
      if (o.window == window) return stream;
    }
    return -1;
  }
  int32_t update_output(const Output& o);
  int32_t prepare(void* window);
  void session_ended(Session* s);

  void check_repeating_complete(int32_t sequence, int64_t last);
  void check_complete();
  void remove_completed(int64_t completed_regular);
  void send_complete(int32_t sequence, int64_t last);
  void frame_done(int64_t frame, bool error);
  void capture_error(int32_t code, int32_t sequence, int32_t burst, int64_t frame, int32_t stream);
  Holder* holder_of(int32_t sequence, int32_t burst);

  // --- From NativeCamera; they take the lock ---

  void on_error(int32_t code, int32_t sequence, int32_t burst, int64_t frame, int32_t stream);
  void on_idle();
  void on_started(int32_t sequence, int32_t burst, int64_t frame, int64_t completed_regular, int64_t when);
  void on_result(int32_t sequence, int32_t burst, int64_t frame, CameraMetadata values);
  void on_prepared(int32_t stream);
  void on_repeating_error(int64_t last, int32_t sequence);

  const std::string id;
  const StateCallbacks callbacks;
  Device* const device;  // the application's pointer, only given back to it
  const std::shared_ptr<CallbackThread> looper = std::make_shared<CallbackThread>();

  std::mutex lock;
  std::atomic<bool> closing{false};
  rt::GlobalRef java;  // aa.host.NativeCamera; touched with the runtime's lock
  int64_t handle = 0;  // what it knows us by
  int32_t shading_map[2] = {0, 0};
  int32_t failure = kOk;  // mError
  bool idle = true, flushing = false;
  std::weak_ptr<Session> current;
  Session* current_id = nullptr;
  std::shared_ptr<Session> busy;
  std::map<int32_t, Output> configured;  // by stream
  int32_t repeating = kNoSequence;
  std::map<int32_t, Holder> holders;  // by sequence
  struct Last {
    int64_t frame;
    bool sequence_completed = false, inflight_completed = false;
  };
  std::map<int32_t, Last> lasts;  // by sequence
  int64_t completed = kNoFrames;  // FrameNumberTracker
  std::set<int64_t> future_errors;
};

struct Device {  // ACameraDevice
  std::shared_ptr<Core> core;
};

HandleTable<std::weak_ptr<Core>>& cores() {
  static auto* t = new HandleTable<std::weak_ptr<Core>>(0x115A);  // never destroyed
  return *t;
}

std::shared_ptr<Core> Session::open_core() const {
  std::shared_ptr<Core> c = core.lock();
  return c && !c->closing ? c : nullptr;
}

Session::~Session() {
  if (const auto c = open_core()) {
    std::lock_guard<std::mutex> guard(c->lock);
    c->session_ended(this);
  }
  if (callbacks.closed) callbacks.closed(callbacks.context, this);
}

Answer Core::open() {
  std::lock_guard<std::mutex> guard(lock);  // a callback waits until we are ready
  handle = cores().add(std::make_shared<std::weak_ptr<Core>>(weak_from_this()));
  with_native_runtime([&](Runtime& rt) { java = rt::GlobalRef(rt, construct(rt, kJava, "(J)V", words({handle}))); });
  return call("open", "(Ljava/lang/String;)J", [&](Runtime& rt) { return std::vector<uint32_t>{uint32_t(rt.new_string_utf8(id))}; });
}

void Core::close() {
  std::shared_ptr<Session> last;
  std::map<int32_t, Holder> gone;
  {
    std::lock_guard<std::mutex> guard(lock);
    last = current.lock();
    if (!closing.exchange(true)) {
      call("close", "()J");
      with_native_runtime([&](Runtime&) { java = rt::GlobalRef(); });
      cores().remove(handle);
    }
    if (last) last->closed = true;
    current.reset();
    current_id = nullptr;
  }
  looper->stop();
  std::shared_ptr<Session> was_busy;
  std::lock_guard<std::mutex> guard(lock);  // let go before the sessions end
  gone.swap(holders);
  was_busy.swap(busy);
}

int32_t Core::stop_repeating() {
  if (const int32_t status = check()) return status;
  if (repeating == kNoSequence) return kOk;
  const int32_t sequence = std::exchange(repeating, kNoSequence);
  const Answer last = call("cancelRequest", sequence);
  if (last.error == kIllegalArgument) return kOk;  // already stopped
  if (!last) return kErrorUnknown;
  check_repeating_complete(sequence, last.value);
  return kOk;
}

int32_t Core::flush(const std::shared_ptr<Session>& session) {
  if (const int32_t status = check()) return status;
  if (current_id != session.get()) return kInvalidOperation;
  if (flushing) return kOk;
  flushing = true;
  // There is always an onReady after an onActive.
  tell_state(session, session->callbacks.active);
  if (idle) {
    tell_state(session, session->callbacks.ready);
    flushing = false;
    return kOk;
  }
  const Answer last = call("flush", "()J");
  if (!last) return kErrorUnknown;
  if (repeating != kNoSequence) check_repeating_complete(repeating, last.value);
  return kOk;
}

int32_t Core::wait_until_idle() {
  if (const int32_t status = check()) return status;
  if (repeating != kNoSequence) return kInvalidOperation;
  return call("waitUntilIdle", "()J") ? kOk : kErrorUnknown;
}

bool Core::give_output(const Output& o, bool all) {
  std::vector<int64_t> surfaces{native_window_surface(o.window)};
  if (all) {
    for (void* window : o.others) surfaces.push_back(native_window_surface(window));
  }
  if (std::find(surfaces.begin(), surfaces.end(), 0) != surfaces.end()) return false;
  return bool(call("addOutput", "([JZLjava/lang/String;)J", [&](Runtime& rt) {
    const rt::GlobalRef array(rt, java_array(rt, "[J", surfaces));
    const Handle physical = rt.new_string_utf8(o.physical);
    return std::vector<uint32_t>{uint32_t(array.get()), o.shared, uint32_t(physical)};
  }));
}

int32_t Core::configure(const Container& container, const Request* parameters) {
  if (const int32_t status = check()) return status;
  // A stream is made for the window of its output only: the others come with updateSharedOutput.
  std::set<Output> wanted;
  for (Output o : container.outputs) {
    if (!native_window_surface(o.window)) return kInvalidParameter;
    o.others.clear();
    wanted.insert(std::move(o));
  }
  std::vector<int32_t> unwanted;
  for (const auto& [stream, o] : configured) {
    if (!wanted.erase(o)) unwanted.push_back(stream);
  }
  if (const int32_t status = stop_repeating()) return status;
  if (const int32_t status = wait_until_idle()) return status;
  // onReady for the session that is replaced.
  if (!idle && !current.expired()) {
    if (busy.get() != current_id) return failure = kErrorDevice;
    const auto call_ready = busy->callbacks.ready;
    tell_state(std::move(busy), call_ready);
    busy = nullptr;
  }
  idle = true;

  if (!call("beginConfigure", "()J")) return kErrorUnknown;
  for (const int32_t stream : unwanted) {
    if (!call("deleteStream", stream)) return kErrorUnknown;
    configured.erase(stream);
  }
  for (const Output& o : wanted) {
    const Answer stream = give_output(o, false) ? call("createStream", "()J") : Answer{};
    call("forgetOutputs", "()J");
    if (!stream) return kErrorUnknown;
    configured.emplace(int32_t(stream.value), o);
  }
  const Answer end = call("endConfigure", "(Landroid/hardware/camera2/impl/CameraMetadataNative;)J", [&](Runtime& rt) {
    return std::vector<uint32_t>{uint32_t(java_metadata(rt, parameters ? parameters->settings.copy() : CameraMetadata{}).get())};
  });
  if (end.error == kIllegalArgument) return kConfigureFail;
  return end ? kOk : kErrorUnknown;
}

int32_t Core::submit(const std::shared_ptr<Session>& session, const CaptureCallbacks* cbs, bool second, bool logical, int32_t count,
                     Request** requests, int32_t* sequence, bool is_repeating) {
  if (const int32_t status = check()) return status;
  Holder holder;
  struct Places {
    std::vector<int32_t> streams, surfaces;
  };
  std::vector<Places> places;
  for (int32_t i = 0; i < count; ++i) {
    if (!requests[i]) return invalid("submitRequests");
    auto request = std::make_shared<Request>(*requests[i]);
    Places p;
    for (void* window : request->targets) {
      bool found = false;
      for (const auto& [stream, o] : configured) {
        const auto other = o.others.find(window);
        if (o.window != window && other == o.others.end()) continue;
        p.streams.push_back(stream);
        p.surfaces.push_back(o.window == window ? 0 : 1 + int32_t(std::distance(o.others.begin(), other)));
        found = true;
        break;
      }
      if (!found) {  // Android goes on, and falls on the request it has not made
        log::error(kTag, "Unconfigured output target in capture request!");
        return kInvalidParameter;
      }
    }
    if (p.streams.empty()) {
      log::error(kTag, "Capture request without output target cannot be submitted!");
      return kInvalidParameter;
    }
    places.push_back(std::move(p));
    holder.requests.push_back(std::move(request));
  }
  if (is_repeating) {
    if (const int32_t status = stop_repeating()) return status;
  }
  for (size_t i = 0; i < places.size(); ++i) {
    call("addRequest", "(Landroid/hardware/camera2/impl/CameraMetadataNative;[I[I)J", [&](Runtime& rt) {
      const rt::GlobalRef settings = java_metadata(rt, holder.requests[i]->settings.copy());
      const rt::GlobalRef streams(rt, java_array(rt, "[I", places[i].streams));
      const Handle surfaces = java_array(rt, "[I", places[i].surfaces);
      return std::vector<uint32_t>{uint32_t(settings.get()), uint32_t(streams.get()), uint32_t(surfaces)};
    });
  }
  const Answer submitted = call("submit", "(Z)J", [&](Runtime&) { return std::vector<uint32_t>{is_repeating}; });
  if (!submitted) return kErrorUnknown;
  const int32_t id_given = int32_t(submitted.value);
  holder.session = session;
  holder.second = second;
  holder.logical = logical;
  if (cbs) holder.callbacks = *cbs;
  holders.emplace(id_given, std::move(holder));
  if (is_repeating) {
    repeating = id_given;
  } else {
    lasts.emplace(id_given, Last{call("lastFrame", "()J").value});
  }
  if (idle) tell_state(session, session->callbacks.active);
  idle = false;
  if (busy != session) drop(std::exchange(busy, session));
  if (sequence) *sequence = id_given;
  return kOk;
}

int32_t Core::update_output(const Output& o) {
  if (const int32_t status = check()) return status;
  if (!o.shared) return kInvalidOperation;
  const int32_t stream = stream_of(o.window);
  if (stream < 0) return kInvalidParameter;
  const Answer done = give_output(o, true) ? call("updateStream", stream) : Answer{kIllegalArgument, 0};
  call("forgetOutputs", "()J");
  if (done) {
    configured[stream] = o;
    return kOk;
  }
  return done.error == kInvalidCall ? kInvalidOperation : done.error == kAlreadyExists || done.error == kIllegalArgument ? kInvalidParameter : kErrorUnknown;
}

int32_t Core::prepare(void* window) {
  if (const int32_t status = check()) return status;
  const int32_t stream = stream_of(window);
  if (stream < 0) return kInvalidParameter;
  const Answer done = call("prepare", stream);
  return done ? kOk : done.error == kInvalidCall ? kInvalidOperation : done.error == kIllegalArgument ? kInvalidParameter : kErrorUnknown;
}

// notifySessionEndOfLifeLocked: without another session, nothing stays configured.
void Core::session_ended(Session* s) {
  if (closing || current_id != s) return;
  current_id = nullptr;
  current.reset();
  if (!s->closed) {
    log::error(kTag, "Error: unclosed session reaches end of life!");
    failure = kErrorDevice;
    return;
  }
  if (const int32_t status = configure({}, nullptr)) {
    log::error(kTag, "Unconfigure stream failed. Device might still be configured! ret " + std::to_string(status));
  }
}

// --- the sequences ---

void Core::check_repeating_complete(int32_t sequence, int64_t last) {
  if (last != kNoFrames) {
    lasts.emplace(sequence, Last{last});
    check_complete();
    return;
  }
  const auto it = holders.find(sequence);
  if (it == holders.end()) return;
  const CaptureCallbacks cbs = it->second.callbacks;
  post(std::move(it->second.session), [cbs, sequence](Session* s) {
    if (cbs.aborted) cbs.aborted(cbs.context, s, sequence);
  });
  holders.erase(it);
}

void Core::check_complete() {
  for (auto it = lasts.begin(); it != lasts.end();) {
    if (it->second.frame <= completed) it->second.sequence_completed = true;
    if (it->second.sequence_completed && it->second.inflight_completed) {
      send_complete(it->first, it->second.frame);
      it = lasts.erase(it);
    } else {
      ++it;
    }
  }
}

void Core::remove_completed(int64_t completed_regular) {
  for (auto it = lasts.begin(); it != lasts.end();) {
    if (it->second.frame <= completed_regular) {
      if (it->second.sequence_completed) {
        send_complete(it->first, it->second.frame);
        it = lasts.erase(it);
        continue;
      }
      it->second.inflight_completed = true;
    }
    ++it;
  }
}

void Core::send_complete(int32_t sequence, int64_t last) {
  const auto it = holders.find(sequence);
  if (it == holders.end()) return;
  const CaptureCallbacks cbs = it->second.callbacks;
  post(std::move(it->second.session), [cbs, sequence, last](Session* s) {
    if (cbs.ended) cbs.ended(cbs.context, s, sequence, last);
  });
  holders.erase(it);
}

void Core::frame_done(int64_t frame, bool error) {
  if (error) {
    future_errors.insert(frame);
  } else if (frame >= completed) {
    completed = frame;
  }
  while (!future_errors.empty() && *future_errors.begin() <= completed + 1) {
    completed = std::max(completed, *future_errors.begin());
    future_errors.erase(future_errors.begin());
  }
}

Holder* Core::holder_of(int32_t sequence, int32_t burst) {
  const auto it = holders.find(sequence);
  if (it == holders.end()) return nullptr;
  if (burst < 0 || size_t(burst) >= it->second.requests.size()) {
    failure = kErrorService;
    return nullptr;
  }
  return &it->second;
}

void Core::capture_error(int32_t code, int32_t sequence, int32_t burst, int64_t frame, int32_t stream) {
  Holder* h = holder_of(sequence, burst);
  if (!h) {
    failure = kErrorService;
    return;
  }
  if (code == kCameraBuffer) {
    const auto it = configured.find(stream);
    if (it == configured.end()) {
      failure = kErrorService;
      return;
    }
    for (void* window : h->requests[size_t(burst)]->targets) {
      if (window != it->second.window && !it->second.others.count(window)) continue;
      tell_request(*h, burst, [window, frame](Session* s, const CaptureCallbacks& c, Request* r) {
        if (c.lost) c.lost(c.context, s, r, window, frame);
      });
    }
    return;
  }
  const LogicalFailure why{{frame, kFailureError, sequence, code == kCameraResult}, nullptr};
  tell_request(*h, burst, [why, logical = h->logical](Session* s, const CaptureCallbacks& c, Request* r) {
    LogicalFailure given = why;
    if (logical) {
      if (c.logical_failed) c.logical_failed(c.context, s, r, &given);
    } else if (c.failed) {
      c.failed(c.context, s, r, &given.failure);
    }
  });
  frame_done(frame, true);
  check_complete();
}

// --- ServiceCallback ---

void Core::on_error(int32_t code, int32_t sequence, int32_t burst, int64_t frame, int32_t stream) {
  std::lock_guard<std::mutex> guard(lock);
  if (closing) return;
  if (code == kCameraRequest || code == kCameraResult || code == kCameraBuffer) {
    capture_error(code, sequence, burst, frame, stream);
    return;
  }
  if (code == kCameraDisconnected) {
    if (auto s = current.lock()) {
      s->closed = true;
      drop(std::move(s));
    }
    current.reset();
    current_id = nullptr;
    looper->post([this] {
      if (callbacks.disconnected) callbacks.disconnected(callbacks.context, device);
    });
    return;
  }
  failure = code == kCameraDevice ? kErrorDevice : code == kCameraService ? kErrorService : kErrorUnknown;
  looper->post([this, given = code == kCameraService ? kStateErrorService : kStateErrorDevice] {
    if (callbacks.error) callbacks.error(callbacks.context, device, given);
  });
}

void Core::on_idle() {
  std::lock_guard<std::mutex> guard(lock);
  if (closing) return;
  remove_completed(std::numeric_limits<int64_t>::max());
  if (idle) return;  // whoever waited for it knows
  if (!current.expired()) {
    if (!busy || busy.get() != current_id) {
      failure = kErrorDevice;
      return;
    }
    const auto ready = busy->callbacks.ready;
    tell_state(std::move(busy), ready);
    busy = nullptr;
  }
  idle = true;
  flushing = false;
}

void Core::on_started(int32_t sequence, int32_t burst, int64_t frame, int64_t completed_regular, int64_t when) {
  std::lock_guard<std::mutex> guard(lock);
  if (closing) return;
  remove_completed(completed_regular);
  Holder* h = holder_of(sequence, burst);
  if (!h) return;
  tell_request(*h, burst, [second = h->second, when, frame](Session* s, const CaptureCallbacks& c, Request* r) {
    if (!c.started) return;
    if (second) {
      c.started2(c.context, s, r, when, frame);
    } else {
      c.started(c.context, s, r, when);
    }
  });
}

void Core::on_result(int32_t sequence, int32_t burst, int64_t frame, CameraMetadata values) {
  std::lock_guard<std::mutex> guard(lock);
  if (closing) return;
  const auto put = [&](const char* name, uint8_t type, const void* from, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(from);
    if (const auto tag = camera_tag_of(name)) values.entries[*tag] = {type, std::vector<uint8_t>(bytes, bytes + size)};
  };
  put("android.lens.info.shadingMapSize", 1, shading_map, sizeof(shading_map));
  put("android.sync.frameNumber", 3, &frame, sizeof(frame));
  if (Holder* h = holder_of(sequence, burst)) {
    auto result = std::make_shared<const Metadata>(std::move(values), Metadata::Kind::kResult);
    tell_request(*h, burst, [logical = h->logical, result](Session* s, const CaptureCallbacks& c, Request* r) {
      if (!c.completed) return;
      if (logical) {
        const char* no_id = nullptr;
        const Metadata* no_result = nullptr;
        c.logical_completed(c.context, s, r, result.get(), 0, &no_id, &no_result);
      } else {
        c.completed(c.context, s, r, result.get());
      }
    });
  }
  frame_done(frame, false);
  check_complete();
}

void Core::on_prepared(int32_t stream) {
  std::lock_guard<std::mutex> guard(lock);
  if (closing) return;
  const auto it = configured.find(stream);
  auto session = current.lock();
  if (!session) return;
  void* window = it == configured.end() ? nullptr : it->second.window;
  const auto call_prepared = window ? session->prepared : nullptr;
  void* context = session->prepared_context;
  post(std::move(session), [=](Session* s) {
    if (call_prepared) call_prepared(context, window, s);
  });
}

void Core::on_repeating_error(int64_t last, int32_t sequence) {
  std::lock_guard<std::mutex> guard(lock);
  if (closing) return;
  const int32_t was = repeating;
  if (sequence == was) repeating = kNoSequence;
  check_repeating_complete(was, last);
}

// --- NdkCameraDevice.cpp ---

int32_t AA_SYSV d_close(Device* d) {
  if (!d) return invalid("ACameraDevice_close");
  d->core->close();
  delete d;
  return kOk;
}
const char* AA_SYSV d_id(const Device* d) {
  if (d) return d->core->id.c_str();
  invalid("ACameraDevice_getId");
  return nullptr;
}

int32_t create_request(const Device* d, int32_t template_id, const IdList* physical, Request** out) {
  // TEMPLATE_PREVIEW to TEMPLATE_MANUAL; and the camera is not made of others.
  if (template_id < 1 || template_id > 6 || (physical && physical->count > 0)) return invalid("ACameraDevice_createCaptureRequest");
  Core& c = *d->core;
  std::lock_guard<std::mutex> guard(c.lock);
  if (const int32_t status = c.check()) return status;
  Answer done;
  CameraMetadata values;
  with_native_runtime([&](Runtime& rt) {
    const rt::GlobalRef m = java_metadata(rt);
    done = answer_of(int64_t(rt.call_virtual(c.java.get(), "defaultRequest", "(ILandroid/hardware/camera2/impl/CameraMetadataNative;)J",
                                             {uint32_t(template_id), uint32_t(m.get())})));
    values = values_of(rt, m);
  });
  if (!done) return done.error == kIllegalArgument ? kInvalidParameter : kErrorUnknown;
  *out = new Request(std::move(values));
  return kOk;
}
int32_t AA_SYSV d_request(const Device* d, int32_t template_id, Request** out) {
  return d && out ? create_request(d, template_id, nullptr, out) : invalid("ACameraDevice_createCaptureRequest");
}
int32_t AA_SYSV d_request_physical(const Device* d, int32_t template_id, const IdList* ids, Request** out) {
  return d && out && ids ? create_request(d, template_id, ids, out) : invalid("ACameraDevice_createCaptureRequest_withPhysicalIds");
}

int32_t AA_SYSV oc_create(Container** out) {
  if (!out) return invalid("ACaptureSessionOutputContainer_create");
  *out = new Container;
  return kOk;
}
void AA_SYSV oc_free(Container* c) { delete c; }
int32_t AA_SYSV oc_add(Container* c, const Output* o) {
  if (!c || !o) return invalid("ACaptureSessionOutputContainer_add");
  c->outputs.insert(*o);
  return kOk;
}
int32_t AA_SYSV oc_remove(Container* c, const Output* o) {
  if (!c || !o) return invalid("ACaptureSessionOutputContainer_remove");
  c->outputs.erase(*o);
  return kOk;
}
int32_t AA_SYSV o_create(void* window, Output** out) {
  if (!window || !out) return invalid("ACaptureSessionOutput_create");
  *out = new Output{window, false, {}, {}};
  return kOk;
}
int32_t AA_SYSV o_create_shared(void* window, Output** out) {
  if (!window || !out) return invalid("ACaptureSessionSharedOutput_create");
  *out = new Output{window, true, {}, {}};
  return kOk;
}
int32_t AA_SYSV o_create_physical(void* window, const char* id, Output** out) {
  if (!window || !id || !out) return invalid("ACaptureSessionPhysicalOutput_create");
  *out = new Output{window, false, id, {}};
  return kOk;
}
void AA_SYSV o_free(Output* o) { delete o; }
int32_t AA_SYSV o_add(Output* o, void* window) {
  if (!o || !window) return invalid("ACaptureSessionSharedOutput_add");
  if (!o->shared) return kInvalidOperation;
  return o->window != window && o->others.insert(window).second ? kOk : invalid("ACaptureSessionSharedOutput_add");
}
int32_t AA_SYSV o_remove(Output* o, void* window) {
  if (!o || !window) return invalid("ACaptureSessionSharedOutput_remove");
  if (!o->shared) return kInvalidOperation;
  return o->window != window && o->others.erase(window) ? kOk : invalid("ACaptureSessionSharedOutput_remove");
}

int32_t AA_SYSV d_session_with(Device* d, const Container* outputs, const Request* parameters, const SessionCallbacks* cbs,
                               Session** out) {
  if (!d || !outputs || !cbs || !out) return invalid("ACameraDevice_createCaptureSession");
  Core& c = *d->core;
  std::lock_guard<std::mutex> guard(c.lock);
  if (const int32_t status = c.check()) return status;
  if (auto before = c.current.lock()) {
    before->closed = true;
    c.drop(std::move(before));
    c.stop_repeating();
  }
  if (const int32_t status = c.configure(*outputs, parameters)) return status;
  auto session = std::make_shared<Session>(d->core, *cbs);
  session->self = session;
  c.current = session;
  c.current_id = session.get();
  c.flushing = false;
  *out = session.get();
  return kOk;
}
int32_t AA_SYSV d_session(Device* d, const Container* outputs, const SessionCallbacks* cbs, Session** out) {
  return d_session_with(d, outputs, nullptr, cbs, out);
}

int32_t AA_SYSV d_supported(const Device* d, const Container* outputs) {
  if (!d || !outputs) return invalid("ACameraDevice_isSessionConfigurationSupported");
  Core& c = *d->core;
  std::lock_guard<std::mutex> guard(c.lock);
  if (const int32_t status = c.check()) return status;
  bool windows = true;
  for (const Output& o : outputs->outputs) windows = windows && c.give_output(o, true);
  const Answer yes = windows ? c.call("supported", "()J") : Answer{};
  c.call("forgetOutputs", "()J");
  if (!windows) return kInvalidParameter;
  return !yes ? kErrorUnknown : yes.value ? kOk : kConfigureFail;
}

// --- NdkCameraCaptureSession.cpp ---

// What a session asks of its device, which must be open and with its lock.
template <typename Work>
int32_t with_device(Session* s, const char* function, Work work) {
  if (!s) return invalid(function);
  if (s->closed) return kSessionClosed;
  const std::shared_ptr<Session> session = s->shared_from_this();
  const auto core = s->open_core();
  if (!core) return kSessionClosed;
  std::lock_guard<std::mutex> guard(core->lock);
  return work(*core, session);
}

void AA_SYSV s_close(Session* s) {
  if (!s || s->closed_by_app.exchange(true)) return;
  const std::shared_ptr<Session> last = std::move(s->self);  // ends after the lock of the device
  const auto core = s->open_core();
  if (!core) {
    s->closed = true;
    return;
  }
  std::lock_guard<std::mutex> guard(core->lock);
  if (!s->closed) core->stop_repeating();
  s->closed = true;
}
int32_t AA_SYSV s_device(Session* s, Device** out) {
  if (!s || !out) return invalid("ACameraCaptureSession_getDevice");
  *out = nullptr;
  if (s->closed) return kSessionClosed;
  const auto core = s->open_core();
  if (!core) return kErrorUnknown;
  *out = core->device;
  return kOk;
}

template <bool kSecond, bool kLogical, bool kRepeating>
int32_t AA_SYSV s_submit(Session* s, const CaptureCallbacks* cbs, int32_t count, Request** requests, int32_t* sequence) {
  if (!s || !requests || count < 1) return invalid(kRepeating ? "ACameraCaptureSession_setRepeatingRequest" : "ACameraCaptureSession_capture");
  if (s->closed && sequence) *sequence = kNoSequence;
  return with_device(s, "", [&](Core& c, const std::shared_ptr<Session>& session) {
    return c.submit(session, cbs, kSecond, kLogical, count, requests, sequence, kRepeating);
  });
}
int32_t AA_SYSV s_stop(Session* s) {
  return with_device(s, "ACameraCaptureSession_stopRepeating", [](Core& c, const auto&) { return c.stop_repeating(); });
}
int32_t AA_SYSV s_abort(Session* s) {
  return with_device(s, "ACameraCaptureSession_abortCaptures", [](Core& c, const auto& session) { return c.flush(session); });
}
int32_t AA_SYSV s_update(Session* s, Output* o) {
  return with_device(s, "ACameraCaptureSession_updateSharedOutput",
                     [o](Core& c, const auto&) { return o ? c.update_output(*o) : kInvalidParameter; });
}
int32_t AA_SYSV s_on_prepared(Session* s, void* context, void(AA_SYSV* call)(void*, void*, Session*)) {
  if (!call) return invalid("ACameraCaptureSession_setWindowPreparedCallback");
  return with_device(s, "ACameraCaptureSession_setWindowPreparedCallback", [=](Core&, const auto& session) {
    session->prepared_context = context;
    session->prepared = call;
    return kOk;
  });
}
int32_t AA_SYSV s_prepare(Session* s, void* window) {
  if (!window) return invalid("ACameraCaptureSession_prepareWindow");
  return with_device(s, "ACameraCaptureSession_prepareWindow", [window](Core& c, const auto&) { return c.prepare(window); });
}
// Of a camera that is not shared, the service refuses it, once the repeating request is stopped.
int32_t AA_SYSV s_stream(Session* s, const CaptureCallbacks*, int32_t count, void** windows, int32_t* sequence) {
  if (!s || !windows || count < 1) return invalid("ACameraCaptureSessionShared_startStreaming");
  if (s->closed && sequence) *sequence = kNoSequence;
  return with_device(s, "", [](Core& c, const auto&) {
    const int32_t status = c.stop_repeating();
    return status ? status : kErrorUnknown;
  });
}

// --- NdkCameraManager.cpp, CameraManagerGlobal ---

struct Listener {
  using Call = void(AA_SYSV*)(void*, const char*);
  void* context;
  Call available, unavailable;
  void(AA_SYSV* priorities)(void*) = nullptr;
  void *physical_available = nullptr, *physical_unavailable = nullptr;
  bool operator==(const Listener&) const = default;
};
struct ExtendedListener {  // ACameraManager_ExtendedAvailabilityCallbacks
  void* context;
  Listener::Call available, unavailable;
  void(AA_SYSV* priorities)(void*);
  void *physical_available, *physical_unavailable, *reserved[4];
};

// What all the managers of the process share. The service is listened to from the first need of it to the end.
struct Cameras {
  static Cameras& get() {
    static auto* c = new Cameras;  // never destroyed: Java may call it at any time
    return *c;
  }

  // With the lock.
  void tell(std::function<void()> call) {
    ++pending;
    looper->post([this, call = std::move(call), mine = looper] {
      call();
      std::lock_guard<std::mutex> guard(lock);
      if (looper == mine && pending > 0) --pending;
      drained.notify_all();
    });
  }
  void tell_status(const Listener& l, const std::string& id, int32_t status) {
    tell([call = status == kPresent ? l.available : l.unavailable, context = l.context, id] { call(context, id.c_str()); });
  }
  void changed(int32_t status, const std::string& id) {
    if (status != 0 && status != kPresent && status != 2 && status != -2) return;  // validStatus
    const auto [it, first] = statuses.emplace(id, status);
    if (!first && (status == kPresent) == (it->second == kPresent)) return;
    it->second = status;
    for (const Listener& l : listeners) tell_status(l, id, status);
    if (status == 0) statuses.erase(it);  // NOT_PRESENT
  }
  void watch() {
    if (watching) return;
    std::string all;
    with_native_runtime([&](Runtime& rt) {
      const Handle found = Handle(rt.call_static(kJava, "watch", "()Ljava/lang/String;"));
      if (found) all = rt.string_utf8(found), watching = true;
    });
    std::istringstream lines(all);
    std::string id;
    for (int32_t status; lines >> status >> id;) changed(status, id);
  }
  void drain(std::unique_lock<std::mutex>& guard) {  // drainPendingCallbacksLocked
    while (pending > 0 && drained.wait_for(guard, std::chrono::milliseconds(5)) != std::cv_status::timeout) {}
  }

  int32_t add(const Listener& l) {
    std::lock_guard<std::mutex> guard(lock);
    watch();
    if (std::find(listeners.begin(), listeners.end(), l) != listeners.end()) return kOk;
    listeners.push_back(l);
    for (const auto& [id, status] : statuses) tell_status(l, id, status);
    return kOk;
  }
  int32_t remove(const Listener& l) {
    std::unique_lock<std::mutex> guard(lock);
    drain(guard);
    listeners.erase(std::remove(listeners.begin(), listeners.end(), l), listeners.end());
    return kOk;
  }
  void opened() {
    std::lock_guard<std::mutex> guard(lock);
    ++managers;
  }
  void closed() {
    std::shared_ptr<CallbackThread> last;
    {
      std::lock_guard<std::mutex> guard(lock);
      if (--managers > 0) return;
      listeners.clear();
      pending = 0;
      last = std::exchange(looper, std::make_shared<CallbackThread>());
    }
    last->stop();
  }

  static constexpr int32_t kPresent = 1;  // ICameraServiceListener.STATUS_*
  std::mutex lock;
  std::condition_variable drained;
  int32_t managers = 0;
  bool watching = false;
  std::map<std::string, int32_t> statuses;
  std::vector<Listener> listeners;
  std::shared_ptr<CallbackThread> looper = std::make_shared<CallbackThread>();
  size_t pending = 0;
};

struct Manager {  // ACameraManager
  Manager() { Cameras::get().opened(); }
  ~Manager() { Cameras::get().closed(); }
  Manager(const Manager&) = delete;
  Manager& operator=(const Manager&) = delete;
};

Manager* AA_SYSV cm_create() { return new Manager; }
void AA_SYSV cm_delete(Manager* m) { delete m; }

int32_t AA_SYSV cm_ids(Manager* m, IdList** out) {
  if (!m || !out) return invalid("ACameraManager_getCameraIdList");
  std::vector<std::string> ids;
  {
    Cameras& all = Cameras::get();
    std::lock_guard<std::mutex> guard(all.lock);
    all.watch();
    for (const auto& [id, status] : all.statuses) {
      if (status != 2) ids.push_back(id);  // ENUMERATING
    }
  }
  auto* list = new IdList{int32_t(ids.size()), new const char*[ids.size()]};
  for (size_t i = 0; i < ids.size(); ++i) {
    char* copy = new char[ids[i].size() + 1];
    std::memcpy(copy, ids[i].c_str(), ids[i].size() + 1);
    list->ids[i] = copy;
  }
  *out = list;
  return kOk;
}
void AA_SYSV cm_free_ids(IdList* list) {
  if (!list) return;
  for (int32_t i = 0; i < list->count; ++i) delete[] list->ids[i];
  delete[] list->ids;
  delete list;
}

template <bool kAdd>
int32_t AA_SYSV cm_listener(Manager* m, const Listener* l) {  // the first three members only
  if (!m || !l || !l->available || !l->unavailable) return invalid("ACameraManager_registerAvailabilityCallback");
  const Listener mine{l->context, l->available, l->unavailable};
  return kAdd ? Cameras::get().add(mine) : Cameras::get().remove(mine);
}
template <bool kAdd>
int32_t AA_SYSV cm_extended(Manager* m, const ExtendedListener* l) {
  if (!m || !l || !l->available || !l->unavailable || !l->priorities) return invalid("ACameraManager_registerExtendedAvailabilityCallback");
  if (kAdd && std::any_of(std::begin(l->reserved), std::end(l->reserved), [](void* p) { return p != nullptr; })) {
    return invalid("ACameraManager_registerExtendedAvailabilityCallback");
  }
  const Listener mine{l->context, l->available, l->unavailable, l->priorities, l->physical_available, l->physical_unavailable};
  return kAdd ? Cameras::get().add(mine) : Cameras::get().remove(mine);
}

int32_t characteristics(const char* id, CameraMetadata& out) {
  Answer done;
  with_native_runtime([&](Runtime& rt) {
    const rt::GlobalRef m = java_metadata(rt);
    const Handle name = rt.new_string_utf8(id);
    done = answer_of(int64_t(rt.call_static(kJava, "characteristics",
                                            "(Ljava/lang/String;Landroid/hardware/camera2/impl/CameraMetadataNative;)J",
                                            {uint32_t(name), uint32_t(m.get())})));
    out = values_of(rt, m);
  });
  return done ? kOk : done.error == kGone ? kDisconnected : done.error == kIllegalArgument ? kInvalidParameter : kErrorUnknown;
}
int32_t AA_SYSV cm_characteristics(Manager* m, const char* id, Metadata** out) {
  if (!m || !id || !out) return invalid("ACameraManager_getCameraCharacteristics");
  CameraMetadata values;
  if (const int32_t status = characteristics(id, values)) return status;
  *out = new Metadata(std::move(values), Metadata::Kind::kCharacteristics);
  return kOk;
}

int32_t AA_SYSV cm_open(Manager* m, const char* id, const StateCallbacks* cbs, Device** out) {
  if (!m || !id || !cbs || !out) return invalid("ACameraManager_openCamera");
  CameraMetadata values;
  if (characteristics(id, values)) return kInvalidParameter;
  auto device = std::make_unique<Device>();
  device->core = std::make_shared<Core>(id, *cbs, values, device.get());
  const Answer opened = device->core->open();
  if (opened) {
    *out = device.release();
    return kOk;
  }
  device->core->close();
  switch (opened.error) {
    case kGone: return kDisconnected;
    case kCameraInUse: return kInUse;
    case kMaxCameras: return kMaxInUse;
    case kIllegalArgument: case kDeprecatedHal: return kInvalidParameter;
    case kServiceDisabled: return kDisabled;
    case kPermission: return kPermissionDenied;
    default: return kErrorUnknown;
  }
}

int32_t AA_SYSV cm_sharing(Manager* m, const char* id, bool* out) {
  if (!m || !id || !out) return invalid("ACameraManager_isCameraDeviceSharingSupported");
  CameraMetadata values;
  if (const int32_t status = characteristics(id, values)) return status;
  *out = false;  // no android.sharedSession.outputConfigurations
  return kOk;
}
int32_t AA_SYSV cm_open_shared(Manager* m, const char* id, const StateCallbacks* cbs, Device** out, bool* primary) {
  return m && id && cbs && out && primary ? kUnsupported : invalid("ACameraManager_openSharedCamera");
}

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

void* device_symbol(std::string_view name) {
  static const auto* all = new std::unordered_map<std::string_view, void*>{
      {"ACameraManager_create", addr(&cm_create)},
      {"ACameraManager_delete", addr(&cm_delete)},
      {"ACameraManager_getCameraIdList", addr(&cm_ids)},
      {"ACameraManager_deleteCameraIdList", addr(&cm_free_ids)},
      {"ACameraManager_registerAvailabilityCallback", addr(&cm_listener<true>)},
      {"ACameraManager_unregisterAvailabilityCallback", addr(&cm_listener<false>)},
      {"ACameraManager_registerExtendedAvailabilityCallback", addr(&cm_extended<true>)},
      {"ACameraManager_unregisterExtendedAvailabilityCallback", addr(&cm_extended<false>)},
      {"ACameraManager_getCameraCharacteristics", addr(&cm_characteristics)},
      {"ACameraManager_openCamera", addr(&cm_open)},
      {"ACameraManager_openSharedCamera", addr(&cm_open_shared)},
      {"ACameraManager_isCameraDeviceSharingSupported", addr(&cm_sharing)},
      {"ACameraDevice_close", addr(&d_close)},
      {"ACameraDevice_getId", addr(&d_id)},
      {"ACameraDevice_createCaptureRequest", addr(&d_request)},
      {"ACameraDevice_createCaptureRequest_withPhysicalIds", addr(&d_request_physical)},
      {"ACameraDevice_createCaptureSession", addr(&d_session)},
      {"ACameraDevice_createCaptureSessionWithSessionParameters", addr(&d_session_with)},
      {"ACameraDevice_isSessionConfigurationSupported", addr(&d_supported)},
      {"ACaptureSessionOutputContainer_create", addr(&oc_create)},
      {"ACaptureSessionOutputContainer_free", addr(&oc_free)},
      {"ACaptureSessionOutputContainer_add", addr(&oc_add)},
      {"ACaptureSessionOutputContainer_remove", addr(&oc_remove)},
      {"ACaptureSessionOutput_create", addr(&o_create)},
      {"ACaptureSessionSharedOutput_create", addr(&o_create_shared)},
      {"ACaptureSessionPhysicalOutput_create", addr(&o_create_physical)},
      {"ACaptureSessionOutput_free", addr(&o_free)},
      {"ACaptureSessionSharedOutput_add", addr(&o_add)},
      {"ACaptureSessionSharedOutput_remove", addr(&o_remove)},
      {"ACameraCaptureSession_close", addr(&s_close)},
      {"ACameraCaptureSession_getDevice", addr(&s_device)},
      {"ACameraCaptureSession_capture", addr(&s_submit<false, false, false>)},
      {"ACameraCaptureSession_captureV2", addr(&s_submit<true, false, false>)},
      {"ACameraCaptureSession_logicalCamera_capture", addr(&s_submit<false, true, false>)},
      {"ACameraCaptureSession_logicalCamera_captureV2", addr(&s_submit<true, true, false>)},
      {"ACameraCaptureSession_setRepeatingRequest", addr(&s_submit<false, false, true>)},
      {"ACameraCaptureSession_setRepeatingRequestV2", addr(&s_submit<true, false, true>)},
      {"ACameraCaptureSession_logicalCamera_setRepeatingRequest", addr(&s_submit<false, true, true>)},
      {"ACameraCaptureSession_logicalCamera_setRepeatingRequestV2", addr(&s_submit<true, true, true>)},
      {"ACameraCaptureSession_stopRepeating", addr(&s_stop)},
      {"ACameraCaptureSession_abortCaptures", addr(&s_abort)},
      {"ACameraCaptureSession_updateSharedOutput", addr(&s_update)},
      {"ACameraCaptureSession_setWindowPreparedCallback", addr(&s_on_prepared)},
      {"ACameraCaptureSession_prepareWindow", addr(&s_prepare)},
      {"ACameraCaptureSessionShared_startStreaming", addr(&s_stream)},
      {"ACameraCaptureSessionShared_logicalCamera_startStreaming", addr(&s_stream)},
      {"ACameraCaptureSessionShared_stopStreaming", addr(&s_stop)},
  };
  const auto it = all->find(name);
  return it == all->end() ? nullptr : it->second;
}

// A callback of Java for a device that is still there, without the runtime's lock.
template <typename Work>
uint64_t for_core(Runtime& rt, int64_t handle, Work work) {
  rt.run_blocking([&] {
    const auto weak = cores().get(handle);
    if (const auto core = weak ? weak->lock() : nullptr) work(*core);
  });
  return 0;
}

}  // namespace

}  // namespace ndk_camera

void* camera_symbol(std::string_view name) {
  if (!name.starts_with("ACa")) return nullptr;
  void* symbol = ndk_camera::metadata_symbol(name);
  return symbol ? symbol : ndk_camera::device_symbol(name);
}

void register_framework_native_camera(rt::NativeRegistry& r) {
  using namespace ndk_camera;
  r.bind(kJava, "nativeSurface", "(J)Landroid/view/Surface;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!retain_native_surface(a.i64(0))) return rt::ret_obj(rt::kNull);
    return rt::ret_obj(construct(rt, "Landroid/view/Surface;", "(J)V", words({a.i64(0)})));
  });
  r.bind(kJava, "nativeStatus", "(ILjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t status = a.i32(0);
    const std::string id = rt.string_utf8(a.h(1));
    rt.run_blocking([&] {
      Cameras& all = Cameras::get();
      std::lock_guard<std::mutex> guard(all.lock);
      all.changed(status, id);
    });
    return 0;
  });
  r.bind(kJava, "nativePriorities", "()V", [](Runtime& rt, NativeArgs&) -> uint64_t {
    rt.run_blocking([] {
      Cameras& all = Cameras::get();
      std::lock_guard<std::mutex> guard(all.lock);
      for (const Listener& l : all.listeners) {
        if (l.priorities) all.tell([l] { l.priorities(l.context); });
      }
    });
    return 0;
  });
  r.bind(kJava, "nativeError", "(JIIIJI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return for_core(rt, a.i64(0), [&](Core& c) { c.on_error(a.i32(2), a.i32(3), a.i32(4), a.i64(5), a.i32(7)); });
  });
  r.bind(kJava, "nativeIdle", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return for_core(rt, a.i64(0), [](Core& c) { c.on_idle(); });
  });
  r.bind(kJava, "nativeStarted", "(JIIJJJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return for_core(rt, a.i64(0), [&](Core& c) { c.on_started(a.i32(2), a.i32(3), a.i64(4), a.i64(6), a.i64(8)); });
  });
  r.bind(kJava, "nativeResult", "(JIIJJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const CameraMetadata* data = java_camera_metadata(a.i64(6));
    CameraMetadata copy = data ? *data : CameraMetadata{};
    return for_core(rt, a.i64(0), [&](Core& c) { c.on_result(a.i32(2), a.i32(3), a.i64(4), std::move(copy)); });
  });
  r.bind(kJava, "nativePrepared", "(JI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return for_core(rt, a.i64(0), [&](Core& c) { c.on_prepared(a.i32(2)); });
  });
  r.bind(kJava, "nativeRepeatingError", "(JJI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return for_core(rt, a.i64(0), [&](Core& c) { c.on_repeating_error(a.i64(2), a.i32(4)); });
  });
}

}  // namespace aa::bridge
