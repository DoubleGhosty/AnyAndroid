// The photograph of a camera: its Exif segment (framework-bridge/camera_exif.h), read back here entry by entry, and the parts
// of a picture that a zoom keeps (framework-bridge/camera_pictures.h).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "framework-bridge/camera_exif.h"
#include "framework-bridge/camera_pictures.h"
#include "test.h"

using namespace aa;
namespace camera = bridge::camera;
using bridge::CropRect;

namespace {

struct Tiff {
  std::vector<uint8_t> b;
  bool ok = true;
  uint32_t get(size_t at, size_t n) {
    if (at + n > b.size()) return ok = false, 0;
    uint32_t v = 0;
    for (size_t i = 0; i < n; ++i) v |= uint32_t(b[at + i]) << (8 * i);
    return v;
  }
  // The offset of each value, by tag; the next directory in `next`.
  std::map<uint32_t, uint32_t> directory(uint32_t at, uint32_t& next) {
    std::map<uint32_t, uint32_t> out;
    const uint32_t n = get(at, 2);
    uint32_t last = 0;
    for (uint32_t i = 0; ok && i < n; ++i) {
      const uint32_t e = at + 2 + 12 * i, tag = get(e, 2), type = get(e + 2, 2), count = get(e + 4, 4);
      if (i > 0 && tag <= last) ok = false;  // in the order of the tags
      last = tag;
      const uint32_t size = count * (type == 5 ? 8 : type == 4 ? 4 : type == 3 ? 2 : 1);
      const uint32_t value = size > 4 ? get(e + 8, 4) : e + 8;
      if (value + size > b.size()) ok = false;
      out[tag] = value;
    }
    next = get(at + 2 + 12 * n, 4);
    return out;
  }
  std::string text(uint32_t at) { return at < b.size() ? std::string(reinterpret_cast<const char*>(b.data()) + at) : ""; }
};

Tiff tiff_of(const std::vector<uint8_t>& jpeg) {
  Tiff t;
  const size_t length = size_t(jpeg[4]) << 8 | jpeg[5];
  if (jpeg[2] == 0xFF && jpeg[3] == 0xE1 && std::memcmp(jpeg.data() + 6, "Exif\0\0", 6) == 0 && 4 + length <= jpeg.size()) {
    t.b.assign(jpeg.begin() + 12, jpeg.begin() + std::ptrdiff_t(4 + length));
  }
  return t;
}

const std::vector<uint8_t> kJpeg = {0xFF, 0xD8, 0xFF, 0xE0, 0, 4, 1, 2, 0xFF, 0xDB, 0, 2, 0xFF, 0xD9};

}  // namespace

TEST(camera_exif_read_back) {
  camera::ExifInfo info;
  info.width = 1280, info.height = 720, info.orientation = 90;
  info.date = "2026:12:29 07:03:00";
  info.milliseconds = 42;
  info.focal_length = 2.83f, info.aperture = 2.0f;
  info.place = camera::ExifInfo::Place{-48.8584, 2.2945, -35.5, 1'700'000'000, "gps"};
  info.thumbnail = {0xFF, 0xD8, 7, 0xFF, 0xD9};
  const std::vector<uint8_t> out = camera::with_exif(kJpeg, info);
  // The JFIF segment is gone, the rest is there.
  CHECK(out.size() > 6 && std::vector<uint8_t>(out.end() - 6, out.end()) == std::vector<uint8_t>(kJpeg.end() - 6, kJpeg.end()));
  Tiff t = tiff_of(out);
  CHECK(t.get(0, 4) == 0x002A4949u);
  uint32_t next = 0, none = 1;
  auto main = t.directory(t.get(4, 4), next);
  CHECK_EQ(t.get(main[0x0112], 2), 6u);
  CHECK_EQ(t.text(main[0x0132]), info.date);
  auto exif = t.directory(t.get(main[0x8769], 4), none);
  CHECK_EQ(none, 0u);
  CHECK_EQ(t.get(exif[0xA002], 4), 1280u);
  CHECK_EQ(t.get(exif[0xA003], 4), 720u);
  CHECK_EQ(t.text(exif[0x9291]), std::string("042"));
  CHECK_EQ(t.get(exif[0x920A], 4), 2830u);
  auto gps = t.directory(t.get(main[0x8825], 4), none);
  CHECK_EQ(t.text(gps[1]), std::string("S"));
  CHECK_EQ(t.text(gps[3]), std::string("E"));
  const double latitude = t.get(gps[2], 4) + t.get(gps[2] + 8, 4) / 60.0 + t.get(gps[2] + 16, 4) / 10000.0 / 3600;
  CHECK(latitude > 48.85839 && latitude < 48.85841);
  CHECK_EQ(t.get(gps[5], 1), 1u);
  CHECK_EQ(t.text(gps[0x1D]), std::string("2023:11:14"));
  auto small = t.directory(next, none);
  const uint32_t at = t.get(small[0x0201], 4), size = t.get(small[0x0202], 4);
  CHECK_EQ(size, 5u);
  CHECK(at + size == t.b.size() && std::memcmp(t.b.data() + at, info.thumbnail.data(), size) == 0);
  CHECK(t.ok);
}

TEST(camera_exif_hostile) {
  camera::ExifInfo info;
  // A thumbnail that does not fit in a segment is left out; places that are not of this world too.
  info.thumbnail.assign(70000, 1);
  for (const double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 1e300, 91.0}) {
    info.place = camera::ExifInfo::Place{bad, 0, 0, 0, ""};
    Tiff t = tiff_of(camera::with_exif(kJpeg, info));
    uint32_t next = 1;
    auto main = t.directory(t.get(4, 4), next);
    CHECK(t.ok && next == 0 && main.count(0x8825) == 0);
    CHECK_EQ(t.get(main[0x0112], 2), 1u);
  }
  info.place = camera::ExifInfo::Place{0, 0, 0, std::numeric_limits<int64_t>::max(), std::string(1000, 'x')};
  CHECK(!camera::with_exif(kJpeg, info).empty());
  // What is no JPEG, or one whose first segment is longer than it.
  CHECK(camera::with_exif({}, info).empty());
  CHECK(camera::with_exif({0x89, 'P', 'N', 'G', 1, 2}, info).empty());
  CHECK(!camera::with_exif({0xFF, 0xD8, 0xFF, 0xE0, 0xFF, 0xFF, 1}, info).empty());
}

