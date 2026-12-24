// libandroid's sensors (ASensorManager, ASensorEventQueue, ASensor; native/android/sensor.cpp at
// android-17.0.0_r1) for a device without any, as the Java side reports (a PC: framework_sensors.cpp).
// The lists are empty and there is no default sensor; an event queue is made and watched by its
// looper, and never has an event. A null argument returns what sensor.cpp returns for it.

#include <climits>
#include <cmath>
#include <cstdint>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

constexpr int kBadValue = -kEINVAL, kNoInit = -19;  // status_t
constexpr size_t kEventSize = 104;                  // sizeof(ASensorEvent)
constexpr int kEventInput = 1;                      // ALOOPER_EVENT_INPUT

struct Manager {};
struct Sensor;  // none exists: only null ones come
using List = const Sensor* const*;

Manager g_manager;
const Sensor* const g_no_sensor[1] = {nullptr};

struct EventQueue {
  void* looper;
  int fds[2];  // the descriptor the looper watches, and the end that keeps it open and silent
};

using LooperCallback = int(AA_SYSV*)(int fd, int events, void* data);

template <typename Fn>
Fn* shim(const char* name) {
  return reinterpret_cast<Fn*>(lookup(name));
}

Manager* AA_SYSV sm_instance() { return &g_manager; }
Manager* AA_SYSV sm_instance_for(const char* /*package*/) { return &g_manager; }
int AA_SYSV sm_list(Manager* m, List* list) {
  if (!m) return kBadValue;
  if (list) *list = g_no_sensor;  // not null, as SensorManager's empty array
  return 0;
}
int64_t AA_SYSV sm_dynamic_list(Manager* m, List* list) {
  if (!m) return kBadValue;
  if (list) *list = nullptr;
  return 0;
}
const Sensor* AA_SYSV sm_default(Manager*, int /*type*/) { return nullptr; }
const Sensor* AA_SYSV sm_default_ex(Manager*, int /*type*/, bool /*wake_up*/) { return nullptr; }

EventQueue* AA_SYSV sm_create_queue(Manager* m, void* looper, int ident, LooperCallback callback, void* data) {
  if (!m || !looper) return nullptr;
  auto* q = new EventQueue{looper, {-1, -1}};
  if (shim<int AA_SYSV(int*, int)>("pipe2")(q->fds, 04000 /* O_NONBLOCK */) != 0) {
    delete q;
    return nullptr;
  }
  shim<int AA_SYSV(void*, int, int, int, LooperCallback, void*)>("ALooper_addFd")(looper, q->fds[0], ident, kEventInput,
                                                                              callback, data);
  return q;
}
int AA_SYSV sm_destroy_queue(Manager* m, EventQueue* q) {
  if (!m || !q) return kBadValue;
  shim<int AA_SYSV(void*, int)>("ALooper_removeFd")(q->looper, q->fds[0]);
  for (int fd : q->fds) shim<int AA_SYSV(int)>("close")(fd);
  delete q;
  return 0;
}

// Direct channels: no sensor HAL to write in them (NO_INIT, as nativeCreateDirectChannel).
int AA_SYSV sm_memory_channel(Manager* m, int fd, size_t size) {
  return !m || fd < 0 || size < kEventSize ? kBadValue : kNoInit;
}
int AA_SYSV sm_buffer_channel(Manager* m, const void* buffer, size_t size) {
  return !m || !buffer || size < kEventSize ? kBadValue : kNoInit;
}
void AA_SYSV sm_destroy_channel(Manager*, int /*channel*/) {}
int AA_SYSV sm_configure_channel(Manager*, const Sensor*, int /*channel*/, int /*rate*/) { return kBadValue; }

