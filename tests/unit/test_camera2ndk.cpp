// libcamera2ndk for native code, without a camera nor a runtime (framework-bridge/camera2ndk_metadata.cpp and what of
// camera2ndk_native.cpp needs neither): the metadata and the settings of a request, called as a library calls them, by the
// names platform_symbol gives, System V; the targets and the outputs; what is refused.
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "elf/elf_loader.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/camera2ndk.h"
#include "test.h"

using namespace aa;
using bridge::CameraMetadata;
using bridge::ndk_camera::ConstEntry;
using bridge::ndk_camera::Metadata;
using bridge::ndk_camera::Request;

namespace {

template <typename F>
F ndk(const char* name) {
  void* p = bridge::platform_symbol(name);
  if (!p) throw test::Failure(std::string("symbole absent : ") + name);
  return reinterpret_cast<F>(p);
}
#define NDK(R, name, ...) ndk<R(AA_SYSV*)(__VA_ARGS__)>(name)

constexpr int32_t kInvalid = -10001, kNotFound = -10004, kInvalidCall = -10008, kNotShared = -10014;
constexpr uint32_t kOrientation = 0x070003, kQuality = 0x070004, kTimestamp = 0x0E0010, kVendor = 0x80000001;

template <typename T>
CameraMetadata::Entry entry(uint8_t type, const std::vector<T>& values) {
  const auto* p = reinterpret_cast<const uint8_t*>(values.data());
  return {type, std::vector<uint8_t>(p, p + values.size() * sizeof(T))};
}
template <typename T>
std::vector<T> read(const Metadata* m, const char* name) {
  uint32_t tag = 0;
  CHECK_EQ(NDK(int32_t, "ACameraMetadata_getTagFromName", const Metadata*, const char*, uint32_t*)(m, name, &tag), 0);
  ConstEntry e{};
  if (NDK(int32_t, "ACameraMetadata_getConstEntry", const Metadata*, uint32_t, ConstEntry*)(m, tag, &e)) return {};
  CHECK_EQ(e.tag, tag);
  const auto* p = static_cast<const T*>(e.data);
  return std::vector<T>(p, p + e.count);
}

}  // namespace

// What the NDK shows otherwise than Java: neither input nor reprocessing, JPEG by its public format.
TEST(camera2ndk_characteristics) {
  CameraMetadata m;
  const auto tag = [](const char* name) { return *bridge::camera_tag_of(name); };
  m.entries[tag("android.request.availableCapabilities")] = entry<uint8_t>(0, {0, 4, 5, 7, 6, 9});
  m.entries[tag("android.scaler.availableStreamConfigurations")] =
      entry<int32_t>(1, {0x21, 640, 480, 0, 0x22, 640, 480, 0, 0x22, 640, 480, 1, 0x23, 320, 240, 0});
  m.entries[tag("android.scaler.availableStallDurations")] = entry<int64_t>(3, {0x21, 640, 480, 50, 0x22, 640, 480, 0});
  const Metadata all(m, Metadata::Kind::kCharacteristics);
  CHECK(read<uint8_t>(&all, "android.request.availableCapabilities") == (std::vector<uint8_t>{0, 5, 6}));
  CHECK(read<int32_t>(&all, "android.scaler.availableStreamConfigurations") ==
        (std::vector<int32_t>{0x100, 640, 480, 0, 0x22, 640, 480, 0, 0x23, 320, 240, 0}));
  CHECK(read<int64_t>(&all, "android.scaler.availableStallDurations") ==
        (std::vector<int64_t>{0x21, 640, 480, 50, 0x100, 640, 480, 50, 0x22, 640, 480, 0}));

  // A copy lives by itself; no other than a request is written to.
  auto* copy = NDK(Metadata*, "ACameraMetadata_copy", const Metadata*)(&all);
  CHECK(read<uint8_t>(copy, "android.request.availableCapabilities").size() == 3);
  const uint8_t one = 1;
  CHECK_EQ(copy->set(kQuality, 0, 1, &one), kInvalid);
  NDK(void, "ACameraMetadata_free", Metadata*)(copy);
  uint32_t found = 0;
  CHECK_EQ(NDK(int32_t, "ACameraMetadata_getTagFromName", const Metadata*, const char*, uint32_t*)(&all, "android.rien", &found), kNotFound);
  CHECK_EQ(NDK(int32_t, "ACameraMetadata_getConstEntry", const Metadata*, uint32_t, ConstEntry*)(&all, kTimestamp, nullptr), kInvalid);
}

