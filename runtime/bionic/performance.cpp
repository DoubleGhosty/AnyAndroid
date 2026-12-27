// libandroid's performance hints, system health and thermal state (native/android/performance_hint.cpp,
// system_health.cpp and thermal.cpp at android-17.0.0_r1), for a device whose vendor gives neither the power nor the
// thermal HAL: what HintManagerService and ThermalManagerService answer then. The managers exist; there is no hint
// session and no headroom (ENOTSUP); the thermal status is NONE and never changes, the headroom unknown (NaN).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

// --- Performance hints ----------------------------------------------------------------------------

constexpr int kEPIPE = 32, kENOTSUP = 95;  // Linux errno values
constexpr int kLogError = 6;                // ANDROID_LOG_ERROR
constexpr const char* kHintTag = "perf_hint";
constexpr int kGraphicsPipeline = 1, kAutoCpu = 2, kAutoGpu = 3, kPowerEfficiency = 0;  // hal::SessionMode
constexpr int kMaxGraphicsPipelineThreads = 5;                                           // HintManagerService

struct HintManager {};
HintManager g_hint_manager;
struct HintSession;  // none exists: only null ones come

struct WorkDuration {
  int64_t start = 0, total = 0, cpu = 0, gpu = 0;
};
struct SessionConfig {
  std::vector<int32_t> tids;
  int64_t target = 0;
  uint32_t modes = 0;  // bits, by SessionMode
  void set(int mode, bool on) { modes = on ? modes | 1u << mode : modes & ~(1u << mode); }
  bool has(int mode) const { return modes >> mode & 1; }
};

void check_pointer(const void* p, const char* function, const char* name) {
  if (!p) log_fatal(kHintTag, std::string(function) + ": " + name + " is nullptr");
}
// The text of a value refused (VALIDATE_INT and its other forms).
std::string invalid_value(const char* function, const char* check, int64_t value) {
  return std::string(function) + ": Invalid value. Check failed: (" + check + ") with value: " + std::to_string(value);
}
int refuse(const char* function, const char* check, int64_t value) {
  shim_log(kLogError, kHintTag, invalid_value(function, check, value));
  return kEINVAL;
}
#define CHECK_POINTER(p) check_pointer(p, __func__ + 3, #p)  // the function's name without "bi_"

HintManager* AA_SYSV bi_APerformanceHint_getManager() { return &g_hint_manager; }
int64_t AA_SYSV bi_APerformanceHint_getPreferredUpdateRateNanos(HintManager* manager) {
  CHECK_POINTER(manager);
  return -1;
}
int AA_SYSV bi_APerformanceHint_getMaxGraphicsPipelineThreadsCount(HintManager* manager) {
  CHECK_POINTER(manager);
  return kMaxGraphicsPipelineThreads;
}
bool AA_SYSV bi_APerformanceHint_isFeatureSupported(int /*feature*/) { return false; }

int cannot_create() {
  shim_log(kLogError, kHintTag, "createSessionUsingConfig: PerformanceHint cannot create session. PowerHintSessions are not supported!");
  return kENOTSUP;
}
HintSession* AA_SYSV bi_APerformanceHint_createSession(HintManager* manager, const int32_t* threadIds, size_t /*size*/,
                                                       int64_t /*target*/) {
  CHECK_POINTER(manager);
  CHECK_POINTER(threadIds);
  cannot_create();
  return nullptr;
}
int AA_SYSV bi_APerformanceHint_createSessionUsingConfig(HintManager* manager, SessionConfig* sessionCreationConfig,
                                                         HintSession** sessionOut) {
  CHECK_POINTER(manager);
  CHECK_POINTER(sessionCreationConfig);
  CHECK_POINTER(sessionOut);
  *sessionOut = nullptr;
  const bool cpu = sessionCreationConfig->has(kAutoCpu), gpu = sessionCreationConfig->has(kAutoGpu);
  if ((cpu || gpu) && !sessionCreationConfig->has(kGraphicsPipeline)) {
    log_fatal(kHintTag, "Automatic session timing enabled without graphics pipeline mode");
  }
  if (cpu || gpu) {
    shim_log(kLogError, kHintTag, std::string("Automatic ") + (cpu ? "CPU" : "GPU") + " timing enabled but not supported");
    return kENOTSUP;
  }
  return cannot_create();
}
HintSession* AA_SYSV bi_APerformanceHint_borrowSessionFromJava(void* env, void* sessionObj) {
  CHECK_POINTER(env);
  CHECK_POINTER(sessionObj);
  log_fatal(kHintTag, "Java-wrapped native hint session is nullptr");  // PerformanceHintManager makes none
}

