// The metadata of cameras (framework-bridge/camera_metadata.h): its tags, packed and read back, and what a buffer that
// lies about its sizes gives.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "framework-bridge/camera_metadata.h"
#include "test.h"

using namespace aa;
using bridge::CameraMetadata;

namespace {

constexpr uint32_t kOrientation = 0x070003, kTimestamp = 0x0E0010, kColorTransform = 0x000001;

CameraMetadata sample() {
  CameraMetadata m;
  m.entries[kOrientation] = {1, {90, 0, 0, 0}};
  m.entries[kTimestamp] = {3, {1, 2, 3, 4, 5, 6, 7, 8}};
  m.entries[*bridge::camera_tag_of("android.control.aeAvailableModes")] = {0, {0, 1, 2, 3, 4}};
  m.entries[*bridge::camera_tag_of("android.control.availableEffects")] = {0, {}};
  m.entries[0x80000001] = {4, std::vector<uint8_t>(24, 7)};  // a vendor's
  m.vendor = 42;
  return m;
}

bool same(const CameraMetadata& a, const CameraMetadata& b) {
  if (a.vendor != b.vendor || a.entries.size() != b.entries.size()) return false;
  for (const auto& [tag, e] : a.entries) {
    const auto it = b.entries.find(tag);
    if (it == b.entries.end() || it->second.type != e.type || it->second.bytes != e.bytes) return false;
  }
  return true;
}

void put(std::vector<uint8_t>& bytes, size_t at, uint32_t v) { std::memcpy(bytes.data() + at, &v, 4); }

}  // namespace

TEST(camera_metadata_tags) {
  CHECK_EQ(*bridge::camera_tag_of("android.jpeg.orientation"), kOrientation);
  CHECK_EQ(*bridge::camera_tag_of("android.sensor.timestamp"), kTimestamp);
  CHECK_EQ(*bridge::camera_tag_of("android.sensor.info.activeArraySize"), 0x0F0000u);
  CHECK_EQ(*bridge::camera_tag_of("android.sync.frameNumber"), 0x170000u);
  CHECK_EQ(bridge::camera_tag_type(kOrientation), 1);
  CHECK_EQ(bridge::camera_tag_type(kTimestamp), 3);
  CHECK_EQ(bridge::camera_tag_type(kColorTransform), 5);
  CHECK_EQ(std::string(bridge::camera_tag_name(kColorTransform)), std::string("android.colorCorrection.transform"));
  CHECK(!bridge::camera_tag_of("android.jpeg"));
  CHECK(!bridge::camera_tag_of(""));
  CHECK_EQ(bridge::camera_tag_type(0x00FFFF), -1);
  CHECK_EQ(bridge::camera_tag_type(0x80000001), -1);
  CHECK(!bridge::camera_tag_name(0xFFFFFFFF));
}

TEST(camera_metadata_round_trip) {
  const CameraMetadata m = sample();
  const std::vector<uint8_t> bytes = m.pack();
  CHECK_EQ(bytes.size(), m.packed_size());
  CHECK_EQ(bytes.size(), size_t(48 + 5 * 16 + 8 + 8 + 24));
  const auto back = CameraMetadata::parse(bytes.data(), bytes.size());
  CHECK(back.has_value());
  CHECK(back && same(m, *back));
  // More bytes than the metadata says it has; an empty one.
  std::vector<uint8_t> longer = bytes;
  longer.resize(longer.size() + 100);
  CHECK(CameraMetadata::parse(longer.data(), longer.size()).has_value());
  const std::vector<uint8_t> none = CameraMetadata().pack();
  CHECK_EQ(none.size(), size_t(48));
  CHECK(CameraMetadata::parse(none.data(), none.size())->entries.empty());
}

TEST(camera_metadata_hostile) {
  const std::vector<uint8_t> good = sample().pack();
  const auto refused = [&](size_t at, uint32_t value) {
    std::vector<uint8_t> bytes = good;
    put(bytes, at, value);
    return !CameraMetadata::parse(bytes.data(), bytes.size());
  };
  for (size_t n = 0; n < good.size(); ++n) CHECK(!CameraMetadata::parse(good.data(), n));
  CHECK(!CameraMetadata::parse(nullptr, 1000));
  // The header: size, count and capacity of the entries, their start, count, capacity and start of the data.
  CHECK(refused(0, uint32_t(good.size() + 1)));
  CHECK(refused(0, 48));
  CHECK(refused(12, 6));
  CHECK(refused(16, 4));
  CHECK(refused(16, 0x10000000));  // times 16: 2^32
  CHECK(refused(16, 0xFFFFFFFF));
  CHECK(refused(20, 0));
  CHECK(refused(20, 50));
  CHECK(refused(20, 0xFFFFFFF0));
  CHECK(refused(24, 1000));
  CHECK(refused(28, 1000));
  CHECK(refused(28, 0xFFFFFFFF));
  CHECK(refused(32, 0xFFFFFFF8));
  CHECK(refused(32, 132));
  // The entries, by tag: the five effects modes are the second, the timestamp the fourth.
  const size_t modes = 48, stamp = 48 + 3 * 16;
  uint32_t tag = 0;
  std::memcpy(&tag, good.data() + stamp, 4);
  CHECK_EQ(tag, kTimestamp);
  CHECK(refused(stamp + 4, 0x20000000));  // times 8: 2^32
  CHECK(refused(stamp + 4, 0xFFFFFFFF));
  CHECK(refused(stamp + 4, 100));
  CHECK(refused(stamp + 8, 4));
  CHECK(refused(stamp + 8, 0xFFFFFFF8));
  CHECK(refused(stamp + 12, 6));
  CHECK(refused(stamp + 12, 4));  // a double, as large as an int64
  CHECK(refused(stamp, 0x0EFFFF));
  std::memcpy(&tag, good.data() + modes, 4);
  CHECK(!std::string(bridge::camera_tag_name(tag)).empty());
  // Two entries that share their data.
  CameraMetadata twice;
  twice.entries[0x80000001] = {0, std::vector<uint8_t>(64, 1)};
  twice.entries[0x80000002] = {0, std::vector<uint8_t>(8, 1)};
  std::vector<uint8_t> shared = twice.pack();
  put(shared, 64 + 4, 64);
  put(shared, 64 + 8, 0);
  CHECK(!CameraMetadata::parse(shared.data(), shared.size()));

  // Whatever the bytes, it answers, and what it accepts packs and reads back.
  std::mt19937 random(1157);
  int accepted = 0;
  for (int i = 0; i < 20000; ++i) {
    std::vector<uint8_t> bytes = good;
    for (int n = int(random() % 3) + 1; n > 0; --n) bytes[random() % bytes.size()] = uint8_t(random());
    const auto m = CameraMetadata::parse(bytes.data(), bytes.size());
    if (!m) continue;
    ++accepted;
    const std::vector<uint8_t> again = m->pack();
    const auto back = CameraMetadata::parse(again.data(), again.size());
    CHECK(back && same(*m, *back));
  }
  CHECK(accepted > 0);
}