TEST(camera2ndk_request) {
  CameraMetadata m;
  m.entries[kTimestamp] = entry<int64_t>(3, {1});
  auto* r = new Request(m);
  const auto set_i32 = NDK(int32_t, "ACaptureRequest_setEntry_i32", Request*, uint32_t, uint32_t, const int32_t*);
  const auto set_u8 = NDK(int32_t, "ACaptureRequest_setEntry_u8", Request*, uint32_t, uint32_t, const uint8_t*);
  const auto get = NDK(int32_t, "ACaptureRequest_getConstEntry", const Request*, uint32_t, ConstEntry*);
  const int32_t turn = 90;
  const uint8_t quality = 70;
  ConstEntry e{};
  CHECK_EQ(set_i32(r, kOrientation, 1, &turn), 0);
  CHECK_EQ(set_u8(r, kQuality, 1, &quality), 0);
  CHECK_EQ(get(r, kOrientation, &e), 0);
  CHECK(e.type == 1 && e.count == 1 && *static_cast<const int32_t*>(e.data) == 90);
  // Of another type, not of a request, without values, of a vendor that is not there, and far too many.
  CHECK_EQ(set_i32(r, kQuality, 1, &turn), kInvalid);
  CHECK_EQ(set_i32(r, kTimestamp, 1, &turn), kInvalid);
  CHECK_EQ(set_i32(r, kOrientation, 1, nullptr), kInvalid);
  CHECK_EQ(set_i32(r, kVendor, 1, &turn), kInvalid);
  CHECK_EQ(set_i32(r, kOrientation, 0xFFFFFFFF, &turn), kInvalid);

  int32_t count = 0;
  const uint32_t* tags = nullptr;
  CHECK_EQ(NDK(int32_t, "ACaptureRequest_getAllTags", const Request*, int32_t*, const uint32_t**)(r, &count, &tags), 0);
  CHECK(std::vector<uint32_t>(tags, tags + count) == (std::vector<uint32_t>{kOrientation, kQuality, kTimestamp}));

  int context = 0, window = 0;
  void* target = nullptr;
  CHECK_EQ(NDK(int32_t, "ACameraOutputTarget_create", void*, void**)(nullptr, &target), kInvalid);
  CHECK_EQ(NDK(int32_t, "ACameraOutputTarget_create", void*, void**)(&window, &target), 0);
  CHECK_EQ(NDK(int32_t, "ACaptureRequest_addTarget", Request*, void*)(r, target), 0);
  CHECK_EQ(NDK(int32_t, "ACaptureRequest_setUserContext", Request*, void*)(r, &context), 0);
  auto* copy = NDK(Request*, "ACaptureRequest_copy", const Request*)(r);
  // Nothing takes an entry away.
  CHECK_EQ(set_i32(r, kOrientation, 0, nullptr), 0);
  CHECK_EQ(get(r, kOrientation, &e), kNotFound);
  CHECK_EQ(NDK(int32_t, "ACaptureRequest_removeTarget", Request*, void*)(r, target), 0);
  CHECK(r->targets.empty());
  NDK(void, "ACameraOutputTarget_free", void*)(target);
  NDK(void, "ACaptureRequest_free", Request*)(r);
  CHECK_EQ(get(copy, kOrientation, &e), 0);
  void* kept = nullptr;
  CHECK_EQ(NDK(int32_t, "ACaptureRequest_getUserContext", const Request*, void**)(copy, &kept), 0);
  CHECK(kept == &context && copy->targets.count(&window) == 1);
  CHECK_EQ(NDK(int32_t, "ACaptureRequest_setEntry_physicalCamera_i32", Request*, const char*, uint32_t, uint32_t, const int32_t*)(
               copy, "2", kOrientation, 1, &turn), kInvalid);
  NDK(void, "ACaptureRequest_free", Request*)(copy);
}

