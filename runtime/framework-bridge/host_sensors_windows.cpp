// Windows' own sensors: see host_sensors.h.
//
// Windows.Devices.Sensors, by its binary interface: MinGW has no windows.devices.sensors.h. The interfaces, the table of
// the classes, the conversion of the readings and the search are taken from an existing implementation, with its
// author's agreement, and adapted here; the identifiers and the order of the methods are those of the metadata of
// Windows 11 (Windows.Devices.winmd).
//
// NOT VERIFIED on a real sensor: no automatic test may read those of the PC (by hand: tools/dev/try-sensors.sh).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <windows.h>
// After windows.h.
#include <combaseapi.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>

#include "framework-bridge/host_sensors.h"

namespace aa::bridge::sensors {

// Not in an unnamed namespace: GCC would see that no class of this file implements them, and drop the calls.
namespace abi {

struct DateTime {
  int64_t universal_time;
};

// IAccelerometerStatics and the like: null when the PC has no such sensor.
struct IStatics : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE GetDefault(IUnknown** sensor) = 0;
};

// IAccelerometer, IGyrometer, IMagnetometer, ILightSensor and IOrientationSensor all begin with these.
struct ISensorBase : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE GetCurrentReading(IUnknown** reading) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_MinimumReportInterval(UINT32* ms) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_ReportInterval(UINT32 ms) = 0;
};

