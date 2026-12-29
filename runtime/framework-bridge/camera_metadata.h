#pragma once
// The metadata of a camera (its characteristics, the settings of a request, those of a result): libcameraservice's
// CameraMetadata and system/media/camera's camera_metadata.c, android-17.0.0_r1. Tags with one value or several of one
// type; packed, the bytes that travel in a Parcel and that the NDK reads.
//
// There is no vendor tag: nothing here has any to describe. Those of a packed buffer are kept, whatever their type.
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <vector>

namespace aa::rt {
class NativeRegistry;
}

namespace aa::bridge {

// camera_metadata_type_t's: byte, int32, float, int64, double, rational.
constexpr int32_t kCameraTypes = 6;
constexpr size_t kCameraTypeSize[kCameraTypes] = {1, 4, 4, 8, 8, 8};
constexpr uint64_t kNoCameraVendor = ~uint64_t(0);

int32_t camera_tag_type(uint32_t tag);                              // -1: no such tag
// What the NDK does of a tag: only read it, let a request have it, not list it.
enum class CameraTagUse { kRead = 0, kRequest = 1, kHidden = 2 };
CameraTagUse camera_tag_use(uint32_t tag);
const char* camera_tag_name(uint32_t tag);                          // null: no such tag
std::optional<uint32_t> camera_tag_of(std::string_view name);       // "android.jpeg.orientation"

struct CameraMetadata {
  struct Entry {
    uint8_t type = 0;
    std::vector<uint8_t> bytes;
    uint32_t count() const { return uint32_t(bytes.size() / kCameraTypeSize[type]); }
  };
  std::map<uint32_t, Entry> entries;
  uint64_t vendor = kNoCameraVendor;

  // validate_camera_metadata_structure, then a copy: nothing for bytes that lie about their sizes.
  static std::optional<CameraMetadata> parse(const uint8_t* data, size_t size);
  std::vector<uint8_t> pack() const;  // sorted; as large as it needs to be
  size_t packed_size() const;
};

// What a CameraMetadataNative.mMetadataPtr designates, null when it is closed; with the runtime's lock, as long as it is held.
CameraMetadata* java_camera_metadata(int64_t ptr);

void register_framework_camera_metadata(rt::NativeRegistry& r);
void register_framework_camera_info(rt::NativeRegistry& r);

}  // namespace aa::bridge
