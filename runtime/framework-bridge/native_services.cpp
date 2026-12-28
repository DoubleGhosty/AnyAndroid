// The families of libandroid over the services of the system (frameworks/base/native/android at android-17.0.0_r1):
// - APermissionManager (permission_manager.cpp), AActivityManager (activity_manager.cpp, for the platform's own
//   libraries): the "activity" service;
// - AStorageManager (storage_manager.cpp): the "mount" service, on a device whose vold mounts no OBB;
// - ADynamicInstrumentationManager (dynamic_instrumentation_manager.cpp): without its service;
// - ASharedMemory_dupFromJava (sharedmem.cpp).
//
// Android's libandroid talks to the services by Binder; here it calls their interfaces in Java.
#include <climits>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dex-engine/jni.h"
#include "framework-bridge/native_symbols.h"
#include "framework-bridge/opensles_track.h"  // run_native_thread

namespace aa::bridge {

namespace {

// JNI on the calling thread, which may have been in the middle of anything: its pending exception comes back, the local
// references go.
class Java {
 public:
  explicit Java(rt::Runtime& rt) : e_(rt::jni_env(rt)), f_(e_->functions), pending_(f_->ExceptionOccurred(e_)) {
    f_->ExceptionClear(e_);
    f_->PushLocalFrame(e_, 32);
  }
  ~Java() {
    f_->ExceptionClear(e_);
    f_->PopLocalFrame(e_, nullptr);
    if (pending_) f_->Throw(e_, pending_), f_->DeleteLocalRef(e_, pending_);
  }
  Java(const Java&) = delete;
  Java& operator=(const Java&) = delete;

  jobject string(const char* s) const { return s ? f_->NewStringUTF(e_, s) : nullptr; }
  static jvalue value(jobject o) {
    jvalue v{};
    v.l = o;
    return v;
  }
  static jvalue value(int32_t i) {
    jvalue v{};
    v.i = i;
    return v;
  }
  static jvalue value(int64_t j) {
    jvalue v{};
    v.j = j;
    return v;
  }
  template <typename... A>
  jobject static_object(const char* type, const char* name, const char* signature, A... args) const {
    jclass c = f_->FindClass(e_, type);
    jmethodID m = c ? f_->GetStaticMethodID(e_, c, name, signature) : nullptr;
    const jvalue values[sizeof...(A) + 1] = {value(args)...};
    return m ? f_->CallStaticObjectMethodA(e_, c, m, values) : nullptr;
  }
  template <typename... A>
  jobject object(jobject on, const char* type, const char* name, const char* signature, A... args) const {
    jmethodID m = method(on, type, name, signature);
    const jvalue values[sizeof...(A) + 1] = {value(args)...};
    return m ? f_->CallObjectMethodA(e_, on, m, values) : nullptr;
  }
  template <typename... A>
  int32_t integer(jobject on, const char* type, const char* name, const char* signature, A... args) const {
    jmethodID m = method(on, type, name, signature);
    const jvalue values[sizeof...(A) + 1] = {value(args)...};
    return m ? f_->CallIntMethodA(e_, on, m, values) : 0;
  }
  template <typename... A>
  bool boolean(jobject on, const char* type, const char* name, const char* signature, A... args) const {
    jmethodID m = method(on, type, name, signature);
    const jvalue values[sizeof...(A) + 1] = {value(args)...};
    return m && f_->CallBooleanMethodA(e_, on, m, values) != 0;
  }
  jobject object_field(jobject on, const char* name, const char* type) const {
    jclass c = f_->GetObjectClass(e_, on);
    jfieldID id = f_->GetFieldID(e_, c, name, type);
    return id ? f_->GetObjectField(e_, on, id) : nullptr;
  }
  int32_t int_field(jobject on, const char* name) const {
    jclass c = f_->GetObjectClass(e_, on);
    jfieldID id = f_->GetFieldID(e_, c, name, "I");
    return id ? f_->GetIntField(e_, on, id) : 0;
  }
  std::string utf8(jobject s) const {
    if (!s) return {};
    const char* chars = f_->GetStringUTFChars(e_, static_cast<jstring>(s), nullptr);
    std::string out = chars ? chars : "";
    if (chars) f_->ReleaseStringUTFChars(e_, static_cast<jstring>(s), chars);
    return out;
  }
  std::vector<std::string> strings(jobject array) const {
    std::vector<std::string> out;
    const jsize n = array ? f_->GetArrayLength(e_, static_cast<jarray>(array)) : 0;
    for (jsize i = 0; i < n; ++i) {
      jobject s = f_->GetObjectArrayElement(e_, static_cast<jobjectArray>(array), i);
      if (s) out.push_back(utf8(s));
      f_->DeleteLocalRef(e_, s);
    }
    return out;
  }
  void forget(jobject o) const { f_->DeleteLocalRef(e_, o); }
  // Whether the last call threw, and what: the exception is cleared.
  bool threw(const char* type = "java/lang/Throwable") {
    if (jthrowable t = f_->ExceptionOccurred(e_)) {
      f_->ExceptionClear(e_);
      thrown_ = t;
    }
    if (!thrown_) return false;
    jclass c = f_->FindClass(e_, type);
    return c && f_->IsInstanceOf(e_, thrown_, c);
  }

