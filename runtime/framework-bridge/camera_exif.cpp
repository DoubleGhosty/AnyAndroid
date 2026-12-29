// See camera_exif.h. Exif 2.3 (JEITA CP-3451C), in little-endian order.
#include "framework-bridge/camera_exif.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <utility>

namespace aa::bridge::camera {

namespace {

enum Type : uint16_t { kByte = 1, kAscii = 2, kShort = 3, kLong = 4, kRational = 5, kUndefined = 7 };

// An IFD: its entries in the order of their tags, then the values of more than four bytes.
class Directory {
 public:
  void bytes(uint16_t tag, Type type, uint32_t count, std::vector<uint8_t> value) {
    entries_.push_back({tag, type, count, std::move(value)});
  }
  void ascii(uint16_t tag, const std::string& text) {
    std::vector<uint8_t> v(text.begin(), text.end());
    v.push_back(0);
    const uint32_t n = uint32_t(v.size());
    bytes(tag, kAscii, n, std::move(v));
  }
  void word(uint16_t tag, uint16_t v) { bytes(tag, kShort, 1, {uint8_t(v), uint8_t(v >> 8)}); }
  void number(uint16_t tag, uint32_t v) {
    std::vector<uint8_t> b;
    put32(b, v);
    bytes(tag, kLong, 1, std::move(b));
  }
  void rationals(uint16_t tag, const std::vector<std::pair<uint32_t, uint32_t>>& values) {
    std::vector<uint8_t> b;
    for (const auto& [n, d] : values) put32(b, n), put32(b, d);
    bytes(tag, kRational, uint32_t(values.size()), std::move(b));
  }
  // The value of a number that is there already.
  void point(uint16_t tag, uint32_t at) {
    for (Entry& e : entries_) {
      if (e.tag != tag) continue;
      e.value.clear();
      put32(e.value, at);
    }
  }
  size_t size() const {
    size_t n = 2 + entries_.size() * 12 + 4;
    for (const Entry& e : entries_) n += e.value.size() > 4 ? (e.value.size() + 1) & ~size_t(1) : 0;
    return n;
  }
  // At `start` of the TIFF header.
  void write(std::vector<uint8_t>& out, uint32_t start, uint32_t next) {
    std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) { return a.tag < b.tag; });
    uint32_t data = start + uint32_t(2 + entries_.size() * 12 + 4);
    std::vector<uint8_t> values;
    put16(out, uint16_t(entries_.size()));
    for (const Entry& e : entries_) {
      put16(out, e.tag), put16(out, e.type), put32(out, e.count);
      if (e.value.size() > 4) {
        put32(out, data + uint32_t(values.size()));
        values.insert(values.end(), e.value.begin(), e.value.end());
        if (values.size() % 2) values.push_back(0);
      } else {
        for (size_t i = 0; i < 4; ++i) out.push_back(i < e.value.size() ? e.value[i] : 0);
      }
    }
    put32(out, next);
    out.insert(out.end(), values.begin(), values.end());
  }
  static void put16(std::vector<uint8_t>& b, uint16_t v) { b.push_back(uint8_t(v)), b.push_back(uint8_t(v >> 8)); }
  static void put32(std::vector<uint8_t>& b, uint32_t v) { put16(b, uint16_t(v)), put16(b, uint16_t(v >> 16)); }

 private:
  struct Entry {
    uint16_t tag;
    Type type;
    uint32_t count;
    std::vector<uint8_t> value;
  };
  std::vector<Entry> entries_;
};

// Degrees, minutes, and seconds in ten-thousandths.
std::vector<std::pair<uint32_t, uint32_t>> degrees(double v) {
  const uint64_t all = uint64_t(std::llround(std::abs(v) * 3600 * 10000));
  return {{uint32_t(all / 36000000), 1}, {uint32_t(all / 600000 % 60), 1}, {uint32_t(all % 600000), 10000}};
}

bool sound(const ExifInfo::Place& p) {
  return std::isfinite(p.latitude) && std::isfinite(p.longitude) && std::isfinite(p.altitude) && std::abs(p.latitude) <= 90 &&
         std::abs(p.longitude) <= 180 && std::abs(p.altitude) < 1e6 && p.seconds >= 0 && p.seconds < 253402300800;
}

