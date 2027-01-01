// android.hardware.SystemSensorManager natives (android_hardware_SensorManager.cpp, android-17.0.0_r1) over the sensors of
// the device (host_sensors.h): the list, and the event queues, whose events reach Java on the thread of their Looper.
// aa.host.SensorAccess says what SensorService knows of the application: whether it is in sight, how fast it may read.
//
// Neither dynamic nor runtime sensors, no direct channels, no data injection, no operation parameters: a device whose
// sensor HAL has none.
//
// Handle tables: 0x115B (one entry per package, in SystemSensorManager.mNativeInstance), 0x115C (one per event queue, in
// BaseEventQueue.mNativeSensorEventQueue).
#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/host_sensors.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

namespace {

constexpr int32_t kNoInit = -19;
// SensorEventQueue::MAX_RECEIVE_BUFFER_EVENT_COUNT.
constexpr size_t kBatch = 16;
constexpr int32_t kAccuracyHigh = 3;

struct Manager {
  sensors::Limits limits;
};
HandleTable<Manager>& managers() {
  static auto* t = new HandleTable<Manager>(0x115B);  // never destroyed
  return *t;
}

struct Receiver {
  std::unique_ptr<sensors::Queue> queue;
  int64_t message_queue = 0;  // MessageQueue.mPtr
  rt::GlobalRef weak;         // WeakReference<BaseEventQueue>
  rt::GlobalRef values;       // float[16]
};
HandleTable<Receiver>& receivers() {
  static auto* t = new HandleTable<Receiver>(0x115C);
  return *t;
}

void set_field(Runtime& rt, Handle object, const char* name, const char* type, uint32_t bits) {
  rt::Object& o = rt.nonnull(object, name);
  rt::Field* f = find_field(o.klass, name, type);
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  o.fields.at(f->slot) = bits;
}
void set_float(Runtime& rt, Handle object, const char* name, float value) {
  set_field(rt, object, name, "F", std::bit_cast<uint32_t>(value));
}
void set_string(Runtime& rt, Handle object, const char* name, const std::string& value) {
  const Handle text = Handle(rt.call_virtual(rt.new_string_utf8(value), "intern", "()Ljava/lang/String;"));
  set_field(rt, object, name, "Ljava/lang/String;", text);
}

// translateNativeSensorToJavaSensor.
void describe(Runtime& rt, Handle object, const sensors::Sensor& s, const sensors::Limits& limits) {
  rt::GlobalRef sensor(rt, object);
  set_string(rt, sensor.get(), "mName", s.name);
  set_string(rt, sensor.get(), "mVendor", s.vendor);
  set_field(rt, sensor.get(), "mVersion", "I", uint32_t(s.version));
  set_field(rt, sensor.get(), "mHandle", "I", uint32_t(s.handle));
  set_float(rt, sensor.get(), "mMaxRange", s.max_range);
  set_float(rt, sensor.get(), "mResolution", s.resolution);
  set_float(rt, sensor.get(), "mPower", s.power);
  set_field(rt, sensor.get(), "mMinDelay", "I", uint32_t(sensors::min_delay_us(s, limits)));
  set_field(rt, sensor.get(), "mFifoReservedEventCount", "I", 0);
  set_field(rt, sensor.get(), "mFifoMaxEventCount", "I", 0);
  set_string(rt, sensor.get(), "mRequiredPermission", "");
  set_field(rt, sensor.get(), "mMaxDelay", "I", uint32_t(s.max_delay_us));
  set_field(rt, sensor.get(), "mFlags", "I", uint32_t(s.flags));
  rt.call_virtual(sensor.get(), "setType", "(I)Z", {uint32_t(s.type)});
  rt.call_virtual(sensor.get(), "setId", "(I)V", {0});  // neither an id nor a UUID
  rt.call_virtual(sensor.get(), "setUuid", "(JJ)V", {0, 0, 0, 0});
}

// Receiver::handleEvent, for a batch: what remains comes with the next turn of the Looper, as does what follows an
// exception, which ends this one.
void dispatch(Runtime& rt, int64_t handle) {
  const auto r = receivers().get(handle);
  if (!r) return;  // destroyed meanwhile
  const auto events = r->queue->take(kBatch);
  if (!r->queue->empty()) {
    post_queue_callback(rt, r->message_queue, clock::monotonic_nanos(), [handle](Runtime& rt2) { dispatch(rt2, handle); });
  }
  const rt::GlobalRef target(rt, Handle(rt.call_virtual(r->weak.get(), "get", "()Ljava/lang/Object;")));
  if (target.get() == kNull) return;
  for (const auto& e : events) {
    if (e.flushed) {
      rt.call_virtual(target.get(), "dispatchFlushCompleteEvent", "(I)V", {uint32_t(e.handle)});
      continue;
    }
    std::memcpy(rt.array(r->values.get(), "float[]").data.data(), e.reading.values, sizeof e.reading.values);
    const bool has_status = e.type == sensors::kAccelerometer || e.type == sensors::kMagneticField || e.type == sensors::kGyroscope;
    const uint64_t time = uint64_t(e.timestamp);
    rt.call_virtual(target.get(), "dispatchSensorEvent", "(I[FIJ)V",
                    {uint32_t(e.handle), r->values.get(), uint32_t(has_status ? e.reading.accuracy : kAccuracyHigh), uint32_t(time),
                     uint32_t(time >> 32)});
  }
}

// SensorManager::getInstanceForPackage: one for each package.
uint64_t create(Runtime& rt, NativeArgs& a) {
  static auto* known = new std::map<std::string, int64_t>();  // with the runtime's lock
  const std::string package = a.h(0) == kNull ? std::string() : rt.string_utf8(a.h(0));
  if (const auto it = known->find(package); it != known->end()) return rt::ret_long(it->second);
  auto manager = std::make_shared<Manager>();
  manager->limits = sensor_limits(rt, package);
  // Another thread may have come first.
  const auto [it, added] = known->emplace(package, 0);
  if (added) it->second = managers().add(std::move(manager));
  return rt::ret_long(it->second);
}

uint64_t sensor_at(Runtime& rt, NativeArgs& a) {
  const auto manager = managers().get(a.i64(0));
  const auto& list = sensors::list();
  const int32_t index = a.i32(3);
  if (!manager || index < 0 || size_t(index) >= list.size()) return 0;
  describe(rt, a.h(2), list[size_t(index)], manager->limits);
  return 1;
}

uint64_t init_queue(Runtime& rt, NativeArgs& a) {
  const auto manager = managers().get(a.i64(0));
  const int32_t mode = a.i32(5);
  // SensorService::createSensorEventConnection: the injection modes are those of a test build.
  if (!manager || mode != 0) rt.throw_new("Ljava/lang/RuntimeException;", "Cannot construct native SensorEventQueue.");
  int64_t message_queue = 0;
  if (a.h(3) != kNull) {
    rt::Object& o = rt.nonnull(a.h(3), "msgQ");
    const rt::Field* f = find_field(o.klass, "mPtr", "J");
    message_queue = int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
  }
  if (message_queue == 0) rt.throw_new("Ljava/lang/RuntimeException;", "MessageQueue is not initialized.");
  auto receiver = std::make_shared<Receiver>();
  receiver->message_queue = message_queue;
  receiver->weak = rt::GlobalRef(rt, a.h(2));
  receiver->values = rt::GlobalRef(rt, rt.new_array("[F", 16));
  const int64_t handle = receivers().add(receiver);
  receiver->queue = std::make_unique<sensors::Queue>(manager->limits, [&rt, handle, message_queue] {
    Runtime::Scope scope(rt, "SensorEventQueue");
    if (!receivers().get(handle)) return;
    try {
      post_queue_callback(rt, message_queue, clock::monotonic_nanos(), [handle](Runtime& rt2) { dispatch(rt2, handle); });
    } catch (const rt::JavaThrow&) {
      // Its Looper has ended: nobody to give the events to.
    }
  });
  return rt::ret_long(handle);
}

// The first call looks for them in Windows, which may take its time.
const std::vector<sensors::Sensor>& known_sensors(Runtime& rt) {
  const std::vector<sensors::Sensor>* list = nullptr;
  rt.run_blocking([&] { list = &sensors::list(); });
  return *list;
}

template <typename Fn>
rt::NativeFn on_queue(Fn fn) {
  return [fn](Runtime&, NativeArgs& a) -> uint64_t {
    const auto r = receivers().get(a.i64(0));
    return rt::ret_int(r ? fn(*r->queue, a) : sensors::kBadValue);
  };
}

}  // namespace