TEST(camera2ndk_outputs) {
  int first = 0, second = 0;
  void *alone = nullptr, *shared = nullptr, *all = nullptr;
  CHECK_EQ(NDK(int32_t, "ACaptureSessionOutput_create", void*, void**)(&first, &alone), 0);
  CHECK_EQ(NDK(int32_t, "ACaptureSessionSharedOutput_create", void*, void**)(&first, &shared), 0);
  const auto add = NDK(int32_t, "ACaptureSessionSharedOutput_add", void*, void*);
  const auto remove = NDK(int32_t, "ACaptureSessionSharedOutput_remove", void*, void*);
  CHECK_EQ(add(alone, &second), kInvalidCall);
  CHECK_EQ(add(shared, &first), kInvalid);
  CHECK_EQ(add(shared, &second), 0);
  CHECK_EQ(add(shared, &second), kInvalid);
  CHECK_EQ(remove(shared, &second), 0);
  CHECK_EQ(remove(shared, &second), kInvalid);
  CHECK_EQ(NDK(int32_t, "ACaptureSessionOutputContainer_create", void**)(&all), 0);
  CHECK_EQ(NDK(int32_t, "ACaptureSessionOutputContainer_add", void*, const void*)(all, alone), 0);
  CHECK_EQ(NDK(int32_t, "ACaptureSessionOutputContainer_add", void*, const void*)(all, alone), 0);
  CHECK_EQ(NDK(int32_t, "ACaptureSessionOutputContainer_remove", void*, const void*)(all, alone), 0);
  CHECK_EQ(NDK(int32_t, "ACaptureSessionOutputContainer_add", void*, const void*)(all, nullptr), kInvalid);
  NDK(void, "ACaptureSessionOutputContainer_free", void*)(all);
  NDK(void, "ACaptureSessionOutput_free", void*)(shared);
  NDK(void, "ACaptureSessionOutput_free", void*)(alone);
}

// Without a runtime there is no service: no camera, and none opens.
TEST(camera2ndk_without_service) {
  struct IdList {
    int32_t count;
    const char** ids;
  };
  void* manager = NDK(void*, "ACameraManager_create")();
  IdList* ids = nullptr;
  CHECK_EQ(NDK(int32_t, "ACameraManager_getCameraIdList", void*, IdList**)(manager, &ids), 0);
  CHECK_EQ(ids->count, 0);
  NDK(void, "ACameraManager_deleteCameraIdList", IdList*)(ids);
  void *states[3] = {}, *device = nullptr;
  CHECK_EQ(NDK(int32_t, "ACameraManager_openCamera", void*, const char*, void*, void**)(manager, "0", states, &device), kInvalid);
  CHECK_EQ(NDK(int32_t, "ACameraManager_openCamera", void*, const char*, void*, void**)(manager, "0", nullptr, &device), kInvalid);
  bool primary = false;
  CHECK_EQ(NDK(int32_t, "ACameraManager_openSharedCamera", void*, const char*, void*, void**, bool*)(manager, "0", states, &device, &primary),
           kNotShared);
  void* listener[3] = {};
  CHECK_EQ(NDK(int32_t, "ACameraManager_registerAvailabilityCallback", void*, void*)(manager, listener), kInvalid);
  CHECK_EQ(NDK(int32_t, "ACameraDevice_close", void*)(nullptr), kInvalid);
  CHECK_EQ(NDK(int32_t, "ACameraCaptureSession_stopRepeating", void*)(nullptr), kInvalid);
  CHECK(!device);
  NDK(void, "ACameraManager_delete", void*)(manager);
}