// What a session answers: the checks, then nothing, since only a null one can come.
int AA_SYSV bi_APerformanceHint_updateTargetWorkDuration(HintSession* session, int64_t targetDurationNanos) {
  CHECK_POINTER(session);
  return targetDurationNanos >= 0 ? kENOTSUP : refuse(__func__ + 3, "targetDurationNanos >= 0", targetDurationNanos);
}
int AA_SYSV bi_APerformanceHint_reportActualWorkDuration(HintSession* session, int64_t actualDurationNanos) {
  CHECK_POINTER(session);
  return actualDurationNanos > 0 ? kENOTSUP : refuse(__func__ + 3, "actualDurationNanos > 0", actualDurationNanos);
}
int AA_SYSV bi_APerformanceHint_reportActualWorkDuration2(HintSession* session, WorkDuration* workDurationPtr) {
  CHECK_POINTER(session);
  CHECK_POINTER(workDurationPtr);
  return kENOTSUP;
}
void AA_SYSV bi_APerformanceHint_closeSession(HintSession* session) { CHECK_POINTER(session); }
int AA_SYSV bi_APerformanceHint_setThreads(HintSession* session, const int32_t* threadIds, size_t /*size*/) {
  CHECK_POINTER(session);
  CHECK_POINTER(threadIds);
  return kENOTSUP;
}
int AA_SYSV bi_APerformanceHint_setPreferPowerEfficiency(HintSession* session, bool /*enabled*/) {
  CHECK_POINTER(session);
  return kENOTSUP;
}
int AA_SYSV bi_APerformanceHint_setNativeSurfaces(HintSession* session, void** /*windows*/, size_t, void** /*controls*/, size_t) {
  CHECK_POINTER(session);
  return kENOTSUP;
}
int notify_workload(HintSession* session, const char* debugName, const char* function) {
  check_pointer(session, function, "session");
  check_pointer(debugName, function, "debugName");
  return kENOTSUP;
}
int AA_SYSV bi_APerformanceHint_notifyWorkloadIncrease(HintSession* session, bool, bool, const char* debugName) {
  return notify_workload(session, debugName, __func__ + 3);
}
int AA_SYSV bi_APerformanceHint_notifyWorkloadReset(HintSession* session, bool, bool, const char* debugName) {
  return notify_workload(session, debugName, __func__ + 3);
}
int AA_SYSV bi_APerformanceHint_notifyWorkloadSpike(HintSession* session, bool, bool, const char* debugName) {
  return notify_workload(session, debugName, __func__ + 3);
}

WorkDuration* AA_SYSV bi_AWorkDuration_create() { return new WorkDuration(); }
void AA_SYSV bi_AWorkDuration_release(WorkDuration* aWorkDuration) {
  CHECK_POINTER(aWorkDuration);
  delete aWorkDuration;
}
// The setters: a value that makes no sense is logged, and kept.
void set_duration(WorkDuration* aWorkDuration, int64_t WorkDuration::* field, int64_t value, bool valid, const char* function,
                  const char* check) {
  check_pointer(aWorkDuration, function, "aWorkDuration");
  if (!valid) shim_log(kLogError, kHintTag, invalid_value(function, check, value));
  aWorkDuration->*field = value;
}
void AA_SYSV bi_AWorkDuration_setActualTotalDurationNanos(WorkDuration* d, int64_t v) {
  set_duration(d, &WorkDuration::total, v, v > 0, __func__ + 3, "actualTotalDurationNanos > 0");
}
void AA_SYSV bi_AWorkDuration_setWorkPeriodStartTimestampNanos(WorkDuration* d, int64_t v) {
  set_duration(d, &WorkDuration::start, v, v > 0, __func__ + 3, "workPeriodStartTimestampNanos > 0");
}
void AA_SYSV bi_AWorkDuration_setActualCpuDurationNanos(WorkDuration* d, int64_t v) {
  set_duration(d, &WorkDuration::cpu, v, v >= 0, __func__ + 3, "actualCpuDurationNanos >= 0");
}
void AA_SYSV bi_AWorkDuration_setActualGpuDurationNanos(WorkDuration* d, int64_t v) {
  set_duration(d, &WorkDuration::gpu, v, v >= 0, __func__ + 3, "actualGpuDurationNanos >= 0");
}

