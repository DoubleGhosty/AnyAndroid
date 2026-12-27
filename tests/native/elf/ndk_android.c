// The parts of libandroid.so that need neither Java nor a window: performance hints, system health and the thermal
// state (performance.cpp), on a device whose vendor gives neither the power nor the thermal HAL. Expected results are
// android-17.0.0_r1's (native/android, HintManagerService, ThermalManagerService). Each function returns 0, or the
// line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EINVAL = 22, EPIPE = 32, ENOTSUP = 95 };

extern int usleep(unsigned), gettid(void);

typedef struct manager manager;
typedef struct session session;
typedef struct config config;
typedef struct duration duration;
extern manager* APerformanceHint_getManager(void);
extern int64_t APerformanceHint_getPreferredUpdateRateNanos(manager*);
extern int APerformanceHint_getMaxGraphicsPipelineThreadsCount(manager*);
extern _Bool APerformanceHint_isFeatureSupported(int);
extern session *APerformanceHint_createSession(manager*, const int32_t*, size_t, int64_t);
extern int APerformanceHint_createSessionUsingConfig(manager*, config*, session**), APerformanceHint_reportActualWorkDuration(session*, int64_t);
extern config* ASessionCreationConfig_create(void);
extern void ASessionCreationConfig_release(config*), ASessionCreationConfig_setTids(config*, const int32_t*, size_t);
extern void ASessionCreationConfig_setTargetWorkDurationNanos(config*, int64_t), ASessionCreationConfig_setPreferPowerEfficiency(config*, _Bool);
extern void ASessionCreationConfig_setGraphicsPipeline(config*, _Bool), ASessionCreationConfig_setUseAutoTiming(config*, _Bool, _Bool);
extern void ASessionCreationConfig_setNativeSurfaces(config*, void**, size_t, void**, size_t);
extern duration* AWorkDuration_create(void);
extern void AWorkDuration_release(duration*), AWorkDuration_setActualTotalDurationNanos(duration*, int64_t), AWorkDuration_setWorkPeriodStartTimestampNanos(duration*, int64_t);
extern void AWorkDuration_setActualCpuDurationNanos(duration*, int64_t), AWorkDuration_setActualGpuDurationNanos(duration*, int64_t);

// A game asks for a session, is told there is none, and goes on.
int performance_hints(void) {
  manager* m = APerformanceHint_getManager();
  const int32_t tid = gettid();
  session* s = (session*)&tid;
  CHECK(m && m == APerformanceHint_getManager());
  CHECK(APerformanceHint_getPreferredUpdateRateNanos(m) == -1 && APerformanceHint_getMaxGraphicsPipelineThreadsCount(m) == 5);
  for (int feature = -1; feature < 8; ++feature) CHECK(!APerformanceHint_isFeatureSupported(feature));
  CHECK(!APerformanceHint_createSession(m, &tid, 1, 16666666));
  config* c = ASessionCreationConfig_create();
  CHECK(c);
  ASessionCreationConfig_setTids(c, &tid, 1);
  ASessionCreationConfig_setTargetWorkDurationNanos(c, 16666666);
  ASessionCreationConfig_setPreferPowerEfficiency(c, 1);
  ASessionCreationConfig_setNativeSurfaces(c, 0, 0, 0, 0);
  CHECK(APerformanceHint_createSessionUsingConfig(m, c, &s) == ENOTSUP && !s);
  ASessionCreationConfig_setGraphicsPipeline(c, 1);
  ASessionCreationConfig_setUseAutoTiming(c, 0, 1);
  s = (session*)&tid;
  CHECK(APerformanceHint_createSessionUsingConfig(m, c, &s) == ENOTSUP && !s);
  ASessionCreationConfig_setUseAutoTiming(c, 0, 0);
  ASessionCreationConfig_setGraphicsPipeline(c, 0);
  CHECK(APerformanceHint_createSessionUsingConfig(m, c, &s) == ENOTSUP && !s);
  ASessionCreationConfig_release(c);
  duration* d = AWorkDuration_create();
  CHECK(d);
  AWorkDuration_setWorkPeriodStartTimestampNanos(d, 1);
  AWorkDuration_setActualTotalDurationNanos(d, 0);  // logged, and kept
  AWorkDuration_setActualCpuDurationNanos(d, 0);
  AWorkDuration_setActualGpuDurationNanos(d, -5);  // logged
  AWorkDuration_release(d);
  return 0;
}