 private:
  jmethodID method(jobject on, const char* type, const char* name, const char* signature) const {
    jclass c = on ? f_->FindClass(e_, type) : nullptr;
    return c ? f_->GetMethodID(e_, c, name, signature) : nullptr;
  }
  JNIEnv* e_;
  const JNINativeInterface* f_;
  jthrowable pending_;
  jthrowable thrown_ = nullptr;
};

// libutils' status_t: negative Linux errno values.
constexpr int32_t kOk = 0, kPermissionDenied = -1, kBadValue = -22, kInvalidOperation = -38, kUnknownError = INT32_MIN;

constexpr const char* kActivityManager = "android/app/IActivityManager";
jobject activity_manager(const Java& java) {
  return java.static_object("android/app/ActivityManager", "getService", "()Landroid/app/IActivityManager;");
}
int32_t check_permission(Java& java, jobject service, const char* permission, int32_t pid, int32_t uid) {
  // ActivityManagerService.checkPermission is this one for Context.DEVICE_ID_DEFAULT.
  return java.integer(service, kActivityManager, "checkPermissionForDevice", "(Ljava/lang/String;III)I", java.string(permission),
                      pid, uid, int32_t(0));
}
int32_t this_pid() { return shim_function<int AA_SYSV()>("getpid")(); }
int32_t this_uid() { return int32_t(shim_function<uint32_t AA_SYSV()>("getuid")()); }

// --- APermissionManager ---------------------------------------------------------------------------

int32_t AA_SYSV permission_check(const char* permission, int32_t pid, uint32_t uid, int32_t* result) {
  constexpr int32_t kStatusOk = 0, kStatusUnknown = -1, kStatusUnavailable = -2;  // PERMISSION_MANAGER_STATUS_*
  int32_t status = kStatusUnavailable, value = 0;
  with_native_runtime([&](rt::Runtime& rt) {
    Java java(rt);
    jobject service = activity_manager(java);
    if (java.threw() || !service) return;
    value = check_permission(java, service, permission, pid, int32_t(uid));
    status = !java.threw() ? kStatusOk : java.threw("android/os/DeadObjectException") ? kStatusUnavailable : kStatusUnknown;
  });
  if (status == kStatusOk) *result = value;
  return status;
}

// --- AActivityManager -----------------------------------------------------------------------------

constexpr const char* kActivityTag = "AActivityManager";

// What ActivityManagerService asks of its callers (enforceCallingPermission): a signature permission, which no
// application of the user has. Its refusal is a SecurityException.
bool allowed(Java& java, jobject service, const char* permission) {
  return service && check_permission(java, service, permission, this_pid(), this_uid()) == 0 && !java.threw();
}

bool AA_SYSV am_uid_active(uint32_t uid) {
  bool active = false;
  with_native_runtime([&](rt::Runtime& rt) {
    Java java(rt);
    jobject service = activity_manager(java);
    if (!allowed(java, service, "android.permission.PACKAGE_USAGE_STATS")) return;
    active = java.boolean(service, kActivityManager, "isUidActive", "(ILjava/lang/String;)Z", int32_t(uid), java.string("libandroid"));
    if (java.threw()) active = false;
  });
  return active;
}

// UidObserver::procStateToImportance, on ProcessStateEnum.aidl: a state that is unknown (-1, of a refused caller too)
// is FOREGROUND there.
int32_t importance_of(int32_t state) {
  if (state == 20 /* NONEXISTENT */) return 1000;   // AACTIVITYMANAGER_IMPORTANCE_GONE
  if (state >= 14 /* HOME */) return 400;           // CACHED
  if (state == 13 /* HEAVY_WEIGHT */) return 350;   // CANT_SAVE_STATE
  if (state >= 12 /* TOP_SLEEPING */) return 325;   // TOP_SLEEPING
  if (state >= 10 /* SERVICE */) return 300;        // SERVICE
  if (state >= 8 /* TRANSIENT_BACKGROUND */) return 230;  // PERCEPTIBLE
  if (state >= 6 /* IMPORTANT_FOREGROUND */) return 200;  // VISIBLE
  if (state >= 4 /* FOREGROUND_SERVICE */) return 125;    // FOREGROUND_SERVICE
  return 100;                                       // FOREGROUND
}
int32_t AA_SYSV am_uid_importance(uint32_t uid) {
  int32_t state = -1;  // PROCESS_STATE_UNKNOWN
  with_native_runtime([&](rt::Runtime& rt) {
    Java java(rt);
    jobject service = activity_manager(java);
    if (!allowed(java, service, "android.permission.PACKAGE_USAGE_STATS")) return;
    state = java.integer(service, kActivityManager, "getUidProcessState", "(ILjava/lang/String;)I", int32_t(uid), java.string("libandroid"));
    if (java.threw()) state = -1;
  });
  return importance_of(state);
}

// The observers: refused, as registerUidObserver and registerProcessObserver refuse an application.
void* AA_SYSV am_add_listener(void*, int32_t, void*) {
  native_log(kLogError, kActivityTag, "UidObserver: Failed to register with ActivityManager (err -1)");
  return nullptr;
}
void AA_SYSV am_remove_listener(void*) {}  // null is all that am_add_listener gave

struct ProcessObserver {
  void* callbacks[4] = {};  // onProcessStarted, onForegroundActivitiesChanged, onForegroundServicesChanged, onProcessDied
};
ProcessObserver* AA_SYSV am_create_observer(void* /*cookie*/) { return new ProcessObserver; }
void AA_SYSV am_destroy_observer(ProcessObserver* o) { delete o; }
template <size_t Which>
void AA_SYSV am_observer_callback(ProcessObserver* o, void* callback) {
  if (o) o->callbacks[Which] = callback;
}
int32_t AA_SYSV am_register_observer(ProcessObserver* o) {
  if (!o || !(o->callbacks[0] || o->callbacks[1] || o->callbacks[2] || o->callbacks[3])) return kBadValue;
  native_log(kLogError, kActivityTag, "ProcessObserver: Failed to register with ActivityManager (err -1)");
  return kPermissionDenied;
}
void AA_SYSV am_unregister_observer(ProcessObserver*) {}

struct ProcessInfo {
  int32_t pid = 0;
  uint32_t uid = 0;
  std::string name;
  std::vector<std::string> packages;
  std::vector<const char*> package_names;
  int32_t importance = 0;
};
using ProcessList = std::vector<ProcessInfo>;

int32_t AA_SYSV am_processes(ProcessList** out) {
  if (!out) return kBadValue;
  int32_t status = kInvalidOperation;
  auto list = std::make_unique<ProcessList>();
  with_native_runtime([&](rt::Runtime& rt) {
    Java java(rt);
    jobject service = activity_manager(java);
    if (java.threw() || !service) return;
    jobject found = java.object(service, kActivityManager, "getRunningAppProcesses", "()Ljava/util/List;");
    status = !java.threw() ? kOk : java.threw("java/lang/SecurityException") ? kPermissionDenied : kUnknownError;
    if (status != kOk || !found) return;
    const int32_t n = java.integer(found, "java/util/List", "size", "()I");
    for (int32_t i = 0; i < n; ++i) {
      jobject p = java.object(found, "java/util/List", "get", "(I)Ljava/lang/Object;", i);
      if (java.threw()) {
        status = kUnknownError;
        return;
      }
      if (!p) continue;
      ProcessInfo info;
      info.pid = java.int_field(p, "pid"), info.uid = uint32_t(java.int_field(p, "uid"));
      info.importance = java.int_field(p, "importance");
      jobject name = java.object_field(p, "processName", "Ljava/lang/String;");
      jobject packages = java.object_field(p, "pkgList", "[Ljava/lang/String;");
      info.name = java.utf8(name), info.packages = java.strings(packages);
      java.forget(name), java.forget(packages), java.forget(p);
      list->push_back(std::move(info));
    }
  });
  if (status != kOk) return status;
  for (ProcessInfo& info : *list) {  // where they stay
    for (const std::string& package : info.packages) info.package_names.push_back(package.c_str());
  }
  *out = list.release();
  return kOk;
}
void AA_SYSV am_list_destroy(const ProcessList* l) { delete l; }
size_t AA_SYSV am_list_size(const ProcessList* l) { return l->size(); }
const ProcessInfo* AA_SYSV am_list_get(const ProcessList* l, size_t i) { return i < l->size() ? &(*l)[i] : nullptr; }
int32_t AA_SYSV process_pid(const ProcessInfo* p) { return p->pid; }
uint32_t AA_SYSV process_uid(const ProcessInfo* p) { return p->uid; }
const char* AA_SYSV process_name(const ProcessInfo* p) { return p->name.c_str(); }
const char* const* AA_SYSV process_packages(const ProcessInfo* p, size_t* count) {
  *count = p->package_names.size();
  return p->package_names.empty() ? nullptr : p->package_names.data();
}
int32_t AA_SYSV process_importance(const ProcessInfo* p) { return p->importance; }

// --- AStorageManager ------------------------------------------------------------------------------

constexpr const char* kStorageTag = "NStorage";
using ObbCallback = void(AA_SYSV*)(const char* filename, int32_t state, void* data);

struct StorageManager {};  // the OBB files are the device's: nothing of the caller is kept

StorageManager* AA_SYSV storage_new() {
  bool found = false;
  with_native_runtime([&](rt::Runtime& rt) {
    Java java(rt);
    jobject service = java.static_object("android/os/ServiceManager", "getService", "(Ljava/lang/String;)Landroid/os/IBinder;",
                                         java.string("mount"));
    found = !java.threw() && service;
  });
  if (!found) {
    native_log(kLogError, kStorageTag, "Couldn't get connection to MountService");
    return nullptr;
  }
  return new StorageManager;
}
void AA_SYSV storage_delete(StorageManager* m) { delete m; }

// PackageManagerInternal.isSameApp, or the system itself.
bool owns_package(const std::string& package) {
  const int32_t uid = this_uid();
  if (uid == 1000) return true;  // SYSTEM_UID
  bool same = false;
  with_native_runtime([&](rt::Runtime& rt) {
    Java java(rt);
    jobject manager = java.static_object("android/app/AppGlobals", "getPackageManager", "()Landroid/content/pm/IPackageManager;");
    const int32_t owner = java.integer(manager, "android/content/pm/IPackageManager", "getPackageUid", "(Ljava/lang/String;JI)I",
                                       java.string(package.c_str()), int64_t(0), int32_t(0));
    same = !java.threw() && manager && owner == uid;
  });
  return same;
}

// StorageManagerService's handler: one action after the other, on a thread that is not the caller's.
void run_action(std::function<void()> action) {
  struct Handler {
    std::mutex lock;
    std::deque<std::function<void()>> actions;
    bool running = false;
  };
  static auto* handler = new Handler;  // never destroyed: its thread may outlive main
  {
    std::lock_guard<std::mutex> guard(handler->lock);
    handler->actions.push_back(std::move(action));
    if (std::exchange(handler->running, true)) return;
  }
  const bool started = audio::run_native_thread("StorageManagerS", [] {
    std::unique_lock<std::mutex> guard(handler->lock);
    while (!handler->actions.empty()) {
      const std::function<void()> next = std::move(handler->actions.front());
      handler->actions.pop_front();
      guard.unlock();
      next();
      guard.lock();
    }
    handler->running = false;
  });
  if (!started) {
    std::lock_guard<std::mutex> guard(handler->lock);
    handler->running = false;
  }
}

void AA_SYSV storage_mount(StorageManager*, const char* filename, const char* key, ObbCallback callback, void* data) {
  if (key && key[0] != '\0') {
    native_log(kLogError, kStorageTag, "mounting encrypted OBBs is no longer supported");
    return;
  }
  char canonical[4096];  // PATH_MAX
  if (!shim_function<char* AA_SYSV(const char*, char*)>("realpath")(filename, canonical)) {
    native_log(kLogError, kStorageTag, std::string("mountObb failed to resolve path ") + (filename ? filename : "(null)"));
    return;
  }
  const std::optional<ObbFile> obb = read_obb(canonical);
  if (!obb) {
    native_log(kLogError, kStorageTag, std::string("Couldn't get obb info for ") + canonical);
    return;
  }
  // validateObbInfo: a SecurityException for a file elsewhere, of another user or of another package.
  static const auto* place =
      new std::regex("(/storage/[^/]+/(?:([0-9]+)/)?Android/obb/)([^/]+)/([^/]+\\.obb)", std::regex::ECMAScript | std::regex::icase);
  std::cmatch parts;
  if (!std::regex_match(static_cast<const char*>(canonical), parts, *place) ||
      (parts[2].matched && parts[2].str().find_first_not_of('0') != std::string::npos) || parts[3].str() != obb->package) {
    native_log(kLogDebug, "IMountService", "mountObb caught exception -1");
    return;
  }
  run_action([path = std::string(filename), package = obb->package, callback, data] {
    constexpr int32_t kCouldNotMount = 21, kDenied = 25;  // AOBB_STATE_ERROR_*
    // MountObbAction. No vold: nothing can mount the FAT image of an OBB on a directory, which Android reports so.
    callback(path.c_str(), owns_package(package) ? kCouldNotMount : kDenied, data);
  });
}
// None is mounted: the service only logs it, and calls nobody.
void AA_SYSV storage_unmount(StorageManager*, const char*, int, ObbCallback, void*) {}
int AA_SYSV storage_mounted(StorageManager*, const char*) { return 0; }
// The service's null, which libandroid reads as an empty string.
const char* AA_SYSV storage_mounted_path(StorageManager*, const char*) { return ""; }

// --- ADynamicInstrumentationManager ---------------------------------------------------------------

struct TargetProcess {
  uint32_t uid;
  int32_t pid;
  std::string name;
};
struct MethodDescriptor {
  std::string type, name;
  std::vector<std::string> parameters;
};
struct MethodOffsets {
  std::string container;
  uint64_t container_offset = 0, method_offset = 0;
};
TargetProcess* AA_SYSV di_target_create(uint32_t uid, int32_t pid, const char* name) {
  return new TargetProcess{uid, pid, std::string(std::string_view(name))};
}
void AA_SYSV di_target_destroy(const TargetProcess* t) { delete t; }
MethodDescriptor* AA_SYSV di_method_create(const char* type, const char* name, const char** parameters, size_t count) {
  auto m = std::make_unique<MethodDescriptor>();
  m->type = std::string_view(type), m->name = std::string_view(name);
  for (size_t i = 0; i < count; ++i) m->parameters.emplace_back(std::string_view(parameters[i]));
  return m.release();
}
void AA_SYSV di_method_destroy(const MethodDescriptor* m) { delete m; }
const char* AA_SYSV di_offsets_container(const MethodOffsets* o) { return o->container.c_str(); }
uint64_t AA_SYSV di_offsets_container_offset(const MethodOffsets* o) { return o->container_offset; }
uint64_t AA_SYSV di_offsets_method_offset(const MethodOffsets* o) { return o->method_offset; }
void AA_SYSV di_offsets_destroy(const MethodOffsets* o) { delete o; }
// No "dynamic_instrumentation" service: INVALID_OPERATION, `out` as it was.
int32_t AA_SYSV di_method_offsets(const TargetProcess*, const MethodDescriptor*, const MethodOffsets**) { return kInvalidOperation; }

// --- ASharedMemory --------------------------------------------------------------------------------

int AA_SYSV shared_memory_dup(JNIEnv* env, jobject memory) {
  if (!env || !memory) return -1;
  const JNINativeInterface* f = env->functions;
  jclass c = f->FindClass(env, "android/os/SharedMemory");
  if (!c) native_fatal(nullptr, "Failed to find android.os.SharedMemory");
  int fd = -1;
  if (!f->IsInstanceOf(env, memory, c)) {
    native_log(kLogWarn, nullptr, "ASharedMemory_dupFromJava called with object that's not an instanceof android.os.SharedMemory");
  } else {
    jmethodID get = f->GetMethodID(env, c, "getFd", "()I");
    if (!get) native_fatal(nullptr, "Failed to find method SharedMemory#getFd()");
    fd = f->CallIntMethodA(env, memory, get, nullptr);
    if (fd != -1) fd = shim_function<int AA_SYSV(int, int, ...)>("fcntl")(fd, 1030 /* F_DUPFD_CLOEXEC */, 0);
  }
  f->DeleteLocalRef(env, c);
  return fd;
}

}  // namespace

void* service_symbol(std::string_view name) {
  static const auto* all = new NativeSymbols{
      {"APermissionManager_checkPermission", native_address(&permission_check)},
      {"AActivityManager_isUidActive", native_address(&am_uid_active)},
      {"AActivityManager_getUidImportance", native_address(&am_uid_importance)},
      {"AActivityManager_addUidImportanceListener", native_address(&am_add_listener)},
      {"AActivityManager_removeUidImportanceListener", native_address(&am_remove_listener)},
      {"AActivityManager_createProcessObserver", native_address(&am_create_observer)},
      {"AActivityManager_destroyProcessObserver", native_address(&am_destroy_observer)},
      {"AActivityManager_ProcessObserver_setOnProcessStarted", native_address(&am_observer_callback<0>)},
      {"AActivityManager_ProcessObserver_setOnForegroundActivitiesChanged", native_address(&am_observer_callback<1>)},
      {"AActivityManager_ProcessObserver_setOnForegroundServicesChanged", native_address(&am_observer_callback<2>)},
      {"AActivityManager_ProcessObserver_setOnProcessDied", native_address(&am_observer_callback<3>)},
      {"AActivityManager_registerProcessObserver", native_address(&am_register_observer)},
      {"AActivityManager_unregisterProcessObserver", native_address(&am_unregister_observer)},
      {"AActivityManager_getRunningAppProcesses", native_address(&am_processes)},
      {"AActivityManager_RunningAppProcessInfoList_destroy", native_address(&am_list_destroy)},
      {"AActivityManager_RunningAppProcessInfoList_getSize", native_address(&am_list_size)},
      {"AActivityManager_RunningAppProcessInfoList_get", native_address(&am_list_get)},
      {"ARunningAppProcessInfo_getPid", native_address(&process_pid)},
      {"ARunningAppProcessInfo_getUid", native_address(&process_uid)},
      {"ARunningAppProcessInfo_getProcessName", native_address(&process_name)},
      {"ARunningAppProcessInfo_getPackageList", native_address(&process_packages)},
      {"ARunningAppProcessInfo_getImportance", native_address(&process_importance)},
      {"AStorageManager_new", native_address(&storage_new)},
      {"AStorageManager_delete", native_address(&storage_delete)},
      {"AStorageManager_mountObb", native_address(&storage_mount)},
      {"AStorageManager_unmountObb", native_address(&storage_unmount)},
      {"AStorageManager_isObbMounted", native_address(&storage_mounted)},
      {"AStorageManager_getMountedObbPath", native_address(&storage_mounted_path)},
      {"ADynamicInstrumentationManager_TargetProcess_create", native_address(&di_target_create)},
      {"ADynamicInstrumentationManager_TargetProcess_destroy", native_address(&di_target_destroy)},
      {"ADynamicInstrumentationManager_MethodDescriptor_create", native_address(&di_method_create)},
      {"ADynamicInstrumentationManager_MethodDescriptor_destroy", native_address(&di_method_destroy)},
      {"ADynamicInstrumentationManager_ExecutableMethodFileOffsets_getContainerPath", native_address(&di_offsets_container)},
      {"ADynamicInstrumentationManager_ExecutableMethodFileOffsets_getContainerOffset", native_address(&di_offsets_container_offset)},
      {"ADynamicInstrumentationManager_ExecutableMethodFileOffsets_getMethodOffset", native_address(&di_offsets_method_offset)},
      {"ADynamicInstrumentationManager_ExecutableMethodFileOffsets_destroy", native_address(&di_offsets_destroy)},
      {"ADynamicInstrumentationManager_getExecutableMethodFileOffsets", native_address(&di_method_offsets)},
      {"ASharedMemory_dupFromJava", native_address(&shared_memory_dup)},
  };
  return native_symbol(*all, name);
}

}  // namespace aa::bridge