SessionConfig* AA_SYSV bi_ASessionCreationConfig_create() { return new SessionConfig(); }
void AA_SYSV bi_ASessionCreationConfig_release(SessionConfig* config) {
  CHECK_POINTER(config);
  delete config;
}
void AA_SYSV bi_ASessionCreationConfig_setTids(SessionConfig* config, const int32_t* tids, size_t size) {
  CHECK_POINTER(config);
  CHECK_POINTER(tids);
  if (!size) log_fatal(kHintTag, invalid_value(__func__ + 3, "size > 0", 0));
  config->tids.assign(tids, tids + size);
}
void AA_SYSV bi_ASessionCreationConfig_setTargetWorkDurationNanos(SessionConfig* config, int64_t target) {
  CHECK_POINTER(config);
  config->target = target;
}
void AA_SYSV bi_ASessionCreationConfig_setPreferPowerEfficiency(SessionConfig* config, bool enabled) {
  CHECK_POINTER(config);
  config->set(kPowerEfficiency, enabled);
}
void AA_SYSV bi_ASessionCreationConfig_setGraphicsPipeline(SessionConfig* config, bool enabled) {
  CHECK_POINTER(config);
  config->set(kGraphicsPipeline, enabled);
}
// The surfaces would only matter to a session.
void AA_SYSV bi_ASessionCreationConfig_setNativeSurfaces(SessionConfig* config, void** /*windows*/, size_t, void** /*controls*/, size_t) {
  CHECK_POINTER(config);
}
void AA_SYSV bi_ASessionCreationConfig_setUseAutoTiming(SessionConfig* config, bool cpu, bool gpu) {
  CHECK_POINTER(config);
  config->set(kAutoCpu, cpu);
  config->set(kAutoGpu, gpu);
}
#undef CHECK_POINTER

// --- System health: the headroom of the processors ------------------------------------------------

// ACpuHeadroomParams and AGpuHeadroomParams, with the defaults of their AIDL parcelables.
struct HeadroomParams {
  int32_t window = 1000;
  int32_t type = 0;  // MIN
  std::vector<int32_t> tids;
};
constexpr const char* kHealthTag = "system_health";

HeadroomParams* AA_SYSV hp_create() { return new HeadroomParams(); }
void AA_SYSV hp_destroy(HeadroomParams* params) { delete params; }
int AA_SYSV hp_window(HeadroomParams* params) { return params->window; }
int AA_SYSV hp_type(HeadroomParams* params) { return params->type; }
template <bool kCpu>
std::string of_params(const char* setter) {
  return std::string(kCpu ? "ACpuHeadroomParams_" : "AGpuHeadroomParams_") + setter;
}
template <bool kCpu>
void AA_SYSV hp_set_window(HeadroomParams* params, int window) {
  if (window <= 0) {
    log_fatal(kHealthTag, of_params<kCpu>("setCalculationWindowMillis") + ": windowMillis should be positive but got " + std::to_string(window));
  }
  params->window = window;
}
template <bool kCpu>
void AA_SYSV hp_set_type(HeadroomParams* params, int32_t type) {
  if (type < 0 || type > 1) {
    log_fatal(kHealthTag, of_params<kCpu>("setCalculationType") + ": calculationType should be one of " + (kCpu ? "ACpu" : "AGpu") +
                              "HeadroomCalculationType values but got " + std::to_string(type));
  }
  params->type = type;
}
void AA_SYSV hp_set_tids(HeadroomParams* params, const int* tids, size_t size) {
  if (!tids) log_fatal(kHealthTag, "ACpuHeadroomParams_setTids: tids should not be null");
  for (size_t i = 0; i < size; ++i) {
    if (tids[i] <= 0) log_fatal(kHealthTag, "ACpuHeadroomParams_setTids: Invalid non-positive tid " + std::to_string(tids[i]));
  }
  params->tids.assign(tids, tids + size);
}
void check_out(const void* p, const char* function, const char* name) {
  if (!p) log_fatal(kHealthTag, std::string("ASystemHealth_") + function + ": " + name + " should not be null");
}
int AA_SYSV sh_cpu(const HeadroomParams*, float* out) { return check_out(out, "getCpuHeadroom", "outHeadroom"), kENOTSUP; }
int AA_SYSV sh_gpu(const HeadroomParams*, float* out) { return check_out(out, "getGpuHeadroom", "outHeadroom"), kENOTSUP; }
int AA_SYSV sh_cpu_interval(int64_t* out) { return check_out(out, "getCpuHeadroomMinIntervalMillis", "outMinIntervalMillis"), kENOTSUP; }
int AA_SYSV sh_gpu_interval(int64_t* out) { return check_out(out, "getGpuHeadroomMinIntervalMillis", "outMinIntervalMillis"), kENOTSUP; }
int AA_SYSV sh_max_tids(size_t* out) { return check_out(out, "getMaxCpuHeadroomTidsSize", "outSize"), kENOTSUP; }
int window_range(const int32_t* low, const int32_t* high, const char* function) {
  check_out(low, function, "outMinMillis");
  check_out(high, function, "outMaxMillis");
  return kENOTSUP;
}
int AA_SYSV sh_cpu_window(int32_t* low, int32_t* high) { return window_range(low, high, "getCpuHeadroomCalculationWindowRange"); }
int AA_SYSV sh_gpu_window(int32_t* low, int32_t* high) { return window_range(low, high, "getGpuHeadroomCalculationWindowRange"); }