int AA_SYSV eq_register(EventQueue*, const Sensor*, int32_t /*period*/, int64_t /*latency*/) { return kBadValue; }
int AA_SYSV eq_enable(EventQueue*, const Sensor*) { return kBadValue; }
int AA_SYSV eq_rate(EventQueue*, const Sensor*, int32_t /*usec*/) { return kBadValue; }
int AA_SYSV eq_has_events(EventQueue* q) { return q ? -1 : kBadValue; }  // -1: none, not an error number
int64_t AA_SYSV eq_get_events(EventQueue* q, void* events, size_t /*count*/) { return q && events ? 0 : kBadValue; }
int AA_SYSV eq_additional_info(EventQueue* q, bool /*enable*/) { return q ? 0 : kBadValue; }

const char* AA_SYSV se_string(const Sensor*) { return nullptr; }
int AA_SYSV se_invalid(const Sensor*) { return -1; }  // ASENSOR_TYPE_, _FIFO_COUNT_, AREPORTING_MODE_INVALID
int AA_SYSV se_zero(const Sensor*) { return 0; }      // not a wake-up sensor; ASENSOR_DIRECT_RATE_STOP
int AA_SYSV se_min_delay(const Sensor*) { return INT_MIN; }  // ASENSOR_DELAY_INVALID
float AA_SYSV se_resolution(const Sensor*) { return std::nanf(""); }
bool AA_SYSV se_channel_type(const Sensor*, int /*type*/) { return false; }

}  // namespace

void add_sensor(Table& t) {
  t["ASensorManager_getInstance"] = addr(&sm_instance);
  t["ASensorManager_getInstanceForPackage"] = addr(&sm_instance_for);
  t["ASensorManager_getSensorList"] = addr(&sm_list);
  t["ASensorManager_getDynamicSensorList"] = addr(&sm_dynamic_list);
  t["ASensorManager_getDefaultSensor"] = addr(&sm_default);
  t["ASensorManager_getDefaultSensorEx"] = addr(&sm_default_ex);
  t["ASensorManager_createEventQueue"] = addr(&sm_create_queue);
  t["ASensorManager_destroyEventQueue"] = addr(&sm_destroy_queue);
  t["ASensorManager_createSharedMemoryDirectChannel"] = addr(&sm_memory_channel);
  t["ASensorManager_createHardwareBufferDirectChannel"] = addr(&sm_buffer_channel);
  t["ASensorManager_destroyDirectChannel"] = addr(&sm_destroy_channel);
  t["ASensorManager_configureDirectReport"] = addr(&sm_configure_channel);
  t["ASensorEventQueue_registerSensor"] = addr(&eq_register);
  t["ASensorEventQueue_enableSensor"] = addr(&eq_enable);
  t["ASensorEventQueue_disableSensor"] = addr(&eq_enable);
  t["ASensorEventQueue_setEventRate"] = addr(&eq_rate);
  t["ASensorEventQueue_hasEvents"] = addr(&eq_has_events);
  t["ASensorEventQueue_getEvents"] = addr(&eq_get_events);
  t["ASensorEventQueue_requestAdditionalInfoEvents"] = addr(&eq_additional_info);
  t["ASensor_getName"] = addr(&se_string);
  t["ASensor_getVendor"] = addr(&se_string);
  t["ASensor_getStringType"] = addr(&se_string);
  t["ASensor_getType"] = addr(&se_invalid);
  t["ASensor_getHandle"] = addr(&se_invalid);
  t["ASensor_getFifoMaxEventCount"] = addr(&se_invalid);
  t["ASensor_getFifoReservedEventCount"] = addr(&se_invalid);
  t["ASensor_getReportingMode"] = addr(&se_invalid);
  t["ASensor_getMinDelay"] = addr(&se_min_delay);
  t["ASensor_getResolution"] = addr(&se_resolution);
  t["ASensor_isWakeUpSensor"] = addr(&se_zero);
  t["ASensor_getHighestDirectReportRateLevel"] = addr(&se_zero);
  t["ASensor_isDirectChannelTypeSupported"] = addr(&se_channel_type);
}

}  // namespace aa::bionic
