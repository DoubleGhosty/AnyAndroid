// libandroid's ASensorManager (framework-bridge/native_sensors.cpp) as a library calls it, by the names platform_symbol
// gives, System V: a device without sensors, then simulated ones and the looper that waits for them.
#include <windows.h>

#include <climits>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/host_sensors.h"
#include "test.h"
#include "vfs/vfs.h"

using namespace aa;
namespace sensors = bridge::sensors;

namespace {

struct Fixture {
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / ("aa-sensors-" + std::to_string(GetCurrentProcessId()));
  vfs::Vfs fs;
  explicit Fixture(const char* options) {
    std::filesystem::create_directories(dir);
    fs.mount("/", vfs::host_mount(dir, true));
    bionic::Process p;
    p.vfs = &fs;
    p.symbols = &bridge::platform_symbol;
    bionic::attach(std::move(p));
    sensors::set_access(true);
    sensors::configure(sensors::parse_options(options));
  }
  ~Fixture() {
    bionic::attach({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
};

template <typename F>
F ndk(const char* name) {
  void* p = bionic::lookup(name);
  if (!p) throw test::Failure(std::string("symbole absent : ") + name);
  return reinterpret_cast<F>(p);
}
#define NDK(R, name, ...) ndk<R(AA_SYSV*)(__VA_ARGS__)>(name)

using List = void* const*;
constexpr int kBadValue = -22, kTimeout = -3, kIdent = 3;

int poll(int ms) { return NDK(int, "ALooper_pollOnce", int, int*, int*, void**)(ms, nullptr, nullptr, nullptr); }
int poll_ident() {
  for (int i = 0; i < 100; ++i) {
    if (const int got = poll(100); got != kTimeout && got != -1 /* WAKE */) return got;
  }
  return kTimeout;
}

}  // namespace

TEST(native_sensors_of_a_device_without_any) {
  Fixture f("none");
  void* manager = NDK(void*, "ASensorManager_getInstanceForPackage", const char*)("com.example.none");
  CHECK(manager != nullptr && manager == NDK(void*, "ASensorManager_getInstanceForPackage", const char*)("com.example.none"));
  List list = nullptr;
  auto get_list = NDK(int, "ASensorManager_getSensorList", void*, List*);
  CHECK_EQ(get_list(manager, &list), 0);
  CHECK(list != nullptr);
  CHECK_EQ(get_list(nullptr, &list), kBadValue);
  CHECK(NDK(void*, "ASensorManager_getDefaultSensor", void*, int)(manager, 1) == nullptr);
  void* looper = NDK(void*, "ALooper_prepare", int)(1 /* ALLOW_NON_CALLBACKS */);
  auto create = NDK(void*, "ASensorManager_createEventQueue", void*, void*, int, void*, void*);
  CHECK(create(manager, nullptr, kIdent, nullptr, nullptr) == nullptr);
  void* queue = create(manager, looper, kIdent, nullptr, nullptr);
  CHECK(queue != nullptr);
  CHECK_EQ(NDK(int, "ASensorEventQueue_hasEvents", void*)(queue), -1);
  char events[104];
  CHECK_EQ(NDK(int64_t, "ASensorEventQueue_getEvents", void*, void*, size_t)(queue, events, 1), 0);
  CHECK_EQ(NDK(int, "ASensorEventQueue_enableSensor", void*, void*)(queue, nullptr), kBadValue);
  CHECK_EQ(poll(0), kTimeout);
  CHECK_EQ(NDK(int, "ASensorManager_destroyEventQueue", void*, void*)(manager, queue), 0);
  CHECK_EQ(NDK(int, "ASensor_getMinDelay", void*)(nullptr), INT32_MIN);
  CHECK_EQ(NDK(int, "ASensor_getType", void*)(nullptr), -1);
}

TEST(native_sensors_looper) {
  Fixture f("accelerometer=0.5,0,9.75 light=250");
  void* manager = NDK(void*, "ASensorManager_getInstanceForPackage", const char*)("com.example.looper");
  List list = nullptr;
  CHECK_EQ(NDK(int, "ASensorManager_getSensorList", void*, List*)(manager, &list), 2);
  void* accelerometer = NDK(void*, "ASensorManager_getDefaultSensor", void*, int)(manager, 1);
  void* light = NDK(void*, "ASensorManager_getDefaultSensorEx", void*, int, bool)(manager, 5, false);
  CHECK(accelerometer == list[0] && light == list[1]);
  CHECK(NDK(void*, "ASensorManager_getDefaultSensorEx", void*, int, bool)(manager, 5, true) == nullptr);
  CHECK_EQ(std::string_view(NDK(const char*, "ASensor_getStringType", void*)(light)), std::string_view("android.sensor.light"));
  CHECK_EQ(NDK(int, "ASensor_getReportingMode", void*)(light), 1);
  CHECK_EQ(NDK(float, "ASensor_getResolution", void*)(accelerometer), 0.01f);
  CHECK_EQ(NDK(int, "ASensor_getMinDelay", void*)(accelerometer), 2500);

  void* looper = NDK(void*, "ALooper_prepare", int)(1);
  void* queue = NDK(void*, "ASensorManager_createEventQueue", void*, void*, int, void*, void*)(manager, looper, kIdent, nullptr, nullptr);
  auto has = NDK(int, "ASensorEventQueue_hasEvents", void*);
  auto get = NDK(int64_t, "ASensorEventQueue_getEvents", void*, void*, size_t);
  auto enable = NDK(int, "ASensorEventQueue_registerSensor", void*, void*, int, int64_t);
  struct Event {
    int32_t version, sensor, type, reserved0;
    int64_t timestamp;
    float data[16];
    int32_t rest[4];
  } events[4] = {};
  static_assert(sizeof(Event) == 104);
  CHECK_EQ(enable(queue, light, -1, 0), kBadValue);
  CHECK_EQ(enable(queue, light, 0, 0), 0);
  CHECK_EQ(poll_ident(), kIdent);
  CHECK_EQ(has(queue), 1);
  CHECK_EQ(get(queue, events, 4), 1);
  CHECK(events[0].version == 104 && events[0].type == 5 && events[0].data[0] == 250.0f && events[0].timestamp > 0);
  CHECK_EQ(has(queue), -1);
  CHECK_EQ(poll(50), kTimeout);  // nothing is left to read

  // As long as events remain, the looper says so.
  CHECK_EQ(enable(queue, accelerometer, 2500, 0), 0);
  Sleep(100);
  CHECK_EQ(NDK(int, "ASensorEventQueue_disableSensor", void*, void*)(queue, accelerometer), 0);
  Sleep(50);
  int count = 0;
  while (poll(20) == kIdent) {
    CHECK_EQ(get(queue, events, 1), 1);
    CHECK(events[0].data[2] == 9.75f);
    int8_t status = 0;
    std::memcpy(&status, &events[0].data[3], 1);
    CHECK_EQ(int(status), 3);
    ++count;
  }
  CHECK(count >= 3);
  CHECK_EQ(has(queue), -1);
  CHECK_EQ(NDK(int, "ASensorManager_destroyEventQueue", void*, void*)(manager, queue), 0);
  CHECK_EQ(poll(0), kTimeout);
}