// --- Thermal state --------------------------------------------------------------------------------

constexpr const char* kThermalTag = "thermal";
constexpr int kStatusNone = 0;
using StatusCallback = void(AA_SYSV*)(void* data, int status);

// AThermalManager, and what the thread that tells its listeners holds too: the manager may be released meanwhile.
struct ThermalManager {
  struct Listeners {
    std::mutex lock;  // held while they are called: one that was removed is not called any more
    std::vector<std::pair<StatusCallback, void*>> list;
    bool registered = false;  // with the service, which tells the status once
  };
  std::shared_ptr<Listeners> status = std::make_shared<Listeners>();
};

ThermalManager* AA_SYSV th_acquire() { return new ThermalManager(); }
void AA_SYSV th_release(ThermalManager* manager) {
  if (!manager) return;
  {
    std::lock_guard<std::mutex> guard(manager->status->lock);
    manager->status->list.clear();
    manager->status->registered = false;
  }
  delete manager;
}
int AA_SYSV th_status(ThermalManager*) { return kStatusNone; }
float AA_SYSV th_headroom(ThermalManager*, int /*forecastSeconds*/) { return std::nanf(""); }
// ThermalManagerService throws IllegalStateException without the HAL: neither ENOSYS nor a security matter.
int AA_SYSV th_thresholds(ThermalManager*, const void** out, size_t* size) { return !out || *out || !size ? kEINVAL : kEPIPE; }

// The service's first call, from a thread of its own (a binder thread).
void* AA_SYSV tell_status(void* arg) {
  const std::unique_ptr<std::shared_ptr<ThermalManager::Listeners>> holder(static_cast<std::shared_ptr<ThermalManager::Listeners>*>(arg));
  ThermalManager::Listeners& l = **holder;
  std::lock_guard<std::mutex> guard(l.lock);
  if (!l.registered) return nullptr;
  for (const auto& [callback, data] : std::vector(l.list)) callback(data, kStatusNone);
  return nullptr;
}
int AA_SYSV th_add_status(ThermalManager* manager, StatusCallback callback, void* data) {
  ThermalManager::Listeners& l = *manager->status;
  SignalsDeferred deferred;
  std::lock_guard<std::mutex> guard(l.lock);
  if (!callback || std::find(l.list.begin(), l.list.end(), std::pair(callback, data)) != l.list.end()) return kEINVAL;
  if (!l.registered) {
    auto holder = std::make_unique<std::shared_ptr<ThermalManager::Listeners>>(manager->status);
    if (start_detached_thread(nullptr, &tell_status, holder.get())) {
      shim_log(kLogError, kThermalTag, "Failed in registerThermalStatusListener 0");
      return kEPIPE;
    }
    holder.release();
    l.registered = true;
  }
  l.list.emplace_back(callback, data);
  return 0;
}
int AA_SYSV th_remove_status(ThermalManager* manager, StatusCallback callback, void* data) {
  ThermalManager::Listeners& l = *manager->status;
  SignalsDeferred deferred;
  std::lock_guard<std::mutex> guard(l.lock);
  const auto it = std::find(l.list.begin(), l.list.end(), std::pair(callback, data));
  if (it == l.list.end()) return kEINVAL;
  l.list.erase(it);
  if (l.list.empty()) l.registered = false;
  return 0;
}
// Headroom listeners: the service refuses them without the HAL.
int AA_SYSV th_add_headroom(ThermalManager*, void* callback, void* /*data*/) {
  if (!callback) return kEINVAL;
  shim_log(kLogError, kThermalTag, "Failed in registerThermalHeadroomListener 0");
  return kEPIPE;
}
int AA_SYSV th_remove_headroom(ThermalManager*, void* /*callback*/, void* /*data*/) { return kEINVAL; }

}  // namespace

