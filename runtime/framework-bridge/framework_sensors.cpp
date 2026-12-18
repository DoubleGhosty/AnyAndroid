// android.hardware.SystemSensorManager natives (android_hardware_SensorManager.cpp) for a device
// without sensors, and Camera.getNumberOfCameras for one without cameras (a PC: no sensor HAL): SensorService lists none, an event queue is made but
// enabling a sensor fails (BAD_VALUE: no such handle), direct channels and operation parameters
// are not supported, data injection is off.
#include <atomic>

#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::NativeArgs;
using rt::Runtime;

void register_framework_sensors(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  constexpr int32_t kBadValue = -22, kInvalidOperation = -38, kNoInit = -19;
  static std::atomic<int64_t> next_handle{1};
  auto handle = [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(next_handle++); };
  auto none = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  auto status = [](int32_t value) {
    return [value](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(value); };
  };
  const char* m = "Landroid/hardware/SystemSensorManager;";
  r.bind(m, "nativeClassInit", "()V", none);
  r.bind(m, "nativeCreate", "(Ljava/lang/String;)J", handle, S::kPartial, "appareil sans capteurs");
  r.bind(m, "nativeGetSensorAtIndex", "(JLandroid/hardware/Sensor;I)Z", none);
  r.bind(m, "nativeGetDefaultDeviceSensorAtIndex", "(JLandroid/hardware/Sensor;I)Z", none);
  r.bind(m, "nativeGetDynamicSensors", "(JLjava/util/List;)V", none);
  r.bind(m, "nativeGetRuntimeSensors", "(JILjava/util/List;)V", none);
  r.bind(m, "nativeIsDataInjectionEnabled", "(J)Z", none);
  r.bind(m, "nativeIsReplayDataInjectionEnabled", "(J)Z", none);
  r.bind(m, "nativeIsHalBypassReplayDataInjectionEnabled", "(J)Z", none);
  r.bind(m, "nativeRegisterClientListener", "(JLandroid/os/IBinder;)V", none);
  r.bind(m, "nativeCreateDirectChannel", "(JIJIILandroid/hardware/HardwareBuffer;)I", status(kNoInit));
  r.bind(m, "nativeDestroyDirectChannel", "(JI)V", none);
  r.bind(m, "nativeConfigDirectChannel", "(JIII)I", status(kBadValue));
  r.bind(m, "nativeSetOperationParameter", "(JII[F[I)I", status(kInvalidOperation));
  // android.hardware.Camera (android_hardware_Camera.cpp): a PC exposes no camera to cameraserver,
  // so Camera.getNumberOfCameras is 0 (and no camera can be opened or described).
  r.bind("Landroid/hardware/Camera;", "_getNumberOfCameras", "(Landroid/os/Parcel;I)I", none, S::kPartial,
         "aucune caméra");
  const char* q = "Landroid/hardware/SystemSensorManager$BaseEventQueue;";
  r.bind(q, "nativeInitBaseEventQueue",
         "(JLjava/lang/ref/WeakReference;Landroid/os/MessageQueue;Ljava/lang/String;ILjava/lang/String;Ljava/lang/String;)J",
         handle);
  r.bind(q, "nativeEnableSensor", "(JIII)I", status(kBadValue));
  r.bind(q, "nativeDisableSensor", "(JI)I", status(kBadValue));
  r.bind(q, "nativeFlushSensor", "(J)I", status(kBadValue));
  r.bind(q, "nativeInjectSensorData", "(JI[FIJ)I", status(kInvalidOperation));
  r.bind(q, "nativeDestroySensorEventQueue", "(J)V", none);
}

}  // namespace aa::bridge
