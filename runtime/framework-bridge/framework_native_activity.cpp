// android.app.NativeActivity and android.view.InputQueue, with the parts of libandroid.so that the
// native code of such an activity uses: ANativeActivity, AInputQueue, AInputEvent (AKeyEvent,
// AMotionEvent), AAssetManager, AConfiguration (ADR-014, GL3). After
// core/jni/android_app_NativeActivity.cpp, core/jni/android_view_InputQueue.cpp and
// native/android/{native_activity,input,asset_manager,configuration}.cpp at android-17.0.0_r1.
//
// The natives of the two classes are JNI functions, as on Android: they run without the runtime's
// lock, and so do the application's callbacks they call. ALooper is runtime/bionic/looper.cpp's,
// ANativeWindow gles_native.cpp's, both reached by name (bionic::lookup).

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "common/log.h"
#include "dex-engine/jni.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/internal.h"
#include "framework-bridge/motion_event.h"
#include "resources/res_config.h"

namespace aa::bridge {

namespace {

// Set by the natives that come first (NativeActivity.loadNativeCode, InputQueue) and with the
// shims: a library loaded by System.loadLibrary may use an AAssetManager without any activity.
std::atomic<rt::Runtime*> g_runtime{nullptr};

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

// A function of the shims.
template <typename Fn>
Fn* shim(const char* name) {
  return reinterpret_cast<Fn*>(bionic::lookup(name));
}

// Under the runtime's lock; no C++ exception crosses the native frames that called us.
void with_runtime(const std::function<void()>& work) {
  try {
    rt::NativeAccess access(*g_runtime.load());
    work();
  } catch (...) {
  }
}

// JNI, by the names of the C++ wrappers of jni.h.
struct Jni {
  JNIEnv* e;
  const JNINativeInterface* f;
  explicit Jni(JNIEnv* env) : e(env), f(env->functions) {}
  std::string utf8(jstring s) const {
    if (!s) return {};
    const char* chars = f->GetStringUTFChars(e, s, nullptr);
    std::string out = chars ? chars : "";
    if (chars) f->ReleaseStringUTFChars(e, s, chars);
    return out;
  }
  int32_t int_field(jobject o, jclass c, const char* name) const {
    jfieldID id = f->GetFieldID(e, c, name, "I");
    return id ? f->GetIntField(e, o, id) : 0;
  }
  int64_t long_field(jobject o, jclass c, const char* name) const {
    jfieldID id = f->GetFieldID(e, c, name, "J");
    return id ? f->GetLongField(e, o, id) : 0;
  }
  // A void method of the object's class with int arguments.
  void call(jobject o, const char* name, const char* sig, std::initializer_list<int32_t> ints = {}) const {
    jclass c = f->GetObjectClass(e, o);
    jmethodID id = f->GetMethodID(e, c, name, sig);
    f->DeleteLocalRef(e, c);
    if (!id) return;
    jvalue args[4] = {};
    std::transform(ints.begin(), ints.end(), args, [](int32_t v) {
      jvalue a{};
      a.i = v;
      return a;
    });
    f->CallVoidMethodA(e, o, id, args);
  }
};

// Runs `work` with the JNIEnv of the main thread, from its MessageQueue, as a message of the
// native Looper would.
void post_to_queue(int64_t queue, std::function<void(JNIEnv*)> work) {
  with_runtime([&] {
    post_queue_callback(*g_runtime.load(), queue, 0, [work = std::move(work)](rt::Runtime& r) {
      JNIEnv* env = rt::jni_env(r);
      work(env);
      if (env->functions->ExceptionCheck(env)) {  // raiseAndClearException: reported by the queue
        env->functions->ExceptionDescribe(env);
        env->functions->ExceptionClear(env);
      }
    });
  });
}

// --- AInputEvent ----------------------------------------------------------------------------------------

constexpr int32_t kTypeKey = 1, kTypeMotion = 2;  // AINPUT_EVENT_TYPE_*
constexpr int32_t kFlagPredispatch = 0x20000000;  // AKEY_EVENT_FLAG_PREDISPATCH

struct InputEvent {
  int32_t type = kTypeKey;
  // KeyEvent (times in nanoseconds, as its Java fields).
  int32_t id = 0, device_id = 0, source = 0, display_id = 0, action = 0, flags = 0, key_code = 0, scan_code = 0,
          meta_state = 0, repeat_count = 0;
  std::array<jbyte, 32> hmac{};  // INVALID_HMAC
  int64_t down_time = 0, event_time = 0;
  std::shared_ptr<const MotionEvent> motion;
};

int32_t AA_SYSV ie_type(const InputEvent* e) { return e->type; }
int32_t AA_SYSV ie_device(const InputEvent* e) { return e->motion ? e->motion->device_id() : e->device_id; }
int32_t AA_SYSV ie_source(const InputEvent* e) { return e->motion ? int32_t(e->motion->source()) : e->source; }

template <int32_t InputEvent::*Field>
int32_t AA_SYSV ke_int(const InputEvent* e) {
  return e->*Field;
}
template <int64_t InputEvent::*Field>
int64_t AA_SYSV ke_long(const InputEvent* e) {
  return e->*Field;
}

// A pointer or sample outside the event is fatal on Android (libinput's checks); 0 here.
template <typename Get>
auto of_motion(const InputEvent* e, Get get) -> decltype(get(*e->motion)) {
  try {
    if (e->motion) return get(*e->motion);
  } catch (const MotionEventError&) {
  }
  return {};
}
template <auto Get>
int32_t AA_SYSV me_int(const InputEvent* e) {
  return of_motion(e, [](const MotionEvent& m) { return int32_t((m.*Get)()); });
}
template <auto Get>
int64_t AA_SYSV me_long(const InputEvent* e) {
  return of_motion(e, [](const MotionEvent& m) { return int64_t((m.*Get)()); });
}
template <auto Get>
float AA_SYSV me_float(const InputEvent* e) {
  return of_motion(e, [](const MotionEvent& m) { return float((m.*Get)()); });
}
size_t AA_SYSV me_pointer_count(const InputEvent* e) {
  return of_motion(e, [](const MotionEvent& m) { return m.pointer_count(); });
}
size_t AA_SYSV me_history_size(const InputEvent* e) {
  return of_motion(e, [](const MotionEvent& m) { return m.history_size(); });
}
int32_t AA_SYSV me_pointer_id(const InputEvent* e, size_t pointer) {
  return of_motion(e, [&](const MotionEvent& m) { return m.pointer_id(pointer); });
}
int32_t AA_SYSV me_tool_type(const InputEvent* e, size_t pointer) {
  return of_motion(e, [&](const MotionEvent& m) { return m.tool_type(pointer); });
}
int64_t AA_SYSV me_historical_time(const InputEvent* e, size_t sample) {
  return of_motion(e, [&](const MotionEvent& m) { return m.historical_event_time(sample); });
}
float AA_SYSV me_axis_value(const InputEvent* e, int32_t axis, size_t pointer) {
  return of_motion(e, [&](const MotionEvent& m) { return m.axis_value(axis, pointer); });
}
float AA_SYSV me_historical_axis_value(const InputEvent* e, int32_t axis, size_t pointer, size_t sample) {
  return of_motion(e, [&](const MotionEvent& m) { return m.historical_axis_value(axis, pointer, sample); });
}
template <int32_t Axis>
float AA_SYSV me_axis(const InputEvent* e, size_t pointer) {
  return me_axis_value(e, Axis, pointer);
}
template <int32_t Axis>
float AA_SYSV me_historical_axis(const InputEvent* e, size_t pointer, size_t sample) {
  return me_historical_axis_value(e, Axis, pointer, sample);
}
template <int32_t Axis>
float AA_SYSV me_raw_axis(const InputEvent* e, size_t pointer) {
  return of_motion(e, [&](const MotionEvent& m) { return m.raw_axis_value(Axis, pointer); });
}
template <int32_t Axis>
float AA_SYSV me_historical_raw_axis(const InputEvent* e, size_t pointer, size_t sample) {
  return of_motion(e, [&](const MotionEvent& m) { return m.historical_raw_axis_value(Axis, pointer, sample); });
}

// android_view_KeyEvent_obtainAsCopy: a native copy of a Java KeyEvent.
std::unique_ptr<InputEvent> key_of(const Jni& j, jobject key) {
  jclass c = j.f->GetObjectClass(j.e, key);
  auto e = std::make_unique<InputEvent>();
  e->id = j.int_field(key, c, "mId"), e->display_id = j.int_field(key, c, "mDisplayId");
  e->device_id = j.int_field(key, c, "mDeviceId"), e->source = j.int_field(key, c, "mSource");
  e->action = j.int_field(key, c, "mAction"), e->key_code = j.int_field(key, c, "mKeyCode");
  e->scan_code = j.int_field(key, c, "mScanCode"), e->meta_state = j.int_field(key, c, "mMetaState");
  e->repeat_count = j.int_field(key, c, "mRepeatCount"), e->flags = j.int_field(key, c, "mFlags");
  e->down_time = j.long_field(key, c, "mDownTime"), e->event_time = j.long_field(key, c, "mEventTime");
  if (jobject hmac = j.f->GetObjectField(j.e, key, j.f->GetFieldID(j.e, c, "mHmac", "[B"))) {
    const auto size = jsize(e->hmac.size());
    if (j.f->GetArrayLength(j.e, hmac) == size) j.f->GetByteArrayRegion(j.e, hmac, 0, size, e->hmac.data());
    j.f->DeleteLocalRef(j.e, hmac);
  }
  j.f->DeleteLocalRef(j.e, c);
  return e;
}

// A native copy of a Java MotionEvent with its history; null for null or a recycled one.
std::unique_ptr<InputEvent> motion_of(const Jni& j, jobject motion) {
  if (!motion) return nullptr;
  jclass c = j.f->GetObjectClass(j.e, motion);
  auto original = motion_event_of(j.long_field(motion, c, "mNativePtr"));
  j.f->DeleteLocalRef(j.e, c);
  if (!original) return nullptr;
  auto copy = std::make_shared<MotionEvent>();
  copy->copy_from(*original, true);
  auto e = std::make_unique<InputEvent>();
  e->type = kTypeMotion;
  e->motion = std::move(copy);
  return e;
}

const InputEvent* AA_SYSV ke_from_java(JNIEnv* env, jobject key) { return key_of(Jni(env), key).release(); }
const InputEvent* AA_SYSV me_from_java(JNIEnv* env, jobject motion) { return motion_of(Jni(env), motion).release(); }
void AA_SYSV ie_release(const InputEvent* e) { delete e; }

[[noreturn]] void fatal(const char* message) {
  shim<void AA_SYSV(const char*, const char*, const char*, ...)>("__android_log_assert")(nullptr, nullptr, "%s", message);
  std::abort();
}

// AInputEvent_toJava: a Java event from the pool of its class, holding a copy.
jobject AA_SYSV ie_to_java(JNIEnv* env, const InputEvent* e) {
  if (!e) fatal("Expected aInputEvent to be non-null");
  Jni j(env);
  if (e->type == kTypeMotion) {
    jclass c = j.f->FindClass(env, "android/view/MotionEvent");
    jobject event = j.f->CallStaticObjectMethodA(
        env, c, j.f->GetStaticMethodID(env, c, "obtain", "()Landroid/view/MotionEvent;"), nullptr);
    if (j.f->ExceptionCheck(env) || !event) {
      j.f->ExceptionDescribe(env);
      fatal("An exception occurred while obtaining a Java motion event.");
    }
    auto copy = std::make_shared<MotionEvent>();
    copy->copy_from(*e->motion, true);
    const int64_t handle = replace_motion_event(j.long_field(event, c, "mNativePtr"), std::move(copy));
    j.f->SetLongField(env, event, j.f->GetFieldID(env, c, "mNativePtr", "J"), handle);
    j.f->DeleteLocalRef(env, c);
    return event;
  }
  jclass c = j.f->FindClass(env, "android/view/KeyEvent");
  jbyteArray hmac = j.f->NewByteArray(env, jsize(e->hmac.size()));
  if (hmac) j.f->SetByteArrayRegion(env, hmac, 0, jsize(e->hmac.size()), e->hmac.data());
  jvalue args[14] = {};
  args[0].i = e->id, args[1].j = e->down_time, args[2].j = e->event_time;
  const int32_t ints[] = {e->action,    e->key_code, e->repeat_count, e->meta_state, e->device_id,
                          e->scan_code, e->flags,    e->source,       e->display_id};
  for (size_t i = 0; i < std::size(ints); ++i) args[3 + i].i = ints[i];
  args[12].l = hmac;  // then the characters: null
  jobject event = j.f->CallStaticObjectMethodA(
      env, c,
      j.f->GetStaticMethodID(env, c, "obtain", "(IJJIIIIIIIII[BLjava/lang/String;)Landroid/view/KeyEvent;"), args);
  if (j.f->ExceptionCheck(env)) {
    j.f->ExceptionDescribe(env);
    j.f->ExceptionClear(env);
    event = nullptr;
  }
  j.f->DeleteLocalRef(env, hmac);
  j.f->DeleteLocalRef(env, c);
  return event;
}

// --- AInputQueue ----------------------------------------------------------------------------------------

using LooperCallback = int(AA_SYSV*)(int fd, int events, void* data);

// android::InputQueue: the events the window gives the application (sendInputEvent), read by the
// thread whose looper watches the queue's pipe; finished ones go back to Java on the main thread.
// `lock` is never held around a call of the shims: read, write and ALooper_addFd take the runtime's
// lock, which the main thread holds when it comes for `lock` in send_finished.
struct InputQueue {
  jobject weak = nullptr;  // global reference of the WeakReference to the Java InputQueue
  int64_t main_queue = 0;
  int read_fd = -1, write_fd = -1;
  std::mutex lock;
  std::vector<void*> loopers;
  std::deque<InputEvent*> pending;
  std::vector<std::pair<InputEvent*, bool>> finished;
  std::set<InputEvent*> events;  // all those not yet recycled
};

std::mutex g_queues_lock;
std::set<InputQueue*>& queues() {
  static auto* s = new std::set<InputQueue*>;  // never destroyed
  return *s;
}

// On the main thread: tells Java each event the application finished.
void send_finished(InputQueue* q, JNIEnv* env) {
  Jni j(env);
  std::vector<std::pair<InputEvent*, bool>> finished;
  {
    std::lock_guard<std::mutex> guard(g_queues_lock);
    if (!queues().count(q)) return;  // disposed meanwhile
    std::lock_guard<std::mutex> held(q->lock);
    finished.swap(q->finished);
  }
  jclass reference = j.f->GetObjectClass(env, q->weak);
  jmethodID get = j.f->GetMethodID(env, reference, "get", "()Ljava/lang/Object;");
  jobject queue = get ? j.f->CallObjectMethodA(env, q->weak, get, nullptr) : nullptr;
  j.f->DeleteLocalRef(env, reference);
  jmethodID finish = nullptr;
  if (queue) {
    jclass cls = j.f->GetObjectClass(env, queue);
    finish = j.f->GetMethodID(env, cls, "finishInputEvent", "(JZ)V");
    j.f->DeleteLocalRef(env, cls);
  }
  for (auto [event, handled] : finished) {
    if (finish) {
      jvalue args[2] = {};
      args[0].j = jlong(reinterpret_cast<intptr_t>(event));
      args[1].z = handled ? 1 : 0;
      j.f->CallVoidMethodA(env, queue, finish, args);
    }
    std::lock_guard<std::mutex> guard(g_queues_lock);
    if (!queues().count(q)) return;  // disposed by that call, its events with it
    std::lock_guard<std::mutex> held(q->lock);
    if (q->events.erase(event)) delete event;
  }
  if (queue) j.f->DeleteLocalRef(env, queue);
}

void AA_SYSV iq_finish(InputQueue* q, InputEvent* event, int handled) {
  bool first;
  {
    std::lock_guard<std::mutex> guard(q->lock);
    q->finished.emplace_back(event, handled != 0);
    first = q->finished.size() == 1;
  }
  if (first) post_to_queue(q->main_queue, [q](JNIEnv* env) { send_finished(q, env); });
}

void AA_SYSV iq_attach(InputQueue* q, void* looper, int ident, LooperCallback callback, void* data) {
  {
    std::lock_guard<std::mutex> guard(q->lock);
    if (std::find(q->loopers.begin(), q->loopers.end(), looper) != q->loopers.end()) return;
    q->loopers.push_back(looper);
  }
  shim<int AA_SYSV(void*, int, int, int, LooperCallback, void*)>("ALooper_addFd")(looper, q->read_fd, ident,
                                                                              1 /* INPUT */, callback, data);
}
void AA_SYSV iq_detach(InputQueue* q) {
  std::vector<void*> loopers;
  {
    std::lock_guard<std::mutex> guard(q->lock);
    loopers.swap(q->loopers);
  }
  for (void* looper : loopers) shim<int AA_SYSV(void*, int)>("ALooper_removeFd")(looper, q->read_fd);
}
int32_t AA_SYSV iq_has_events(InputQueue* q) {
  std::lock_guard<std::mutex> guard(q->lock);
  return q->pending.empty() ? 0 : 1;
}

// The pipe is readable while events wait. It is emptied first and filled again when some are left:
// an event that comes meanwhile fills it too, at worst for a wake that finds the queue empty.
void signal_events(InputQueue* q) {
  const char dummy = 0;
  shim<long AA_SYSV(int, const void*, size_t)>("write")(q->write_fd, &dummy, 1);
}
int32_t AA_SYSV iq_get_event(InputQueue* q, InputEvent** out) {
  char bytes[16];
  while (shim<long AA_SYSV(int, void*, size_t)>("read")(q->read_fd, bytes, sizeof bytes) > 0) {
  }
  *out = nullptr;
  bool more;
  {
    std::lock_guard<std::mutex> guard(q->lock);
    if (!q->pending.empty()) {
      *out = q->pending.front();
      q->pending.pop_front();
    }
    more = !q->pending.empty();
  }
  if (more) signal_events(q);
  return *out ? 0 : -11;  // WOULD_BLOCK
}

// A key the input method has not seen yet goes back to Java, which offers it to it and sends it
// again: 1, and the application must not use it.
int32_t AA_SYSV iq_pre_dispatch(InputQueue* q, InputEvent* event) {
  if (event->type != kTypeKey || !(event->flags & kFlagPredispatch)) return 0;
  iq_finish(q, event, 0);
  return 1;
}

int64_t enqueue(InputQueue* q, std::unique_ptr<InputEvent> event) {
  InputEvent* e = event.release();
  {
    std::lock_guard<std::mutex> guard(q->lock);
    q->events.insert(e);
    q->pending.push_back(e);
  }
  signal_events(q);
  return int64_t(reinterpret_cast<intptr_t>(e));
}

InputQueue* queue_of(jlong ptr) { return reinterpret_cast<InputQueue*>(intptr_t(ptr)); }

InputQueue* AA_SYSV iq_from_java(JNIEnv* env, jobject queue) {
  if (!env || !queue) return nullptr;
  Jni j(env);
  jclass cls = j.f->GetObjectClass(env, queue);
  int64_t ptr = j.long_field(queue, cls, "mPtr");
  j.f->DeleteLocalRef(env, cls);
  return queue_of(ptr);
}

int64_t message_queue_of(const Jni& j, jobject message_queue) {
  if (!message_queue) return 0;
  jclass cls = j.f->GetObjectClass(j.e, message_queue);
  int64_t ptr = j.long_field(message_queue, cls, "mPtr");
  j.f->DeleteLocalRef(j.e, cls);
  return ptr;
}

jlong AA_SYSV queue_init(JNIEnv* env, jclass, jobject weak, jobject message_queue) {
  Jni j(env);
  g_runtime = &rt::runtime_of(env);
  with_runtime([] { attach_native_libraries(*g_runtime.load()); });  // the shims a queue is made of
  auto q = std::make_unique<InputQueue>();
  q->main_queue = message_queue_of(j, message_queue);
  if (q->main_queue == 0) {
    j.f->ThrowNew(env, j.f->FindClass(env, "java/lang/IllegalStateException"), "Invalid message queue");
    return 0;
  }
  int fds[2] = {-1, -1};
  if (shim<int AA_SYSV(int*, int)>("pipe2")(fds, 04000 /* O_NONBLOCK */) != 0) {
    j.f->ThrowNew(env, j.f->FindClass(env, "java/lang/IllegalStateException"), "Could not create the queue's pipe");
    return 0;
  }
  q->read_fd = fds[0], q->write_fd = fds[1];
  q->weak = j.f->NewGlobalRef(env, weak);
  std::lock_guard<std::mutex> guard(g_queues_lock);
  queues().insert(q.get());
  return jlong(reinterpret_cast<intptr_t>(q.release()));
}

void AA_SYSV queue_dispose(JNIEnv* env, jclass, jlong ptr) {
  InputQueue* q = queue_of(ptr);
  {
    std::lock_guard<std::mutex> guard(g_queues_lock);
    if (!queues().erase(q)) return;
  }
  iq_detach(q);
  {
    std::lock_guard<std::mutex> guard(q->lock);
    for (InputEvent* e : q->events) delete e;
    q->events.clear();
  }
  shim<int AA_SYSV(int)>("close")(q->read_fd);
  shim<int AA_SYSV(int)>("close")(q->write_fd);
  env->functions->DeleteGlobalRef(env, q->weak);
  delete q;
}

jlong AA_SYSV queue_send_key(JNIEnv* env, jclass, jlong ptr, jobject key, jboolean predispatch) {
  auto e = key_of(Jni(env), key);
  if (predispatch) e->flags |= kFlagPredispatch;
  return enqueue(queue_of(ptr), std::move(e));
}

jlong AA_SYSV queue_send_motion(JNIEnv* env, jclass, jlong ptr, jobject motion) {
  Jni j(env);
  auto e = motion_of(j, motion);
  if (!e) {
    j.f->ThrowNew(env, j.f->FindClass(env, "java/lang/RuntimeException"), "Could not obtain MotionEvent pointer.");
    return -1;
  }
  return enqueue(queue_of(ptr), std::move(e));
}

// --- AAssetManager --------------------------------------------------------------------------------------
// An AAssetManager is the AssetManager's native object itself; it lives as long as the Java one, as
// AAssetManager_fromJava says.

struct Asset {
  std::vector<uint8_t> data;
  int64_t pos = 0;
  std::string apk;  // where a stored asset lies; empty for a compressed one
  int64_t start = 0;
};
struct AssetDir {
  std::vector<std::string> files;
  size_t next = 0;
};

int64_t manager_handle(void* manager) { return int64_t(reinterpret_cast<intptr_t>(manager)); }

void* AA_SYSV am_from_java(JNIEnv* env, jobject manager) {
  if (!env || !manager) return nullptr;
  Jni j(env);
  jclass cls = j.f->GetObjectClass(env, manager);
  int64_t ptr = j.long_field(manager, cls, "mObject");
  j.f->DeleteLocalRef(env, cls);
  return reinterpret_cast<void*>(intptr_t(ptr));
}

Asset* AA_SYSV am_open(void* manager, const char* name, int /*mode*/) {
  if (!manager || !name) return nullptr;
  std::unique_ptr<Asset> asset;
  with_runtime([&] {
    auto data = open_native_asset(manager_handle(manager), name);
    if (!data) return;
    asset = std::make_unique<Asset>();
    asset->data = std::move(*data);
    if (auto where = locate_native_asset(manager_handle(manager), name); where && where->stored) {
      asset->apk = where->apk, asset->start = where->offset;
    }
  });
  return asset.release();
}
int AA_SYSV as_read(Asset* a, void* out, size_t count) {
  const size_t n = std::min(count, a->data.size() - size_t(a->pos));
  std::memcpy(out, a->data.data() + a->pos, n);
  a->pos += int64_t(n);
  return int(n);
}
int64_t AA_SYSV as_seek(Asset* a, int64_t offset, int whence) {
  const int64_t size = int64_t(a->data.size());
  const int64_t base = whence == 0 ? 0 : whence == 1 ? a->pos : whence == 2 ? size : -1;
  if (base < 0 || base + offset < 0 || base + offset > size) return -1;
  return a->pos = base + offset;
}
void AA_SYSV as_close(Asset* a) { delete a; }
const void* AA_SYSV as_buffer(Asset* a) { return a->data.data(); }
int64_t AA_SYSV as_length(Asset* a) { return int64_t(a->data.size()); }
int64_t AA_SYSV as_remaining(Asset* a) { return int64_t(a->data.size()) - a->pos; }
int AA_SYSV as_open_fd(Asset* a, int64_t* start, int64_t* length) {
  if (a->apk.empty()) return -1;  // compressed: no descriptor can show it
  int fd = shim<int AA_SYSV(const char*, int, ...)>("open")(a->apk.c_str(), 02000000 /* O_RDONLY | O_CLOEXEC */);
  if (fd < 0) return -1;
  if (start) *start = a->start;
  if (length) *length = int64_t(a->data.size());
  return fd;
}
int AA_SYSV as_is_allocated(Asset* a) { return a->apk.empty() ? 1 : 0; }

// Never null: a directory that does not exist has no file, as on Android.
AssetDir* AA_SYSV am_open_dir(void* manager, const char* name) {
  auto dir = std::make_unique<AssetDir>();
  if (manager && name) {
    with_runtime([&] { dir->files = native_asset_files(manager_handle(manager), name); });
  }
  return dir.release();
}
const char* AA_SYSV ad_next(AssetDir* d) { return d->next < d->files.size() ? d->files[d->next++].c_str() : nullptr; }
void AA_SYSV ad_rewind(AssetDir* d) { d->next = 0; }
void AA_SYSV ad_close(AssetDir* d) { delete d; }

// --- AConfiguration --------------------------------------------------------------------------------------

using res::ResConfig;

ResConfig* AA_SYSV co_new() { return new ResConfig; }
void AA_SYSV co_delete(ResConfig* c) { delete c; }
void AA_SYSV co_copy(ResConfig* to, const ResConfig* from) { *to = *from; }
void AA_SYSV co_from_manager(ResConfig* out, void* manager) {
  with_runtime([&] {
    if (auto c = native_configuration(manager_handle(manager))) *out = *c;
  });
}

// A field, and some bits of one.
template <auto Field>
int32_t AA_SYSV co_get(const ResConfig* c) {
  return int32_t(c->*Field);
}
template <auto Field>
void AA_SYSV co_set(ResConfig* c, int32_t v) {
  c->*Field = std::remove_reference_t<decltype(c->*Field)>(v);
}
template <uint8_t ResConfig::*Field, int Mask, int Shift>
int32_t AA_SYSV co_get_bits(const ResConfig* c) {
  return (c->*Field & Mask) >> Shift;
}
template <uint8_t ResConfig::*Field, int Mask, int Shift>
void AA_SYSV co_set_bits(ResConfig* c, int32_t v) {
  c->*Field = uint8_t((c->*Field & ~Mask) | ((v << Shift) & Mask));
}
constexpr uint16_t kMncZero = 0xFFFF;
int32_t AA_SYSV co_get_mnc(const ResConfig* c) { return c->mnc == kMncZero ? 0 : c->mnc; }
void AA_SYSV co_set_mnc(ResConfig* c, int32_t v) { c->mnc = v == 0 ? kMncZero : uint16_t(v); }
void AA_SYSV co_get_language(const ResConfig* c, char* out) { std::memcpy(out, c->language, 2); }
void AA_SYSV co_get_country(const ResConfig* c, char* out) { std::memcpy(out, c->country, 2); }
void AA_SYSV co_set_language(ResConfig* c, const char* v) {
  if (v) std::memcpy(c->language, v, 2);
  else std::memset(c->language, 0, 2);
}
void AA_SYSV co_set_country(ResConfig* c, const char* v) {
  if (v) std::memcpy(c->country, v, 2);
  else std::memset(c->country, 0, 2);
}

// ResTable_config::diff, in ACONFIGURATION_* bits.
int32_t AA_SYSV co_diff(const ResConfig* a, const ResConfig* b) {
  int32_t d = 0;
  auto differ = [&d](bool changed, int32_t bit) {
    if (changed) d |= bit;
  };
  constexpr uint8_t kDir = ResConfig::kMaskLayoutDir, kKeys = ResConfig::kMaskKeysHidden;
  differ(a->mcc != b->mcc, 0x1);
  differ(a->mnc != b->mnc, 0x2);
  differ(a->orientation != b->orientation, 0x80);
  differ(a->density != b->density, 0x100);
  differ(a->touchscreen != b->touchscreen, 0x8);
  differ(((a->input_flags ^ b->input_flags) & (kKeys | ResConfig::kMaskNavHidden)) != 0, 0x20);
  differ(a->keyboard != b->keyboard, 0x10);
  differ(a->navigation != b->navigation, 0x40);
  differ(a->screen_width != b->screen_width || a->screen_height != b->screen_height, 0x200);
  differ(a->screen_width_dp != b->screen_width_dp || a->screen_height_dp != b->screen_height_dp, 0x200);
  differ(a->sdk_version != b->sdk_version || a->minor_version != b->minor_version, 0x400);
  differ((a->screen_layout & kDir) != (b->screen_layout & kDir), 0x4000);
  differ((a->screen_layout & ~kDir) != (b->screen_layout & ~kDir), 0x800);
  differ(((a->screen_layout2 ^ b->screen_layout2) & ResConfig::kMaskScreenRound) != 0, 0x8000);
  differ(a->color_mode != b->color_mode, 0x10000);
  differ(a->ui_mode != b->ui_mode, 0x1000);
  differ(a->smallest_screen_width_dp != b->smallest_screen_width_dp, 0x2000);
  differ(a->grammatical_inflection != b->grammatical_inflection, 0x20000);
  differ(a->bcp47_locale() != b->bcp47_locale(), 0x4);
  return d;
}
int32_t AA_SYSV co_match(const ResConfig* base, const ResConfig* requested) { return base->match(*requested) ? 1 : 0; }
int32_t AA_SYSV co_is_better(const ResConfig* base, const ResConfig* test, const ResConfig* requested) {
  return base->is_better_than(*test, requested) ? 1 : 0;
}

// --- ANativeActivity ------------------------------------------------------------------------------------

struct NativeCode;
struct Rect {  // ARect
  int32_t left, top, right, bottom;
};

// android/native_activity.h.
struct Callbacks {
  void(AA_SYSV* onStart)(NativeCode*);
  void(AA_SYSV* onResume)(NativeCode*);
  void*(AA_SYSV* onSaveInstanceState)(NativeCode*, size_t* size);
  void(AA_SYSV* onPause)(NativeCode*);
  void(AA_SYSV* onStop)(NativeCode*);
  void(AA_SYSV* onDestroy)(NativeCode*);
  void(AA_SYSV* onWindowFocusChanged)(NativeCode*, int focused);
  void(AA_SYSV* onNativeWindowCreated)(NativeCode*, void* window);
  void(AA_SYSV* onNativeWindowResized)(NativeCode*, void* window);
  void(AA_SYSV* onNativeWindowRedrawNeeded)(NativeCode*, void* window);
  void(AA_SYSV* onNativeWindowDestroyed)(NativeCode*, void* window);
  void(AA_SYSV* onInputQueueCreated)(NativeCode*, InputQueue* queue);
  void(AA_SYSV* onInputQueueDestroyed)(NativeCode*, InputQueue* queue);
  void(AA_SYSV* onContentRectChanged)(NativeCode*, const Rect* rect);
  void(AA_SYSV* onConfigurationChanged)(NativeCode*);
  void(AA_SYSV* onLowMemory)(NativeCode*);
};
struct Activity {
  Callbacks* callbacks;
  JavaVM* vm;
  JNIEnv* env;
  jobject clazz;  // the NativeActivity object, despite its name
  const char* internal_data_path;
  const char* external_data_path;
  int32_t sdk_version;
  void* instance;
  void* asset_manager;
  const char* obb_path;
};
using CreateFunc = void(AA_SYSV*)(NativeCode* activity, void* saved_state, size_t saved_state_size);

struct NativeCode : Activity {
  Callbacks table{};
  std::string internal_data, external_data, obb;
  jobject java_asset_manager = nullptr;
  int64_t main_queue = 0;
  void* window = nullptr;  // ANativeWindow, one reference held
  // Recorded only when surfaceChanged brings another window: after surfaceCreated they are still
  // unset, so that the surfaceChanged that follows it calls onNativeWindowResized, as on Android.
  int32_t window_width = 0, window_height = 0;
};

std::string g_error;  // getDlError; the main thread's

std::mutex g_activities_lock;
std::set<NativeCode*>& activities() {
  static auto* s = new std::set<NativeCode*>;  // never destroyed
  return *s;
}

void window_release(void* w) { shim<void AA_SYSV(void*)>("ANativeWindow_release")(w); }
int32_t window_width(void* w) { return shim<int32_t AA_SYSV(void*)>("ANativeWindow_getWidth")(w); }
int32_t window_height(void* w) { return shim<int32_t AA_SYSV(void*)>("ANativeWindow_getHeight")(w); }

NativeCode* code_of(jlong handle) { return reinterpret_cast<NativeCode*>(intptr_t(handle)); }

// The window of a Surface as the activity's; the previous one is given back to the caller.
void* set_surface(JNIEnv* env, NativeCode* code, jobject surface) {
  void* previous = code->window;
  code->window = surface ? shim<void* AA_SYSV(JNIEnv*, jobject)>("ANativeWindow_fromSurface")(env, surface) : nullptr;
  return previous;
}

jlong AA_SYSV na_load(JNIEnv* env, jobject thiz, jstring path, jstring function, jobject message_queue,
                      jstring internal_dir, jstring obb_dir, jstring external_dir, jint sdk, jobject assets,
                      jbyteArray saved_state, jobject /*class_loader*/, jstring /*library_path*/) {
  Jni j(env);
  g_runtime = &rt::runtime_of(env);
  void* create = nullptr;
  g_error.clear();
  const std::string library = j.utf8(path), name = j.utf8(function);
  with_runtime([&] { create = native_library_symbol(*g_runtime.load(), library, name, g_error); });
  if (!create) {
    aa::log::print_error("W/NativeActivity: %s\n", g_error.c_str());
    return 0;
  }
  auto code = std::make_unique<NativeCode>();
  code->main_queue = message_queue_of(j, message_queue);
  if (code->main_queue == 0) {
    g_error = "Unable to retrieve native MessageQueue";
    aa::log::print_error("W/NativeActivity: %s\n", g_error.c_str());
    return 0;
  }
  code->callbacks = &code->table;
  j.f->GetJavaVM(env, &code->vm);
  code->env = env;
  code->clazz = j.f->NewGlobalRef(env, thiz);
  code->internal_data = j.utf8(internal_dir), code->external_data = j.utf8(external_dir), code->obb = j.utf8(obb_dir);
  code->internal_data_path = code->internal_data.c_str();
  code->external_data_path = code->external_data.c_str();  // "" rather than null, as on Android
  code->obb_path = code->obb.c_str();
  code->sdk_version = sdk;
  code->java_asset_manager = j.f->NewGlobalRef(env, assets);
  code->asset_manager = am_from_java(env, assets);
  std::vector<uint8_t> state;
  if (saved_state) {
    state.resize(size_t(j.f->GetArrayLength(env, saved_state)));
    j.f->GetByteArrayRegion(env, saved_state, 0, jsize(state.size()), reinterpret_cast<jbyte*>(state.data()));
  }
  NativeCode* c = code.release();
  {
    std::lock_guard<std::mutex> guard(g_activities_lock);
    activities().insert(c);
  }
  reinterpret_cast<CreateFunc>(create)(c, saved_state ? state.data() : nullptr, state.size());
  return jlong(reinterpret_cast<intptr_t>(c));
}

jstring AA_SYSV na_error(JNIEnv* env, jobject) {
  jstring error = env->functions->NewStringUTF(env, g_error.c_str());
  g_error.clear();
  return error;
}

void AA_SYSV na_unload(JNIEnv* env, jobject, jlong handle) {
  NativeCode* c = code_of(handle);
  if (!c) return;
  if (c->table.onDestroy) c->table.onDestroy(c);
  {
    std::lock_guard<std::mutex> guard(g_activities_lock);
    activities().erase(c);
  }
  if (void* w = set_surface(env, c, nullptr)) window_release(w);
  env->functions->DeleteGlobalRef(env, c->clazz);
  env->functions->DeleteGlobalRef(env, c->java_asset_manager);
  delete c;
}

// The callbacks that take the activity alone.
template <void(AA_SYSV* Callbacks::*Callback)(NativeCode*)>
void AA_SYSV na_plain(JNIEnv*, jobject, jlong handle) {
  NativeCode* c = code_of(handle);
  if (c && c->table.*Callback) (c->table.*Callback)(c);
}

jbyteArray AA_SYSV na_save_state(JNIEnv* env, jobject, jlong handle) {
  NativeCode* c = code_of(handle);
  if (!c || !c->table.onSaveInstanceState) return nullptr;
  size_t size = 0;
  void* state = c->table.onSaveInstanceState(c, &size);
  if (!state) return nullptr;
  jbyteArray out = size > 0 ? env->functions->NewByteArray(env, jsize(size)) : nullptr;
  if (out) env->functions->SetByteArrayRegion(env, out, 0, jsize(size), static_cast<const jbyte*>(state));
  shim<void AA_SYSV(void*)>("free")(state);  // the application's malloc
  return out;
}

void AA_SYSV na_focus(JNIEnv*, jobject, jlong handle, jboolean focused) {
  NativeCode* c = code_of(handle);
  if (c && c->table.onWindowFocusChanged) c->table.onWindowFocusChanged(c, focused ? 1 : 0);
}

void window_created(NativeCode* c) {
  if (c->table.onNativeWindowCreated) c->table.onNativeWindowCreated(c, c->window);
}

void AA_SYSV na_surface_created(JNIEnv* env, jobject, jlong handle, jobject surface) {
  NativeCode* c = code_of(handle);
  if (!c) return;
  if (void* w = set_surface(env, c, surface)) window_release(w);
  if (c->window) window_created(c);
}
void AA_SYSV na_surface_changed(JNIEnv* env, jobject, jlong handle, jobject surface, jint, jint, jint) {
  NativeCode* c = code_of(handle);
  if (!c) return;
  void* old = set_surface(env, c, surface);
  if (old != c->window) {
    if (old && c->table.onNativeWindowDestroyed) c->table.onNativeWindowDestroyed(c, old);
    if (c->window) {
      window_created(c);
      c->window_width = window_width(c->window), c->window_height = window_height(c->window);
    }
  } else if (c->window && (window_width(c->window) != c->window_width || window_height(c->window) != c->window_height)) {
    if (c->table.onNativeWindowResized) c->table.onNativeWindowResized(c, c->window);
  }
  if (old) window_release(old);
}
void AA_SYSV na_surface_redraw(JNIEnv*, jobject, jlong handle, jobject) {
  NativeCode* c = code_of(handle);
  if (c && c->window && c->table.onNativeWindowRedrawNeeded) c->table.onNativeWindowRedrawNeeded(c, c->window);
}
void AA_SYSV na_surface_destroyed(JNIEnv* env, jobject, jlong handle) {
  NativeCode* c = code_of(handle);
  if (!c) return;
  if (c->window && c->table.onNativeWindowDestroyed) c->table.onNativeWindowDestroyed(c, c->window);
  if (void* w = set_surface(env, c, nullptr)) window_release(w);
}
void AA_SYSV na_queue_created(JNIEnv*, jobject, jlong handle, jlong queue) {
  NativeCode* c = code_of(handle);
  if (c && c->table.onInputQueueCreated) c->table.onInputQueueCreated(c, queue_of(queue));
}
void AA_SYSV na_queue_destroyed(JNIEnv*, jobject, jlong handle, jlong queue) {
  NativeCode* c = code_of(handle);
  if (c && c->table.onInputQueueDestroyed) c->table.onInputQueueDestroyed(c, queue_of(queue));
}
void AA_SYSV na_content_rect(JNIEnv*, jobject, jlong handle, jint x, jint y, jint width, jint height) {
  NativeCode* c = code_of(handle);
  if (!c || !c->table.onContentRectChanged) return;
  const Rect rect{x, y, x + width, y + height};
  c->table.onContentRectChanged(c, &rect);
}

// ANativeActivity_*, from any thread: a method of the activity, called on the main thread.
void on_activity(NativeCode* c, const char* method, const char* sig, std::initializer_list<int32_t> args) {
  if (!c) return;
  post_to_queue(c->main_queue, [c, method, sig, ints = std::vector<int32_t>(args)](JNIEnv* env) {
    {
      std::lock_guard<std::mutex> guard(g_activities_lock);
      if (!activities().count(c)) return;  // destroyed meanwhile
    }
    if (ints.size() == 2) {
      Jni(env).call(c->clazz, method, sig, {ints[0], ints[1]});
    } else if (ints.size() == 1) {
      Jni(env).call(c->clazz, method, sig, {ints[0]});
    } else {
      Jni(env).call(c->clazz, method, sig);
    }
  });
}
void AA_SYSV aa_finish(NativeCode* c) { on_activity(c, "finish", "()V", {}); }
void AA_SYSV aa_window_format(NativeCode* c, int32_t format) { on_activity(c, "setWindowFormat", "(I)V", {format}); }
void AA_SYSV aa_window_flags(NativeCode* c, uint32_t add, uint32_t remove) {
  on_activity(c, "setWindowFlags", "(II)V", {int32_t(add), int32_t(add | remove)});
}
void AA_SYSV aa_show_input(NativeCode* c, uint32_t flags) { on_activity(c, "showIme", "(I)V", {int32_t(flags)}); }
void AA_SYSV aa_hide_input(NativeCode* c, uint32_t flags) { on_activity(c, "hideIme", "(I)V", {int32_t(flags)}); }

using Symbols = std::unordered_map<std::string_view, void*>;

const Symbols& symbols() {
  using M = MotionEvent;
  using E = InputEvent;
  using C = ResConfig;
  static const auto* all = new Symbols{
      {"AInputEvent_getType", addr(&ie_type)},
      {"AInputEvent_getDeviceId", addr(&ie_device)},
      {"AInputEvent_getSource", addr(&ie_source)},
      {"AInputEvent_toJava", addr(&ie_to_java)},
      {"AInputEvent_release", addr(&ie_release)},
      {"AKeyEvent_fromJava", addr(&ke_from_java)},
      {"AMotionEvent_fromJava", addr(&me_from_java)},
      {"AKeyEvent_getAction", addr(&ke_int<&E::action>)},
      {"AKeyEvent_getFlags", addr(&ke_int<&E::flags>)},
      {"AKeyEvent_getKeyCode", addr(&ke_int<&E::key_code>)},
      {"AKeyEvent_getScanCode", addr(&ke_int<&E::scan_code>)},
      {"AKeyEvent_getMetaState", addr(&ke_int<&E::meta_state>)},
      {"AKeyEvent_getRepeatCount", addr(&ke_int<&E::repeat_count>)},
      {"AKeyEvent_getDownTime", addr(&ke_long<&E::down_time>)},
      {"AKeyEvent_getEventTime", addr(&ke_long<&E::event_time>)},
      {"AMotionEvent_getAction", addr(&me_int<static_cast<int32_t (M::*)() const>(&M::action)>)},
      {"AMotionEvent_getFlags", addr(&me_int<&M::flags>)},
      {"AMotionEvent_getMetaState", addr(&me_int<&M::meta_state>)},
      {"AMotionEvent_getButtonState", addr(&me_int<&M::button_state>)},
      {"AMotionEvent_getEdgeFlags", addr(&me_int<&M::edge_flags>)},
      {"AMotionEvent_getActionButton", addr(&me_int<&M::action_button>)},
      {"AMotionEvent_getClassification", addr(&me_int<&M::classification>)},
      {"AMotionEvent_getDownTime", addr(&me_long<&M::down_time>)},
      {"AMotionEvent_getEventTime", addr(&me_long<&M::event_time>)},
      {"AMotionEvent_getXOffset", addr(&me_float<&M::raw_x_offset>)},
      {"AMotionEvent_getYOffset", addr(&me_float<&M::raw_y_offset>)},
      {"AMotionEvent_getXPrecision", addr(&me_float<&M::x_precision>)},
      {"AMotionEvent_getYPrecision", addr(&me_float<&M::y_precision>)},
      {"AMotionEvent_getPointerCount", addr(&me_pointer_count)},
      {"AMotionEvent_getPointerId", addr(&me_pointer_id)},
      {"AMotionEvent_getToolType", addr(&me_tool_type)},
      {"AMotionEvent_getHistorySize", addr(&me_history_size)},
      {"AMotionEvent_getHistoricalEventTime", addr(&me_historical_time)},
      {"AMotionEvent_getAxisValue", addr(&me_axis_value)},
      {"AMotionEvent_getHistoricalAxisValue", addr(&me_historical_axis_value)},
      {"AMotionEvent_getRawX", addr(&me_raw_axis<kAxisX>)},
      {"AMotionEvent_getRawY", addr(&me_raw_axis<kAxisY>)},
      {"AMotionEvent_getHistoricalRawX", addr(&me_historical_raw_axis<kAxisX>)},
      {"AMotionEvent_getHistoricalRawY", addr(&me_historical_raw_axis<kAxisY>)},
#define AA_AXIS(name, axis)                                      \
  {"AMotionEvent_get" name, addr(&me_axis<axis>)},               \
  {"AMotionEvent_getHistorical" name, addr(&me_historical_axis<axis>)}
      AA_AXIS("X", kAxisX), AA_AXIS("Y", kAxisY), AA_AXIS("Pressure", 2), AA_AXIS("Size", 3),
      AA_AXIS("TouchMajor", 4), AA_AXIS("TouchMinor", 5), AA_AXIS("ToolMajor", 6), AA_AXIS("ToolMinor", 7),
      AA_AXIS("Orientation", 8),
#undef AA_AXIS
      {"AInputQueue_attachLooper", addr(&iq_attach)},
      {"AInputQueue_detachLooper", addr(&iq_detach)},
      {"AInputQueue_hasEvents", addr(&iq_has_events)},
      {"AInputQueue_getEvent", addr(&iq_get_event)},
      {"AInputQueue_preDispatchEvent", addr(&iq_pre_dispatch)},
      {"AInputQueue_finishEvent", addr(&iq_finish)},
      {"AInputQueue_fromJava", addr(&iq_from_java)},
      {"AAssetManager_fromJava", addr(&am_from_java)},
      {"AAssetManager_open", addr(&am_open)},
      {"AAssetManager_openDir", addr(&am_open_dir)},
      {"AAssetDir_getNextFileName", addr(&ad_next)},
      {"AAssetDir_rewind", addr(&ad_rewind)},
      {"AAssetDir_close", addr(&ad_close)},
      {"AAsset_read", addr(&as_read)},
      {"AAsset_seek", addr(&as_seek)},
      {"AAsset_seek64", addr(&as_seek)},
      {"AAsset_close", addr(&as_close)},
      {"AAsset_getBuffer", addr(&as_buffer)},
      {"AAsset_getLength", addr(&as_length)},
      {"AAsset_getLength64", addr(&as_length)},
      {"AAsset_getRemainingLength", addr(&as_remaining)},
      {"AAsset_getRemainingLength64", addr(&as_remaining)},
      {"AAsset_openFileDescriptor", addr(&as_open_fd)},
      {"AAsset_openFileDescriptor64", addr(&as_open_fd)},
      {"AAsset_isAllocated", addr(&as_is_allocated)},
      {"AConfiguration_new", addr(&co_new)},
      {"AConfiguration_delete", addr(&co_delete)},
      {"AConfiguration_copy", addr(&co_copy)},
      {"AConfiguration_fromAssetManager", addr(&co_from_manager)},
      {"AConfiguration_diff", addr(&co_diff)},
      {"AConfiguration_match", addr(&co_match)},
      {"AConfiguration_isBetterThan", addr(&co_is_better)},
      {"AConfiguration_getMnc", addr(&co_get_mnc)},
      {"AConfiguration_setMnc", addr(&co_set_mnc)},
      {"AConfiguration_getLanguage", addr(&co_get_language)},
      {"AConfiguration_setLanguage", addr(&co_set_language)},
      {"AConfiguration_getCountry", addr(&co_get_country)},
      {"AConfiguration_setCountry", addr(&co_set_country)},
#define AA_FIELD(name, field)                            \
  {"AConfiguration_get" name, addr(&co_get<&C::field>)}, \
  {"AConfiguration_set" name, addr(&co_set<&C::field>)}
#define AA_BITS(name, field, mask, shift)                                 \
  {"AConfiguration_get" name, addr(&co_get_bits<&C::field, mask, shift>)}, \
  {"AConfiguration_set" name, addr(&co_set_bits<&C::field, mask, shift>)}
      AA_FIELD("Mcc", mcc), AA_FIELD("Orientation", orientation), AA_FIELD("Touchscreen", touchscreen),
      AA_FIELD("Density", density), AA_FIELD("Keyboard", keyboard), AA_FIELD("Navigation", navigation),
      AA_FIELD("SdkVersion", sdk_version), AA_FIELD("ScreenWidthDp", screen_width_dp),
      AA_FIELD("ScreenHeightDp", screen_height_dp), AA_FIELD("SmallestScreenWidthDp", smallest_screen_width_dp),
      AA_FIELD("GrammaticalGender", grammatical_inflection), AA_BITS("KeysHidden", input_flags, 0x03, 0),
      AA_BITS("NavHidden", input_flags, 0x0c, 2), AA_BITS("ScreenSize", screen_layout, 0x0f, 0),
      AA_BITS("ScreenLong", screen_layout, 0x30, 4), AA_BITS("LayoutDirection", screen_layout, 0xc0, 6),
      AA_BITS("ScreenRound", screen_layout2, 0x03, 0), AA_BITS("UiModeType", ui_mode, 0x0f, 0),
      AA_BITS("UiModeNight", ui_mode, 0x30, 4),
#undef AA_FIELD
#undef AA_BITS
      {"ANativeActivity_finish", addr(&aa_finish)},
      {"ANativeActivity_setWindowFormat", addr(&aa_window_format)},
      {"ANativeActivity_setWindowFlags", addr(&aa_window_flags)},
      {"ANativeActivity_showSoftInput", addr(&aa_show_input)},
      {"ANativeActivity_hideSoftInput", addr(&aa_hide_input)},
  };
  return *all;
}

}  // namespace

void* activity_symbol(std::string_view name) {
  auto it = symbols().find(name);
  return it == symbols().end() ? nullptr : it->second;
}

void attach_native_activities(rt::Runtime& rt) { g_runtime = &rt; }

void register_framework_native_activity(rt::NativeRegistry& r) {
  const char* k = "Landroid/app/NativeActivity;";
  r.bind_jni(k, "loadNativeCode",
             "(Ljava/lang/String;Ljava/lang/String;Landroid/os/MessageQueue;Ljava/lang/String;Ljava/lang/String;"
             "Ljava/lang/String;ILandroid/content/res/AssetManager;[BLjava/lang/ClassLoader;Ljava/lang/String;)J",
             addr(&na_load));
  r.bind_jni(k, "getDlError", "()Ljava/lang/String;", addr(&na_error));
  r.bind_jni(k, "unloadNativeCode", "(J)V", addr(&na_unload));
  r.bind_jni(k, "onStartNative", "(J)V", addr(&na_plain<&Callbacks::onStart>));
  r.bind_jni(k, "onResumeNative", "(J)V", addr(&na_plain<&Callbacks::onResume>));
  r.bind_jni(k, "onSaveInstanceStateNative", "(J)[B", addr(&na_save_state));
  r.bind_jni(k, "onPauseNative", "(J)V", addr(&na_plain<&Callbacks::onPause>));
  r.bind_jni(k, "onStopNative", "(J)V", addr(&na_plain<&Callbacks::onStop>));
  r.bind_jni(k, "onConfigurationChangedNative", "(J)V", addr(&na_plain<&Callbacks::onConfigurationChanged>));
  r.bind_jni(k, "onLowMemoryNative", "(J)V", addr(&na_plain<&Callbacks::onLowMemory>));
  r.bind_jni(k, "onWindowFocusChangedNative", "(JZ)V", addr(&na_focus));
  r.bind_jni(k, "onSurfaceCreatedNative", "(JLandroid/view/Surface;)V", addr(&na_surface_created));
  r.bind_jni(k, "onSurfaceChangedNative", "(JLandroid/view/Surface;III)V", addr(&na_surface_changed));
  r.bind_jni(k, "onSurfaceRedrawNeededNative", "(JLandroid/view/Surface;)V", addr(&na_surface_redraw));
  r.bind_jni(k, "onSurfaceDestroyedNative", "(J)V", addr(&na_surface_destroyed));
  r.bind_jni(k, "onInputQueueCreatedNative", "(JJ)V", addr(&na_queue_created));
  r.bind_jni(k, "onInputQueueDestroyedNative", "(JJ)V", addr(&na_queue_destroyed));
  r.bind_jni(k, "onContentRectChangedNative", "(JIIII)V", addr(&na_content_rect));

  const char* q = "Landroid/view/InputQueue;";
  r.bind_jni(q, "nativeInit", "(Ljava/lang/ref/WeakReference;Landroid/os/MessageQueue;)J", addr(&queue_init));
  r.bind_jni(q, "nativeDispose", "(J)V", addr(&queue_dispose));
  r.bind_jni(q, "nativeSendKeyEvent", "(JLandroid/view/KeyEvent;Z)J", addr(&queue_send_key));
  r.bind_jni(q, "nativeSendMotionEvent", "(JLandroid/view/MotionEvent;)J", addr(&queue_send_motion));
}

}  // namespace aa::bridge
