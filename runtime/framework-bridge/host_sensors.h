#pragma once
// The sensors of the PC, for SystemSensorManager (framework_sensors.cpp) and ASensorManager (native_sensors.cpp): the
// part of a phone's sensor HAL and, below it, that of SensorService for one process.
//
// Each process samples for itself, in one thread, the sensors its queues have enabled: when none has, nothing is read.
// That thread never holds a lock while it reads a sensor or wakes a queue.
//
// AA_HOST_SENSORS replaces Windows:
//   none                              a device without sensors (what makes no sense is "none" too)
//   TYPE=VALUES[@MS:VALUES...] ...    these ones, with their values, then others that many milliseconds after the first
//                                     time the sensor is enabled. TYPE: accelerometer, magnetic_field, gyroscope, light,
//                                     rotation_vector; VALUES: in Android's units, separated by commas.
// For instance "accelerometer=0,0,9.81 light=250@1500:40". The tests never read the sensors of the PC.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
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

struct Options {
  enum class Kind { kWindows, kNone, kSimulated };
  struct Simulated {
    int type = 0;
    std::vector<std::pair<int64_t, std::vector<float>>> values;  // from so many milliseconds on; the first from 0
  };
  Kind kind = Kind::kWindows;
  std::vector<Simulated> sensors;
};
Options parse_options(const char* text);
// Replaces what the environment says, as at the start of a process; no sensor may be enabled (unit tests).
void configure(const Options& options);

// Those of the device, looked for once; they live as long as the process.
const std::vector<Sensor>& list();
const Sensor* find(int handle);

// SensorService::isSensorInCappedSet: those an application without HIGH_SAMPLING_RATE_SENSORS reads at 200 Hz at most.
bool rate_capped_type(int type);
constexpr int kCappedPeriodUs = 5000;

// SensorEventConnection::hasSensorAccess, for the whole process (one uid): without it the queues get no event. True until
// told otherwise.
void set_access(bool active);

// status_t
constexpr int kOk = 0, kPermissionDenied = -1, kBadValue = -22, kInvalidOperation = -38;

struct Limits {
  bool capped = false;      // targets Android 12 or later without HIGH_SAMPLING_RATE_SENSORS
  bool debuggable = false;  // and is then told so
};

// Sensor.getMinDelay as such an application sees it (SensorService::getSensorList).
int min_delay_us(const Sensor& sensor, const Limits& limits);

struct Event {
  int handle = 0;
  int type = 0;
  bool flushed = false;   // META_DATA_FLUSH_COMPLETE; without values
  int64_t timestamp = 0;  // clock::monotonic_nanos
  Reading reading;
};

// SensorEventConnection: the sensors one client has enabled and the events that wait for it.
class Queue {
 public:
  // `wake`: called when events come to an empty queue, from the sampling thread or that of flush; it may still be called
  // by the former just after the queue is gone.
  Queue(const Limits& limits, std::function<void()> wake);
  ~Queue();
  Queue(const Queue&) = delete;
  Queue& operator=(const Queue&) = delete;

  int enable(int handle, int period_us);
  int disable(int handle);
  int set_rate(int handle, int64_t period_ns);
  int flush();
  std::vector<Event> take(size_t most);
  bool empty() const;

  struct State;

 private:
  const std::shared_ptr<State> state_;
};

}  // namespace aa::bridge::sensors