typedef struct params params;
extern params *ACpuHeadroomParams_create(void), *AGpuHeadroomParams_create(void);
extern void ACpuHeadroomParams_destroy(params*), AGpuHeadroomParams_destroy(params*), ACpuHeadroomParams_setTids(params*, const int*, size_t);
extern void ACpuHeadroomParams_setCalculationWindowMillis(params*, int), AGpuHeadroomParams_setCalculationWindowMillis(params*, int);
extern int ACpuHeadroomParams_getCalculationWindowMillis(params*), AGpuHeadroomParams_getCalculationWindowMillis(params*);
extern void ACpuHeadroomParams_setCalculationType(params*, int32_t), AGpuHeadroomParams_setCalculationType(params*, int32_t);
extern int32_t ACpuHeadroomParams_getCalculationType(params*), AGpuHeadroomParams_getCalculationType(params*);
extern int ASystemHealth_getCpuHeadroom(const params*, float*), ASystemHealth_getGpuHeadroom(const params*, float*);
extern int ASystemHealth_getCpuHeadroomMinIntervalMillis(int64_t*), ASystemHealth_getGpuHeadroomMinIntervalMillis(int64_t*);
extern int ASystemHealth_getMaxCpuHeadroomTidsSize(size_t*);
extern int ASystemHealth_getCpuHeadroomCalculationWindowRange(int32_t*, int32_t*), ASystemHealth_getGpuHeadroomCalculationWindowRange(int32_t*, int32_t*);

int system_health(void) {
  params *cpu = ACpuHeadroomParams_create(), *gpu = AGpuHeadroomParams_create();
  const int tid = gettid();
  float headroom = 42;
  int64_t interval = 42;
  size_t size = 42;
  int32_t low = 42, high = 42;
  CHECK(cpu && gpu);
  CHECK(ACpuHeadroomParams_getCalculationWindowMillis(cpu) == 1000 && AGpuHeadroomParams_getCalculationWindowMillis(gpu) == 1000);
  CHECK(ACpuHeadroomParams_getCalculationType(cpu) == 0 && AGpuHeadroomParams_getCalculationType(gpu) == 0);
  ACpuHeadroomParams_setCalculationWindowMillis(cpu, 50);
  AGpuHeadroomParams_setCalculationWindowMillis(gpu, 60);
  ACpuHeadroomParams_setCalculationType(cpu, 1);
  AGpuHeadroomParams_setCalculationType(gpu, 1);
  ACpuHeadroomParams_setTids(cpu, &tid, 1);
  CHECK(ACpuHeadroomParams_getCalculationWindowMillis(cpu) == 50 && AGpuHeadroomParams_getCalculationWindowMillis(gpu) == 60);
  CHECK(ACpuHeadroomParams_getCalculationType(cpu) == 1 && AGpuHeadroomParams_getCalculationType(gpu) == 1);
  CHECK(ASystemHealth_getCpuHeadroom(cpu, &headroom) == ENOTSUP && ASystemHealth_getCpuHeadroom(0, &headroom) == ENOTSUP);
  CHECK(ASystemHealth_getGpuHeadroom(gpu, &headroom) == ENOTSUP && ASystemHealth_getGpuHeadroom(0, &headroom) == ENOTSUP);
  CHECK(ASystemHealth_getCpuHeadroomMinIntervalMillis(&interval) == ENOTSUP && ASystemHealth_getGpuHeadroomMinIntervalMillis(&interval) == ENOTSUP);
  CHECK(ASystemHealth_getMaxCpuHeadroomTidsSize(&size) == ENOTSUP);
  CHECK(ASystemHealth_getCpuHeadroomCalculationWindowRange(&low, &high) == ENOTSUP);
  CHECK(ASystemHealth_getGpuHeadroomCalculationWindowRange(&low, &high) == ENOTSUP);
  CHECK(headroom == 42 && interval == 42 && size == 42 && low == 42 && high == 42);
  ACpuHeadroomParams_destroy(cpu);
  AGpuHeadroomParams_destroy(gpu);
  ACpuHeadroomParams_destroy(0);
  AGpuHeadroomParams_destroy(0);
  return 0;
}

typedef struct thermal thermal;
typedef void (*status_callback)(void*, int);
typedef void (*headroom_callback)(void*, float, float, int, const void*, size_t);
extern thermal* AThermal_acquireManager(void);
extern void AThermal_releaseManager(thermal*);
extern int AThermal_getCurrentThermalStatus(thermal*);
extern float AThermal_getThermalHeadroom(thermal*, int);
extern int AThermal_getThermalHeadroomThresholds(thermal*, const void**, size_t*);
extern int AThermal_registerThermalStatusListener(thermal*, status_callback, void*), AThermal_unregisterThermalStatusListener(thermal*, status_callback, void*);
extern int AThermal_registerThermalHeadroomListener(thermal*, headroom_callback, void*), AThermal_unregisterThermalHeadroomListener(thermal*, headroom_callback, void*);