sensors::Limits sensor_limits(Runtime& rt, const std::string& package) {
  sensors::Limits limits;
  if (known_sensors(rt).empty()) return limits;  // nothing to ask for
  constexpr uint32_t kCapped = 1, kDebuggable = 2;
  const uint32_t said = uint32_t(rt.call_static("Laa/host/SensorAccess;", "open", "(Ljava/lang/String;)I", {rt.new_string_utf8(package)}));
  limits.capped = (said & kCapped) != 0;
  limits.debuggable = (said & kDebuggable) != 0;
  return limits;
}

void register_framework_sensors(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  auto none = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  auto status = [](int32_t value) {
    return [value](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(value); };
  };
  const char* m = "Landroid/hardware/SystemSensorManager;";
  r.bind(m, "nativeClassInit", "()V", none);
  r.bind(m, "nativeCreate", "(Ljava/lang/String;)J", create, S::kPartial,
         "capteurs de Windows ; ni capteurs dynamiques, ni canaux directs, ni injection");
  r.bind(m, "nativeGetSensorAtIndex", "(JLandroid/hardware/Sensor;I)Z", sensor_at);
  r.bind(m, "nativeGetDefaultDeviceSensorAtIndex", "(JLandroid/hardware/Sensor;I)Z", sensor_at);
  r.bind(m, "nativeGetDynamicSensors", "(JLjava/util/List;)V", none);
  r.bind(m, "nativeGetRuntimeSensors", "(JILjava/util/List;)V", none);
  r.bind(m, "nativeIsDataInjectionEnabled", "(J)Z", none);
  r.bind(m, "nativeIsReplayDataInjectionEnabled", "(J)Z", none);
  r.bind(m, "nativeIsHalBypassReplayDataInjectionEnabled", "(J)Z", none);
  r.bind(m, "nativeRegisterClientListener", "(JLandroid/os/IBinder;)V", none);
  r.bind(m, "nativeCreateDirectChannel", "(JIJIILandroid/hardware/HardwareBuffer;)I", status(kNoInit));
  r.bind(m, "nativeDestroyDirectChannel", "(JI)V", none);
  r.bind(m, "nativeConfigDirectChannel", "(JIII)I", status(sensors::kBadValue));
  r.bind(m, "nativeSetOperationParameter", "(JII[F[I)I", status(sensors::kInvalidOperation));
  const char* q = "Landroid/hardware/SystemSensorManager$BaseEventQueue;";
  r.bind(q, "nativeInitBaseEventQueue",
         "(JLjava/lang/ref/WeakReference;Landroid/os/MessageQueue;Ljava/lang/String;ILjava/lang/String;Ljava/lang/String;)J",
         init_queue);
  // The latency of a batch: no FIFO, so no batch.
  r.bind(q, "nativeEnableSensor", "(JIII)I",
         on_queue([](sensors::Queue& queue, NativeArgs& a) { return queue.enable(a.i32(2), a.i32(3)); }));
  r.bind(q, "nativeDisableSensor", "(JI)I", on_queue([](sensors::Queue& queue, NativeArgs& a) { return queue.disable(a.i32(2)); }));
  r.bind(q, "nativeFlushSensor", "(J)I", on_queue([](sensors::Queue& queue, NativeArgs&) { return queue.flush(); }));
  r.bind(q, "nativeInjectSensorData", "(JI[FIJ)I", status(sensors::kInvalidOperation));
  r.bind(q, "nativeDestroySensorEventQueue", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    receivers().remove(a.i64(0));
    return 0;
  });
  // The types of the sensors, for the features of the device (aa.host.services.SystemFeatures).
  r.bind("Laa/host/SensorAccess;", "nativeTypes", "()[I", [](Runtime& rt, NativeArgs&) -> uint64_t {
    std::vector<int32_t> types;
    for (const auto& s : known_sensors(rt)) types.push_back(s.type);
    const Handle array = rt.new_array("[I", int32_t(types.size()));
    if (!types.empty()) std::memcpy(rt.array(array, "int[]").data.data(), types.data(), types.size() * sizeof(int32_t));
    return rt::ret_obj(array);
  });
  r.bind("Laa/host/SensorAccess;", "nativeActive", "(Z)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    sensors::set_access(a.z(0));
    return 0;
  });
}

}  // namespace aa::bridge