std::vector<uint8_t> tiff(const ExifInfo& info, bool thumbnail) {
  Directory main, exif, gps, small;
  main.ascii(0x010F, "AnyAndroid");
  main.ascii(0x0110, "AnyAndroid");
  main.word(0x0112, info.orientation == 90 ? 6 : info.orientation == 180 ? 3 : info.orientation == 270 ? 8 : 1);
  main.rationals(0x011A, {{72, 1}});
  main.rationals(0x011B, {{72, 1}});
  main.word(0x0128, 2);  // inches
  main.word(0x0213, 1);  // YCbCrPositioning: centred
  if (!info.date.empty()) {
    main.ascii(0x0132, info.date);
    exif.ascii(0x9003, info.date);
    exif.ascii(0x9004, info.date);
    char text[16];
    std::snprintf(text, sizeof text, "%03d", int(std::clamp(info.milliseconds, 0, 999)));
    for (uint16_t tag : {0x9290, 0x9291, 0x9292}) exif.ascii(tag, text);
  }
  exif.bytes(0x9000, kUndefined, 4, {'0', '2', '3', '0'});
  exif.bytes(0x9101, kUndefined, 4, {1, 2, 3, 0});
  exif.bytes(0xA000, kUndefined, 4, {'0', '1', '0', '0'});
  if (info.aperture > 0 && info.aperture < 1000) exif.rationals(0x829D, {{uint32_t(std::lround(info.aperture * 100)), 100}});
  if (info.focal_length > 0 && info.focal_length < 10000) exif.rationals(0x920A, {{uint32_t(std::lround(info.focal_length * 1000)), 1000}});
  exif.word(0x9209, 0x20);  // no flash
  exif.word(0xA001, 1);     // sRGB
  exif.number(0xA002, uint32_t(info.width));
  exif.number(0xA003, uint32_t(info.height));
  const bool place = info.place && sound(*info.place);
  if (place) {
    const ExifInfo::Place& p = *info.place;
    gps.bytes(0, kByte, 4, {2, 3, 0, 0});
    gps.ascii(1, p.latitude < 0 ? "S" : "N");
    gps.rationals(2, degrees(p.latitude));
    gps.ascii(3, p.longitude < 0 ? "W" : "E");
    gps.rationals(4, degrees(p.longitude));
    gps.bytes(5, kByte, 1, {uint8_t(p.altitude < 0 ? 1 : 0)});
    gps.rationals(6, {{uint32_t(std::llround(std::abs(p.altitude) * 1000)), 1000}});
    const int64_t s = p.seconds % 86400;
    gps.rationals(7, {{uint32_t(s / 3600), 1}, {uint32_t(s / 60 % 60), 1}, {uint32_t(s % 60), 1}});
    if (!p.method.empty()) {
      const std::string method = p.method.substr(0, 32);
      std::vector<uint8_t> v = {'A', 'S', 'C', 'I', 'I', 0, 0, 0};
      v.insert(v.end(), method.begin(), method.end());
      const uint32_t n = uint32_t(v.size());
      gps.bytes(0x1B, kUndefined, n, std::move(v));
    }
    const std::chrono::year_month_day day{std::chrono::sys_days{std::chrono::days{p.seconds / 86400}}};
    char text[48];
    std::snprintf(text, sizeof text, "%04d:%02u:%02u", int(day.year()), unsigned(day.month()), unsigned(day.day()));
    gps.ascii(0x1D, text);
  }

  // The sizes do not depend on the offsets, written as numbers of four bytes.
  main.number(0x8769, 0);
  if (place) main.number(0x8825, 0);
  const uint32_t exif_at = 8 + uint32_t(main.size()), gps_at = exif_at + uint32_t(exif.size()),
                 small_at = gps_at + (place ? uint32_t(gps.size()) : 0);
  if (thumbnail) {
    small.word(0x0103, 6);  // JPEG
    small.rationals(0x011A, {{72, 1}});
    small.rationals(0x011B, {{72, 1}});
    small.word(0x0128, 2);
    small.number(0x0202, uint32_t(info.thumbnail.size()));
    small.number(0x0201, 0);
  }
  main.point(0x8769, exif_at);
  if (place) main.point(0x8825, gps_at);
  if (thumbnail) small.point(0x0201, small_at + uint32_t(small.size()));
  std::vector<uint8_t> out = {'I', 'I', 42, 0, 8, 0, 0, 0};
  main.write(out, 8, thumbnail ? small_at : 0);
  exif.write(out, exif_at, 0);
  if (place) gps.write(out, gps_at, 0);
  if (thumbnail) {
    small.write(out, small_at, 0);
    out.insert(out.end(), info.thumbnail.begin(), info.thumbnail.end());
  }
  return out;
}

}  // namespace

std::vector<uint8_t> exif_segment(const ExifInfo& info) {
  constexpr size_t kMost = 65535 - 2 - 6;
  std::vector<uint8_t> body = tiff(info, !info.thumbnail.empty());
  if (body.size() > kMost) body = tiff(info, false);
  const size_t length = body.size() + 2 + 6;
  std::vector<uint8_t> out = {0xFF, 0xE1, uint8_t(length >> 8), uint8_t(length), 'E', 'x', 'i', 'f', 0, 0};
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

std::vector<uint8_t> with_exif(const std::vector<uint8_t>& jpeg, const ExifInfo& info) {
  if (jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) return {};
  size_t rest = 2;
  if (jpeg[2] == 0xFF && jpeg[3] == 0xE0 && jpeg.size() >= 6) {
    const size_t after = 4 + (size_t(jpeg[4]) << 8 | jpeg[5]);
    if (after <= jpeg.size()) rest = after;
  }
  std::vector<uint8_t> out = {0xFF, 0xD8};
  const std::vector<uint8_t> segment = exif_segment(info);
  out.reserve(2 + segment.size() + jpeg.size() - rest);
  out.insert(out.end(), segment.begin(), segment.end());
  out.insert(out.end(), jpeg.begin() + std::ptrdiff_t(rest), jpeg.end());
  return out;
}

}  // namespace aa::bridge::camera