struct told { int times, status, thread; };
static void on_status(void* data, int status) {
  struct told* t = data;
  t->status = status;
  t->thread = gettid();
  __atomic_add_fetch(&t->times, 1, __ATOMIC_SEQ_CST);
}
static void on_headroom(void* data, float now, float later, int seconds, const void* thresholds, size_t count) { ++*(int*)data; }
static int times(struct told* t) { return __atomic_load_n(&t->times, __ATOMIC_SEQ_CST); }

int thermal_state(void) {
  thermal *m = AThermal_acquireManager(), *other = AThermal_acquireManager();
  static struct told first, second, gone;
  const void* thresholds = 0;
  const void* set = &first;
  size_t size = 42;
  int none = 0;
  CHECK(m && other && m != other);
  CHECK(!AThermal_getCurrentThermalStatus(m));
  const float headroom = AThermal_getThermalHeadroom(m, 10);
  CHECK(headroom != headroom);
  CHECK(AThermal_getThermalHeadroomThresholds(m, 0, &size) == EINVAL && AThermal_getThermalHeadroomThresholds(m, &set, &size) == EINVAL);
  CHECK(AThermal_getThermalHeadroomThresholds(m, &thresholds, 0) == EINVAL);
  CHECK(AThermal_getThermalHeadroomThresholds(m, &thresholds, &size) == EPIPE && !thresholds && size == 42);
  // The first listener makes the manager one of the service's, which tells it the status, from another thread.
  first.status = -1;
  CHECK(AThermal_registerThermalStatusListener(m, 0, &first) == EINVAL);
  CHECK(AThermal_unregisterThermalStatusListener(m, on_status, &first) == EINVAL);
  CHECK(!AThermal_registerThermalStatusListener(m, on_status, &first) && AThermal_registerThermalStatusListener(m, on_status, &first) == EINVAL);
  for (int i = 0; i < 5000 && !times(&first); ++i) usleep(1000);
  CHECK(times(&first) == 1 && !first.status && first.thread != gettid());
  // A second one joins it: the status has not changed, so it is told nothing.
  CHECK(!AThermal_registerThermalStatusListener(m, on_status, &second));
  CHECK(!AThermal_unregisterThermalStatusListener(m, on_status, &first) && AThermal_unregisterThermalStatusListener(m, on_status, &first) == EINVAL);
  CHECK(!AThermal_unregisterThermalStatusListener(m, on_status, &second));
  CHECK(!AThermal_registerThermalStatusListener(m, on_status, &first));  // registered with the service again
  for (int i = 0; i < 5000 && times(&first) < 2; ++i) usleep(1000);
  CHECK(times(&first) == 2 && !times(&second));
  CHECK(AThermal_registerThermalHeadroomListener(m, 0, &none) == EINVAL && AThermal_registerThermalHeadroomListener(m, on_headroom, &none) == EPIPE);
  CHECK(AThermal_unregisterThermalHeadroomListener(m, on_headroom, &none) == EINVAL && !none);
  // A manager released at once: its listener is told before, or never.
  for (int i = 0; i < 50; ++i) {
    thermal* brief = AThermal_acquireManager();
    CHECK(!AThermal_registerThermalStatusListener(brief, on_status, &gone));
    AThermal_releaseManager(brief);
    const int now = times(&gone);
    if (i == 49) {
      usleep(20000);
      CHECK(times(&gone) == now);
    }
  }
  AThermal_releaseManager(m);
  AThermal_releaseManager(other);
  AThermal_releaseManager(0);
  return 0;
}

// Misuses, each of which ends the process with a message.
void misuse(int which) {
  const int32_t tids[2] = {1, 0};
  session* s;
  config* c = ASessionCreationConfig_create();
  switch (which) {
    case 0: APerformanceHint_getPreferredUpdateRateNanos(0); break;
    case 1: APerformanceHint_reportActualWorkDuration(0, 5); break;
    case 2: ASessionCreationConfig_setTids(c, tids, 0); break;
    case 3:
      ASessionCreationConfig_setUseAutoTiming(c, 1, 0);
      APerformanceHint_createSessionUsingConfig(APerformanceHint_getManager(), c, &s);
      break;
    case 4: AWorkDuration_setActualCpuDurationNanos(0, 1); break;
    case 5: ACpuHeadroomParams_setCalculationWindowMillis(ACpuHeadroomParams_create(), 0); break;
    case 6: AGpuHeadroomParams_setCalculationType(AGpuHeadroomParams_create(), 2); break;
    case 7: ACpuHeadroomParams_setTids(ACpuHeadroomParams_create(), tids, 2); break;
    case 8: ASystemHealth_getGpuHeadroom(0, 0); break;
  }
}
