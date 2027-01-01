// libandroid's sensors (ASensorManager, ASensorEventQueue, ASensor; native/android/sensor.cpp and libsensor's
// SensorManager and SensorEventQueue at android-17.0.0_r1) over those of the device (host_sensors.h). An event queue has
// a descriptor that its looper watches, readable while events wait. A null argument returns what sensor.cpp returns for it.
//
// Neither dynamic sensors nor direct channels: no sensor HAL to write in them.
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <winsock2.h>

#include "framework-bridge/host_sensors.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/native_symbols.h"

namespace aa::bridge {

namespace {

using sensors::kBadValue;
constexpr int kNoInit = -19;
constexpr int kEventInput = 1;              // ALOOPER_EVENT_INPUT
constexpr int kMsgDontWait = 0x40;          // MSG_DONTWAIT
constexpr int kNormalPeriodUs = 200'000;    // SENSOR_DELAY_NORMAL

struct NdkSensor {
  const sensors::Sensor* sensor;
  int min_delay_us;  // as this application sees it
};
using List = const NdkSensor* const*;

struct Manager {
  sensors::Limits limits;
  std::vector<NdkSensor> sensors;
  std::vector<const NdkSensor*> list;  // then a null one: the list of none is not null
};

// ASensorEvent.
struct NdkEvent {
  int32_t version, sensor, type, reserved0;
  int64_t timestamp;
  union {
    float data[16];
    struct {
      float v[3];
      int8_t status;
    } vector;
  };
  uint32_t flags;
  int32_t reserved1[3];
};
static_assert(sizeof(NdkEvent) == 104);

// The other end of a queue's descriptor: it has a byte to read while the queue has events.
struct Signal {
  SOCKET peer;
  explicit Signal(uintptr_t socket) : peer(SOCKET(socket)) {}
  ~Signal() { closesocket(peer); }
  Signal(const Signal&) = delete;
  Signal& operator=(const Signal&) = delete;
  void raise() const {
    const char one = 1;
    ::send(peer, &one, 1, 0);
  }
};

struct EventQueue {
  void* looper;
  int fd;
  std::shared_ptr<Signal> signal;
  std::unique_ptr<sensors::Queue> events;
};

using LooperCallback = int(AA_SYSV*)(int fd, int events, void* data);

// SensorManager::getInstanceForPackage: one for each name, as long as the process. Without a name, the service takes the
// first package of the process.
Manager* AA_SYSV sm_instance_for(const char* package) {
  static std::mutex lock;
  static auto* managers = new std::map<std::string, std::unique_ptr<Manager>>();
  const std::string name = package ? package : "";
  {
    std::lock_guard<std::mutex> guard(lock);
    if (const auto it = managers->find(name); it != managers->end()) return it->second.get();
  }
  auto made = std::make_unique<Manager>();
  const auto& all = sensors::list();
  if (!all.empty()) with_native_runtime([&](rt::Runtime& rt) { made->limits = sensor_limits(rt, name); });
  for (const auto& s : all) made->sensors.push_back({&s, sensors::min_delay_us(s, made->limits)});
  for (const auto& s : made->sensors) made->list.push_back(&s);
  made->list.push_back(nullptr);
  std::lock_guard<std::mutex> guard(lock);
  return managers->try_emplace(name, std::move(made)).first->second.get();  // the first, if another thread came meanwhile
}
Manager* AA_SYSV sm_instance() { return sm_instance_for(nullptr); }

int AA_SYSV sm_list(Manager* m, List* list) {
  if (!m) return kBadValue;
  if (list) *list = m->list.data();
  return int(m->sensors.size());
}
int64_t AA_SYSV sm_dynamic_list(Manager* m, List* list) {
  if (!m) return kBadValue;
  if (list) *list = nullptr;
  return 0;
}
const NdkSensor* AA_SYSV sm_default_ex(Manager* m, int type, bool wake_up) {
  if (!m || wake_up) return nullptr;  // none wakes the device up
  for (const auto& s : m->sensors) {
    if (s.sensor->type == type) return &s;
  }
  return nullptr;
}
// The types whose default sensor wakes the device up are not among those of the host.
const NdkSensor* AA_SYSV sm_default(Manager* m, int type) { return sm_default_ex(m, type, false); }

EventQueue* AA_SYSV sm_create_queue(Manager* m, void* looper, int ident, LooperCallback callback, void* data) {
  if (!m || !looper) return nullptr;
  uintptr_t peer = 0;
  const int fd = bionic::loopback_descriptor(peer);
  if (fd < 0) return nullptr;
  auto signal = std::make_shared<Signal>(peer);
  auto events = std::make_unique<sensors::Queue>(m->limits, [signal] { signal->raise(); });
  auto* q = new EventQueue{looper, fd, std::move(signal), std::move(events)};
  shim_function<int AA_SYSV(void*, int, int, int, LooperCallback, void*)>("ALooper_addFd")(looper, fd, ident, kEventInput, callback,
                                                                                           data);
  return q;
}
int AA_SYSV sm_destroy_queue(Manager* m, EventQueue* q) {
  if (!m || !q) return kBadValue;
  shim_function<int AA_SYSV(void*, int)>("ALooper_removeFd")(q->looper, q->fd);
  shim_function<int AA_SYSV(int)>("close")(q->fd);
  delete q;
  return 0;
}

int AA_SYSV sm_memory_channel(Manager* m, int fd, size_t size) {
  return !m || fd < 0 || size < sizeof(NdkEvent) ? kBadValue : kNoInit;
}
int AA_SYSV sm_buffer_channel(Manager* m, const void* buffer, size_t size) {
  return !m || !buffer || size < sizeof(NdkEvent) ? kBadValue : kNoInit;
}
void AA_SYSV sm_destroy_channel(Manager*, int /*channel*/) {}
int AA_SYSV sm_configure_channel(Manager*, const NdkSensor*, int /*channel*/, int /*rate*/) { return kBadValue; }

// The latency of a batch: no FIFO, so no batch.
int AA_SYSV eq_register(EventQueue* q, const NdkSensor* s, int32_t period, int64_t latency) {
  return !q || !s || period < 0 || latency < 0 ? kBadValue : q->events->enable(s->sensor->handle, period);
}
int AA_SYSV eq_enable(EventQueue* q, const NdkSensor* s) {
  return q && s ? q->events->enable(s->sensor->handle, kNormalPeriodUs) : kBadValue;
}
int AA_SYSV eq_disable(EventQueue* q, const NdkSensor* s) { return q && s ? q->events->disable(s->sensor->handle) : kBadValue; }
int AA_SYSV eq_rate(EventQueue* q, const NdkSensor* s, int32_t usec) {
  return q && s && usec >= 0 ? q->events->set_rate(s->sensor->handle, int64_t(usec) * 1000) : kBadValue;
}
int AA_SYSV eq_has_events(EventQueue* q) { return !q ? kBadValue : q->events->empty() ? -1 : 1; }  // -1: none, not an error number
int64_t AA_SYSV eq_get_events(EventQueue* q, NdkEvent* out, size_t count) {
  if (!q || !out) return kBadValue;
  // The byte first: that of an event which comes from now on must stay.
  char bytes[16];
  auto* receive = shim_function<int64_t AA_SYSV(int, void*, size_t, int)>("recv");
  const int saved = bionic::error_number();
  while (receive(q->fd, bytes, sizeof bytes, kMsgDontWait) == int64_t(sizeof bytes)) {
  }
  bionic::error_number() = saved;
  const auto events = q->events->take(count);
  if (!q->events->empty()) q->signal->raise();
  for (const auto& e : events) {
    NdkEvent event{};
    event.version = int32_t(sizeof event);
    event.sensor = e.handle;
    event.type = e.type;
    event.timestamp = e.timestamp;
    std::memcpy(event.data, e.reading.values, sizeof event.data);
    if (e.type == sensors::kAccelerometer || e.type == sensors::kMagneticField || e.type == sensors::kGyroscope) {
      event.vector.status = int8_t(e.reading.accuracy);
    }
    *out++ = event;
  }
  return int64_t(events.size());
}
int AA_SYSV eq_additional_info(EventQueue* q, bool /*enable*/) { return q ? 0 : kBadValue; }

const char* AA_SYSV se_name(const NdkSensor* s) { return s ? s->sensor->name.c_str() : nullptr; }
const char* AA_SYSV se_vendor(const NdkSensor* s) { return s ? s->sensor->vendor.c_str() : nullptr; }
const char* AA_SYSV se_string_type(const NdkSensor* s) {
  switch (s ? s->sensor->type : 0) {
    case sensors::kAccelerometer: return "android.sensor.accelerometer";
    case sensors::kMagneticField: return "android.sensor.magnetic_field";
    case sensors::kGyroscope: return "android.sensor.gyroscope";
    case sensors::kLight: return "android.sensor.light";
    case sensors::kRotationVector: return "android.sensor.rotation_vector";
    default: return nullptr;
  }
}
// For null: ASENSOR_TYPE_, _FIFO_COUNT_, AREPORTING_MODE_INVALID.
int AA_SYSV se_type(const NdkSensor* s) { return s ? s->sensor->type : -1; }
int AA_SYSV se_handle(const NdkSensor* s) { return s ? s->sensor->handle : -1; }
int AA_SYSV se_fifo(const NdkSensor* s) { return s ? 0 : -1; }
int AA_SYSV se_reporting_mode(const NdkSensor* s) { return s ? s->sensor->flags >> 1 : -1; }
bool AA_SYSV se_wake_up(const NdkSensor*) { return false; }
int AA_SYSV se_direct_rate(const NdkSensor*) { return 0; }  // ASENSOR_DIRECT_RATE_STOP
int AA_SYSV se_min_delay(const NdkSensor* s) { return s ? s->min_delay_us : INT_MIN; }  // ASENSOR_DELAY_INVALID
float AA_SYSV se_resolution(const NdkSensor* s) { return s ? s->sensor->resolution : std::nanf(""); }
bool AA_SYSV se_channel_type(const NdkSensor*, int /*type*/) { return false; }

}  // namespace

void* sensor_symbol(std::string_view name) {
  static const auto* symbols = new NativeSymbols{
      {"ASensorManager_getInstance", native_address(&sm_instance)},
      {"ASensorManager_getInstanceForPackage", native_address(&sm_instance_for)},
      {"ASensorManager_getSensorList", native_address(&sm_list)},
      {"ASensorManager_getDynamicSensorList", native_address(&sm_dynamic_list)},
      {"ASensorManager_getDefaultSensor", native_address(&sm_default)},
      {"ASensorManager_getDefaultSensorEx", native_address(&sm_default_ex)},
      {"ASensorManager_createEventQueue", native_address(&sm_create_queue)},
      {"ASensorManager_destroyEventQueue", native_address(&sm_destroy_queue)},
      {"ASensorManager_createSharedMemoryDirectChannel", native_address(&sm_memory_channel)},
      {"ASensorManager_createHardwareBufferDirectChannel", native_address(&sm_buffer_channel)},
      {"ASensorManager_destroyDirectChannel", native_address(&sm_destroy_channel)},
      {"ASensorManager_configureDirectReport", native_address(&sm_configure_channel)},
      {"ASensorEventQueue_registerSensor", native_address(&eq_register)},
      {"ASensorEventQueue_enableSensor", native_address(&eq_enable)},
      {"ASensorEventQueue_disableSensor", native_address(&eq_disable)},
      {"ASensorEventQueue_setEventRate", native_address(&eq_rate)},
      {"ASensorEventQueue_hasEvents", native_address(&eq_has_events)},
      {"ASensorEventQueue_getEvents", native_address(&eq_get_events)},
      {"ASensorEventQueue_requestAdditionalInfoEvents", native_address(&eq_additional_info)},
      {"ASensor_getName", native_address(&se_name)},
      {"ASensor_getVendor", native_address(&se_vendor)},
      {"ASensor_getStringType", native_address(&se_string_type)},
      {"ASensor_getType", native_address(&se_type)},
      {"ASensor_getHandle", native_address(&se_handle)},
      {"ASensor_getFifoMaxEventCount", native_address(&se_fifo)},
      {"ASensor_getFifoReservedEventCount", native_address(&se_fifo)},
      {"ASensor_getReportingMode", native_address(&se_reporting_mode)},
      {"ASensor_getMinDelay", native_address(&se_min_delay)},
      {"ASensor_getResolution", native_address(&se_resolution)},
      {"ASensor_isWakeUpSensor", native_address(&se_wake_up)},
      {"ASensor_getHighestDirectReportRateLevel", native_address(&se_direct_rate)},
      {"ASensor_isDirectChannelTypeSupported", native_address(&se_channel_type)},
  };
  return native_symbol(*symbols, name);
}

}  // namespace aa::bridge