void add_performance(Table& t) {
#define AA_SHIM(name) t[#name] = addr(&bi_##name)
  AA_SHIM(APerformanceHint_getManager);
  AA_SHIM(APerformanceHint_getPreferredUpdateRateNanos);
  AA_SHIM(APerformanceHint_getMaxGraphicsPipelineThreadsCount);
  AA_SHIM(APerformanceHint_isFeatureSupported);
  AA_SHIM(APerformanceHint_createSession);
  AA_SHIM(APerformanceHint_createSessionUsingConfig);
  AA_SHIM(APerformanceHint_borrowSessionFromJava);
  AA_SHIM(APerformanceHint_updateTargetWorkDuration);
  AA_SHIM(APerformanceHint_reportActualWorkDuration);
  AA_SHIM(APerformanceHint_reportActualWorkDuration2);
  AA_SHIM(APerformanceHint_closeSession);
  AA_SHIM(APerformanceHint_setThreads);
  AA_SHIM(APerformanceHint_setPreferPowerEfficiency);
  AA_SHIM(APerformanceHint_setNativeSurfaces);
  AA_SHIM(APerformanceHint_notifyWorkloadIncrease);
  AA_SHIM(APerformanceHint_notifyWorkloadReset);
  AA_SHIM(APerformanceHint_notifyWorkloadSpike);
  AA_SHIM(AWorkDuration_create);
  AA_SHIM(AWorkDuration_release);
  AA_SHIM(AWorkDuration_setActualTotalDurationNanos);
  AA_SHIM(AWorkDuration_setWorkPeriodStartTimestampNanos);
  AA_SHIM(AWorkDuration_setActualCpuDurationNanos);
  AA_SHIM(AWorkDuration_setActualGpuDurationNanos);
  AA_SHIM(ASessionCreationConfig_create);
  AA_SHIM(ASessionCreationConfig_release);
  AA_SHIM(ASessionCreationConfig_setTids);
  AA_SHIM(ASessionCreationConfig_setTargetWorkDurationNanos);
  AA_SHIM(ASessionCreationConfig_setPreferPowerEfficiency);
  AA_SHIM(ASessionCreationConfig_setGraphicsPipeline);
  AA_SHIM(ASessionCreationConfig_setNativeSurfaces);
  AA_SHIM(ASessionCreationConfig_setUseAutoTiming);
#undef AA_SHIM
  t["ACpuHeadroomParams_create"] = t["AGpuHeadroomParams_create"] = addr(&hp_create);
  t["ACpuHeadroomParams_destroy"] = t["AGpuHeadroomParams_destroy"] = addr(&hp_destroy);
  t["ACpuHeadroomParams_getCalculationWindowMillis"] = t["AGpuHeadroomParams_getCalculationWindowMillis"] = addr(&hp_window);
  t["ACpuHeadroomParams_getCalculationType"] = t["AGpuHeadroomParams_getCalculationType"] = addr(&hp_type);
  t["ACpuHeadroomParams_setCalculationWindowMillis"] = addr(&hp_set_window<true>);
  t["AGpuHeadroomParams_setCalculationWindowMillis"] = addr(&hp_set_window<false>);
  t["ACpuHeadroomParams_setCalculationType"] = addr(&hp_set_type<true>);
  t["AGpuHeadroomParams_setCalculationType"] = addr(&hp_set_type<false>);
  t["ACpuHeadroomParams_setTids"] = addr(&hp_set_tids);
  t["ASystemHealth_getCpuHeadroom"] = addr(&sh_cpu);
  t["ASystemHealth_getGpuHeadroom"] = addr(&sh_gpu);
  t["ASystemHealth_getCpuHeadroomMinIntervalMillis"] = addr(&sh_cpu_interval);
  t["ASystemHealth_getGpuHeadroomMinIntervalMillis"] = addr(&sh_gpu_interval);
  t["ASystemHealth_getMaxCpuHeadroomTidsSize"] = addr(&sh_max_tids);
  t["ASystemHealth_getCpuHeadroomCalculationWindowRange"] = addr(&sh_cpu_window);
  t["ASystemHealth_getGpuHeadroomCalculationWindowRange"] = addr(&sh_gpu_window);
  t["AThermal_acquireManager"] = addr(&th_acquire);
  t["AThermal_releaseManager"] = addr(&th_release);
  t["AThermal_getCurrentThermalStatus"] = addr(&th_status);
  t["AThermal_getThermalHeadroom"] = addr(&th_headroom);
  t["AThermal_getThermalHeadroomThresholds"] = addr(&th_thresholds);
  t["AThermal_registerThermalStatusListener"] = addr(&th_add_status);
  t["AThermal_unregisterThermalStatusListener"] = addr(&th_remove_status);
  t["AThermal_registerThermalHeadroomListener"] = addr(&th_add_headroom);
  t["AThermal_unregisterThermalHeadroomListener"] = addr(&th_remove_headroom);
}

}  // namespace aa::bionic