struct IAccelerometerReading : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Timestamp(DateTime* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AccelerationX(double* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AccelerationY(double* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AccelerationZ(double* value) = 0;
};

struct IGyrometerReading : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Timestamp(DateTime* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AngularVelocityX(double* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AngularVelocityY(double* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AngularVelocityZ(double* value) = 0;
};

struct IMagnetometerReading : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Timestamp(DateTime* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_MagneticFieldX(float* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_MagneticFieldY(float* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_MagneticFieldZ(float* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_DirectionalAccuracy(int* value) = 0;
};

struct ILightSensorReading : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Timestamp(DateTime* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IlluminanceInLux(float* value) = 0;
};

struct ISensorQuaternion : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_W(float* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_X(float* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Y(float* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Z(float* value) = 0;
};

struct IOrientationSensorReading : public IInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Timestamp(DateTime* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_RotationMatrix(IUnknown** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Quaternion(ISensorQuaternion** value) = 0;
};

}  // namespace abi

namespace {

using namespace abi;

struct Releaser {
  void operator()(IUnknown* p) const { p->Release(); }
};
template <typename T>
using Com = std::unique_ptr<T, Releaser>;

constexpr float kGravity = 9.80665f;
constexpr float kDegreesToRadians = 3.14159265358979f / 180.0f;

class WindowsSource : public Source {
 public:
  WindowsSource(Com<ISensorBase> sensor, int type) : sensor_(std::move(sensor)), type_(type) {}

  bool read(Reading& r) override {
    IUnknown* raw = nullptr;
    if (FAILED(sensor_->GetCurrentReading(&raw)) || !raw) return false;
    const Com<IUnknown> reading(raw);
    switch (type_) {
      case kAccelerometer: {
        // Windows: in g, -1 on Z when lying face up; Android: in m/s², +g on Z.
        auto* a = static_cast<IAccelerometerReading*>(raw);
        double x = 0, y = 0, z = 0;
        if (FAILED(a->get_AccelerationX(&x)) || FAILED(a->get_AccelerationY(&y)) || FAILED(a->get_AccelerationZ(&z))) return false;
        r.values[0] = float(-x) * kGravity;
        r.values[1] = float(-y) * kGravity;
        r.values[2] = float(-z) * kGravity;
        return true;
      }
      case kGyroscope: {
        auto* g = static_cast<IGyrometerReading*>(raw);
        double x = 0, y = 0, z = 0;
        if (FAILED(g->get_AngularVelocityX(&x)) || FAILED(g->get_AngularVelocityY(&y)) || FAILED(g->get_AngularVelocityZ(&z))) {
          return false;
        }
        r.values[0] = float(x) * kDegreesToRadians;
        r.values[1] = float(y) * kDegreesToRadians;
        r.values[2] = float(z) * kDegreesToRadians;
        return true;
      }
      case kMagneticField: {
        auto* m = static_cast<IMagnetometerReading*>(raw);
        // MagnetometerAccuracy: Unknown, Unreliable, Approximate, High.
        constexpr int kAccuracies[] = {1, 0, 2, 3};
        int accuracy = 0;
        if (SUCCEEDED(m->get_DirectionalAccuracy(&accuracy)) && accuracy >= 0 && accuracy < 4) r.accuracy = kAccuracies[accuracy];
        return SUCCEEDED(m->get_MagneticFieldX(&r.values[0])) && SUCCEEDED(m->get_MagneticFieldY(&r.values[1])) &&
               SUCCEEDED(m->get_MagneticFieldZ(&r.values[2]));
      }
      case kLight:
        return SUCCEEDED(static_cast<ILightSensorReading*>(raw)->get_IlluminanceInLux(&r.values[0]));
      case kRotationVector: {
        ISensorQuaternion* q = nullptr;
        if (FAILED(static_cast<IOrientationSensorReading*>(raw)->get_Quaternion(&q)) || !q) return false;
        const Com<ISensorQuaternion> owner(q);
        r.values[4] = -1;  // the accuracy of the heading: unknown
        return SUCCEEDED(q->get_X(&r.values[0])) && SUCCEEDED(q->get_Y(&r.values[1])) && SUCCEEDED(q->get_Z(&r.values[2])) &&
               SUCCEEDED(q->get_W(&r.values[3]));
      }
      default:
        return false;
    }
  }

  void set_interval_us(int period) override {
    // Below its minimum, Windows refuses (E_INVALIDARG); 0 gives the interval back.
    sensor_->put_ReportInterval(period ? std::max(UINT32(period) / 1000, minimum_interval_ms()) : 0);
  }

  UINT32 minimum_interval_ms() {
    UINT32 ms = 0;
    return SUCCEEDED(sensor_->get_MinimumReportInterval(&ms)) ? ms : 0;
  }

 private:
  const Com<ISensorBase> sensor_;
  const int type_;
};

struct WindowsClass {
  const wchar_t* class_name;
  IID statics;
  int type;
  const char *name, *label;
  float max_range, resolution;
  int flags;
};

const WindowsClass kWindowsClasses[] = {
    {L"Windows.Devices.Sensors.Accelerometer",
     {0xA5E28B74, 0x5A87, 0x4A2D, {0xBE, 0xCC, 0x0F, 0x90, 0x6E, 0xA0, 0x61, 0xDD}},
     kAccelerometer, "Windows Accelerometer", "accéléromètre", 8 * kGravity, 0.001f * kGravity, kContinuous},
    {L"Windows.Devices.Sensors.Gyrometer",
     {0x83B6E7C9, 0xE49D, 0x4B39, {0x86, 0xE6, 0xCD, 0x55, 0x4B, 0xE4, 0xC5, 0xC1}},
     kGyroscope, "Windows Gyrometer", "gyromètre", 2000 * kDegreesToRadians, 0.01f * kDegreesToRadians, kContinuous},
    {L"Windows.Devices.Sensors.Magnetometer",
     {0x853C64CC, 0x0698, 0x4DDA, {0xA6, 0xDF, 0x9C, 0xB9, 0xCC, 0x4A, 0xB4, 0x0A}},
     kMagneticField, "Windows Magnetometer", "magnétomètre", 2000, 0.1f, kContinuous},
    {L"Windows.Devices.Sensors.LightSensor",
     {0x45DB8C84, 0xC3A8, 0x471E, {0x9A, 0x53, 0x64, 0x57, 0xFA, 0xD8, 0x7C, 0x0E}},
     kLight, "Windows Light Sensor", "lumière", 100000, 1, kOnChange},
    {L"Windows.Devices.Sensors.OrientationSensor",
     {0x10EF8712, 0xFB4C, 0x428A, {0x89, 0x8B, 0x27, 0x65, 0xE4, 0x09, 0xE6, 0x69}},
     kRotationVector, "Windows Orientation Sensor", "orientation", 1, 0.0001f, kContinuous},
};

HRESULT default_sensor(const WindowsClass& c, Com<ISensorBase>& out) {
  HSTRING name = nullptr;
  HRESULT hr = WindowsCreateString(c.class_name, UINT32(std::wcslen(c.class_name)), &name);
  if (FAILED(hr)) return hr;
  void* found = nullptr;
  hr = RoGetActivationFactory(name, c.statics, &found);
  WindowsDeleteString(name);
  if (FAILED(hr)) return hr;
  const Com<IStatics> statics(static_cast<IStatics*>(found));
  IUnknown* sensor = nullptr;
  hr = statics->GetDefault(&sensor);
  // The default interface of the class, whose first methods are those of ISensorBase.
  if (SUCCEEDED(hr) && sensor) out.reset(static_cast<ISensorBase*>(sensor));
  return hr;
}

std::vector<Sensor> find(std::string& said) {
  std::vector<Sensor> list;
  for (const WindowsClass& c : kWindowsClasses) {
    Com<ISensorBase> sensor;
    const HRESULT hr = default_sensor(c, sensor);
    char error[24];
    std::snprintf(error, sizeof error, "0x%08lx", static_cast<unsigned long>(hr));
    if (!said.empty()) said += ", ";
    said += std::string(c.label) + " " + (FAILED(hr) ? error : sensor ? "présent" : "absent");
    if (!sensor) continue;
    auto source = std::make_shared<WindowsSource>(std::move(sensor), c.type);
    Sensor s;
    s.handle = int(list.size()) + 1;
    s.type = c.type;
    s.name = c.name;
    s.vendor = "Microsoft (Windows.Devices.Sensors)";
    s.max_range = c.max_range;
    s.resolution = c.resolution;
    s.power = 0.5f;
    s.min_delay_us = c.flags == kOnChange ? 0 : int(std::clamp<UINT32>(source->minimum_interval_ms(), 1, 1000) * 1000);
    s.max_delay_us = 1'000'000;
    s.flags = c.flags;
    s.source = std::move(source);
    list.push_back(std::move(s));
  }
  return list;
}

}  // namespace

std::vector<Sensor> windows_sensors(std::string& said) {
  // The sensors outlive this call, and are read from another thread: the multithreaded apartment of the process stays.
  static const HRESULT apartment = [] {
    CO_MTA_USAGE_COOKIE cookie;
    return CoIncrementMTAUsage(&cookie);
  }();
  if (FAILED(apartment)) {
    said = "Windows Runtime indisponible";
    return {};
  }
  // The calling thread may be in an apartment of its own.
  std::vector<Sensor> list;
  std::thread([&] { list = find(said); }).join();
  return list;
}

}  // namespace aa::bridge::sensors
