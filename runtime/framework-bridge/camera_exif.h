#pragma once
// The Exif segment of a camera's JPEG, as the JPEG compressor of Android's emulated camera writes it
// (hardware/google/camera/devices/EmulatedCamera/hwl, android-17.0.0_r1): how to turn the picture, when and where it was
// taken, its thumbnail. What the camera does not know (exposure, sensitivity) is not said.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aa::bridge::camera {

struct ExifInfo {
  int32_t width = 0, height = 0;
  int32_t orientation = 0;       // degrees clockwise to turn it upright: a multiple of 90
  std::string date;              // "2026:12:29 07:03:00", local time; empty: unknown
  int32_t milliseconds = 0;
  float focal_length = 0, aperture = 0;  // millimetres, f-number; 0: unknown
  struct Place {
    double latitude = 0, longitude = 0, altitude = 0;
    int64_t seconds = 0;         // since 1970, UTC
    std::string method;          // "GPS"
  };
  std::optional<Place> place;
  std::vector<uint8_t> thumbnail;  // a JPEG; empty: none
};
// The whole APP1 segment, its marker included; without the thumbnail when it would not fit.
std::vector<uint8_t> exif_segment(const ExifInfo& info);
// `jpeg` with that segment after its first marker, in the place of a JFIF one; empty when it is no JPEG.
std::vector<uint8_t> with_exif(const std::vector<uint8_t>& jpeg, const ExifInfo& info);

}  // namespace aa::bridge::camera