TEST(camera_crop_and_mirror) {
  // 8 x 4: the colour is the column and the row.
  std::vector<uint32_t> in(32);
  for (uint32_t y = 0; y < 4; ++y) {
    for (uint32_t x = 0; x < 8; ++x) in[y * 8 + x] = 0xFF000000u | x << 8 | y;
  }
  std::vector<uint32_t> out(8);
  camera::crop_picture(in.data(), 8, 4, {2, 1, 6, 3}, out.data(), 4, 2);
  for (uint32_t i = 0; i < 8; ++i) CHECK_EQ(out[i], in[(1 + i / 4) * 8 + 2 + i % 4]);
  camera::mirror_picture(out.data(), 4, 2);
  CHECK_EQ(out[0], in[8 + 5]);
  CHECK_EQ(out[7], in[16 + 2]);
  // Brought back inside, whatever is asked.
  constexpr int32_t kMost = std::numeric_limits<int32_t>::max(), kLeast = std::numeric_limits<int32_t>::min();
  for (const CropRect& r : {CropRect{kLeast, kLeast, kMost, kMost}, CropRect{kMost, kMost, kLeast, kLeast}, CropRect{7, 3, 7, 3},
                            CropRect{100, 100, 200, 200}, CropRect{-5, -5, -1, -1}}) {
    std::vector<uint32_t> any(6);
    camera::crop_picture(in.data(), 8, 4, r, any.data(), 3, 2);
    for (uint32_t c : any) CHECK_EQ(c >> 24, 0xFFu);
  }
}

// Camera.PreviewCallback: Cr before Cb in both formats; YV12 has rows of 16 bytes; nothing past what it says.
TEST(camera_preview_frames) {
  // 20x4: left half red, right half blue.
  std::vector<uint32_t> rgba(20 * 4);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = i % 20 < 10 ? 0xFF0000FFu : 0xFFFF0000u;
  std::vector<uint8_t> out(1000, 0xAA);
  const size_t nv21 = camera::preview_frame(rgba.data(), 20, 4, false, out.data(), out.size());
  CHECK_EQ(nv21, size_t(20 * 4 * 3 / 2));
  CHECK(out[nv21] == 0xAA);
  CHECK(out[0] >= 75 && out[0] <= 77 && out[19] >= 28 && out[19] <= 30);
  CHECK(out[80] >= 254 && out[81] >= 83 && out[81] <= 86);    // red: Cr, Cb
  CHECK(out[98] >= 106 && out[98] <= 108 && out[99] >= 254);  // blue
  CHECK_EQ(camera::preview_frame(rgba.data(), 20, 4, true, nullptr, 0), size_t(32 * 4 + 2 * 16 * 2));
  std::vector<uint8_t> planes(192, 0xAA);
  CHECK_EQ(camera::preview_frame(rgba.data(), 20, 4, true, planes.data(), planes.size() - 1), size_t(192));
  CHECK(planes[0] == 0xAA);  // too small: untouched
  camera::preview_frame(rgba.data(), 20, 4, true, planes.data(), planes.size());
  CHECK(planes[32] == planes[0] && planes[20] == 0xAA);
  CHECK(planes[128] >= 254 && planes[128 + 9] <= 108);              // Cr first
  CHECK(planes[160] <= 86 && planes[160 + 9] >= 254 && planes[191] == 0xAA);  // then Cb
}
