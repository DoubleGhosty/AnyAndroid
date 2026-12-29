#pragma once
// The sensors of the PC, for SystemSensorManager (framework_sensors.cpp) and ASensorManager (native_sensors.cpp): the
// part of a phone's sensor HAL.
#include <memory>
#include <string>
#include <vector>

namespace aa::bridge::sensors {

// android.hardware.Sensor.TYPE_*, those that Windows.Devices.Sensors has too.
enum Type : int {
  kAccelerometer = 1,
  kMagneticField = 2,
  kGyroscope = 4,
  kLight = 5,
  kRotationVector = 11,
};

// The reporting mode in Sensor.mFlags (REPORTING_MODE_SHIFT 1).
constexpr int kContinuous = 0, kOnChange = 1 << 1;

// In Android's units and axes (hardware/sensors: m/s², rad/s, µT, lux, unit quaternion).
struct Reading {
  float values[16] = {};
  int accuracy = 3;  // SENSOR_STATUS_ACCURACY_HIGH
};

class Source {
 public:
  virtual ~Source() = default;
  // The present value; false when there is none (yet, or any more).
  virtual bool read(Reading& reading) = 0;
  // How often the values are wanted; 0: no longer.
  virtual void set_interval_us(int /*period*/) {}
};

struct Sensor {
  int handle = 0;
  int type = 0;
  std::string name, vendor;
  int version = 1;
  float max_range = 0, resolution = 0;
  float power = 0;  // mA
  int min_delay_us = 0, max_delay_us = 0;
  int flags = kContinuous;
  std::shared_ptr<Source> source;
};

// Those of Windows (host_sensors_windows.cpp), with the handles 1, 2...; none is read. `said`: what Windows answered for
// each kind, for the log.
std::vector<Sensor> windows_sensors(std::string& said);

}  // namespace aa::bridge::sensors
