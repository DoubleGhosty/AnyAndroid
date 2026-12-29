#pragma once
// libcamera2ndk, android-17.0.0_r1 (frameworks/av/camera/ndk): its metadata and its requests, which need no camera
// (camera2ndk_metadata.cpp), for the manager, the devices and their sessions (camera2ndk_native.cpp).
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "framework-bridge/camera_metadata.h"

namespace aa::bridge::ndk_camera {

// camera_status_t.
constexpr int32_t kOk = 0, kErrorUnknown = -10000, kInvalidParameter = -10001, kDisconnected = -10002, kNotFound = -10004,
                  kErrorDevice = -10005, kErrorService = -10006, kSessionClosed = -10007, kInvalidOperation = -10008,
                  kConfigureFail = -10009, kInUse = -10010, kMaxInUse = -10011, kDisabled = -10012, kPermissionDenied = -10013,
                  kUnsupported = -10014;

int32_t invalid(const char* function);  // logged; kInvalidParameter

struct ConstEntry {  // ACameraMetadata_const_entry
  uint32_t tag;
  uint8_t type;
  uint32_t count;
  const void* data;
};
static_assert(sizeof(ConstEntry) == 24);

// ACameraMetadata.
struct Metadata {
  enum class Kind { kRequest, kCharacteristics, kResult };
  Metadata(CameraMetadata d, Kind k);
  Metadata(const Metadata& other);
  Metadata& operator=(const Metadata&) = delete;

  int32_t get(uint32_t tag, ConstEntry* entry) const;
  int32_t set(uint32_t tag, uint8_t type, uint32_t count, const void* values);
  void tags(int32_t* count, const uint32_t** out) const;
  CameraMetadata copy() const;

  const Kind kind;

 private:
  mutable std::mutex lock_;
  CameraMetadata data_;
  mutable std::vector<uint32_t> tags_;  // what `tags` gave, until the next `set`
};

// ACaptureRequest. No camera here is made of several: there are no settings of a physical one.
struct Request {
  explicit Request(CameraMetadata settings_) : settings(std::move(settings_), Metadata::Kind::kRequest) {}
  Metadata settings;
  std::set<void*> targets;  // ANativeWindow
  void* context = nullptr;
};

void* metadata_symbol(std::string_view name);

}  // namespace aa::bridge::ndk_camera
