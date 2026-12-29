// See camera_metadata.h.
#include "framework-bridge/camera_metadata.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#include "common/log.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::NativeArgs;
using rt::Runtime;

struct Tag {
  uint32_t tag;
  const char* name;
  int32_t type;
  int32_t use;  // CameraTagUse
};
constexpr Tag kTags[] = {
#include "framework-bridge/camera_tags_generated.inc"
};

const Tag* find_tag(uint32_t tag) {
  static const bool sorted = std::is_sorted(std::begin(kTags), std::end(kTags), [](const Tag& a, const Tag& b) { return a.tag < b.tag; });
  if (!sorted) return nullptr;
  const Tag* t = std::lower_bound(std::begin(kTags), std::end(kTags), tag, [](const Tag& a, uint32_t b) { return a.tag < b; });
  return t != std::end(kTags) && t->tag == tag ? t : nullptr;
}

// struct camera_metadata and camera_metadata_buffer_entry.
struct Header {
  uint32_t size, version, flags, entry_count, entry_capacity, entries_start, data_count, data_capacity, data_start, padding;
  uint64_t vendor;
};
static_assert(sizeof(Header) == 48);
struct PackedEntry {
  uint32_t tag, count;
  uint8_t value[4];  // the values, or their offset in the data when they are larger
  uint8_t type, reserved[3];
};
static_assert(sizeof(PackedEntry) == 16);
constexpr uint32_t kVersion = 1, kSorted = 1, kVendorSection = 0x8000;

size_t aligned(size_t v) { return (v + 7) & ~size_t(7); }

}  // namespace

int32_t camera_tag_type(uint32_t tag) {
  const Tag* t = find_tag(tag);
  return t ? t->type : -1;
}

CameraTagUse camera_tag_use(uint32_t tag) {
  const Tag* t = find_tag(tag);
  return t ? CameraTagUse(t->use) : CameraTagUse::kRead;
}

const char* camera_tag_name(uint32_t tag) {
  const Tag* t = find_tag(tag);
  return t ? t->name : nullptr;
}

std::optional<uint32_t> camera_tag_of(std::string_view name) {
  static const auto* names = [] {
    auto* m = new std::unordered_map<std::string_view, uint32_t>();
    for (const Tag& t : kTags) m->emplace(t.name, t.tag);
    return m;
  }();
  const auto it = names->find(name);
  return it == names->end() ? std::nullopt : std::optional(it->second);
}

std::optional<CameraMetadata> CameraMetadata::parse(const uint8_t* data, size_t size) {
  Header h;
  if (!data || size < sizeof h) return std::nullopt;
  std::memcpy(&h, data, sizeof h);
  if (h.size > size || h.entry_count > h.entry_capacity || h.data_count > h.data_capacity) return std::nullopt;
  // In 64 bits, where AOSP looks for what overflows 32.
  const uint64_t entries_end = uint64_t(h.entries_start) + uint64_t(h.entry_capacity) * sizeof(PackedEntry);
  const uint64_t data_end = uint64_t(h.data_start) + h.data_capacity;
  if (h.entries_start < sizeof h || h.entries_start % 4 != 0 || h.data_start % 8 != 0) return std::nullopt;
  if (entries_end > h.data_start || data_end > h.size) return std::nullopt;
  CameraMetadata out;
  out.vendor = h.vendor;
  uint64_t taken = 0;
  for (uint32_t i = 0; i < h.entry_count; ++i) {
    PackedEntry e;
    std::memcpy(&e, data + h.entries_start + size_t(i) * sizeof e, sizeof e);
    if (e.type >= kCameraTypes) return std::nullopt;
    if ((e.tag >> 16) < kVendorSection && camera_tag_type(e.tag) != int32_t(e.type)) return std::nullopt;
    const uint64_t bytes = uint64_t(e.count) * kCameraTypeSize[e.type];
    uint32_t offset;
    std::memcpy(&offset, e.value, 4);
    const uint8_t* from = e.value;
    if (bytes > 4) {
      const uint64_t room = (bytes + 7) & ~uint64_t(7);
      if (offset % 8 != 0 || offset + room > h.data_capacity) return std::nullopt;
      // Nor may entries share their data, which AOSP does not look at: copied here, it would grow without limit.
      if ((taken += room) > h.data_capacity) return std::nullopt;
      from = data + h.data_start + offset;
    } else if (e.count == 0 && offset != 0) {
      return std::nullopt;
    }
    out.entries.try_emplace(e.tag, Entry{e.type, std::vector<uint8_t>(from, from + size_t(bytes))});
  }
  return out;
}

size_t CameraMetadata::packed_size() const {
  size_t data = 0;
  for (const auto& [tag, e] : entries) data += e.bytes.size() > 4 ? aligned(e.bytes.size()) : 0;
  return sizeof(Header) + entries.size() * sizeof(PackedEntry) + data;
}

std::vector<uint8_t> CameraMetadata::pack() const {
  std::vector<uint8_t> out(packed_size());
  Header h{};
  h.size = uint32_t(out.size());
  h.version = kVersion;
  h.flags = kSorted;
  h.entry_count = h.entry_capacity = uint32_t(entries.size());
  h.entries_start = sizeof(Header);
  h.data_start = uint32_t(sizeof(Header) + entries.size() * sizeof(PackedEntry));
  h.data_count = h.data_capacity = h.size - h.data_start;
  h.vendor = vendor;
  std::memcpy(out.data(), &h, sizeof h);
  size_t at = sizeof(Header);
  uint32_t offset = 0;
  for (const auto& [tag, e] : entries) {
    PackedEntry p{};
    p.tag = tag, p.count = e.count(), p.type = e.type;
    if (e.bytes.size() > 4) {
      std::memcpy(p.value, &offset, 4);
      std::memcpy(out.data() + h.data_start + offset, e.bytes.data(), e.bytes.size());
      offset += uint32_t(aligned(e.bytes.size()));
    } else if (!e.bytes.empty()) {
      std::memcpy(p.value, e.bytes.data(), e.bytes.size());
    }
    std::memcpy(out.data() + at, &p, sizeof p);
    at += sizeof p;
  }
  return out;
}

// --- android.hardware.camera2.impl.CameraMetadataNative (android_hardware_camera2_CameraMetadata.cpp) ----------

namespace {

constexpr int32_t kBadValue = -22, kNotEnoughData = -61;
constexpr uint32_t kAlignment = 8, kBlobInPlace = 0;
// A Parcel holds no more; the largest of Android's are a few hundred kilobytes.
constexpr int32_t kLargest = 16 << 20;

// The shared pointer behind mMetadataPtr, that nativeSwap exchanges. With the runtime's lock, as all of this.
struct Holder {
  std::shared_ptr<CameraMetadata> metadata = std::make_shared<CameraMetadata>();
};
HandleTable<Holder>& holders() {
  static auto* t = new HandleTable<Holder>(0x1157);  // never destroyed
  return *t;
}

CameraMetadata& metadata_of(Runtime& rt, int64_t ptr) {
  const auto h = holders().get(ptr);
  if (!h) rt.throw_new("Ljava/lang/IllegalStateException;", "Metadata object was already closed");
  return *h->metadata;  // the table keeps it: nothing closes it while the runtime's lock is ours
}

int32_t type_of(Runtime& rt, uint32_t tag) {
  const int32_t type = camera_tag_type(tag);
  if (type < 0) {
    rt.throw_new("Ljava/lang/IllegalArgumentException;", "Tag (" + std::to_string(int32_t(tag)) + ") did not have a type");
  }
  return type;
}

uint64_t tag_from_key(Runtime& rt, Handle key) {
  if (!key) rt.throw_new("Ljava/lang/NullPointerException;");
  const std::string name = rt.string_utf8(key);
  const auto tag = camera_tag_of(name);
  if (!tag) rt.throw_new("Ljava/lang/IllegalArgumentException;", "Could not find tag for key '" + name + "')");
  return rt::ret_int(int32_t(*tag));
}

[[noreturn]] void parcel_error(Runtime& rt, const char* what, int32_t code) {
  rt.throw_new("Ljava/lang/IllegalStateException;", std::string("Failed to ") + what + " parcel (error code " + std::to_string(code) + ")");
}

// CameraMetadata::readFromParcel: the size with its alignment, the blob, where the metadata starts in it.
CameraMetadata read_parcel(Runtime& rt, Handle parcel) {
  bool ok = true;
  const int32_t size = parcel_read_i32(rt, parcel, &ok);
  if (!ok) parcel_error(rt, "read from", kNotEnoughData);
  if (size == 0) return {};
  if (size <= int32_t(kAlignment) || size > kLargest) parcel_error(rt, "read from", kBadValue);
  if (parcel_read_i32(rt, parcel, &ok) != int32_t(kBlobInPlace) || !ok) parcel_error(rt, "read from", kBadValue);
  std::vector<uint8_t> blob(size_t{uint32_t(size)});
  if (!parcel_read_raw(rt, parcel, blob.data(), uint32_t(size))) parcel_error(rt, "read from", kNotEnoughData);
  const uint32_t offset = uint32_t(parcel_read_i32(rt, parcel, &ok));
  if (!ok || offset >= kAlignment) parcel_error(rt, "read from", kBadValue);
  auto parsed = CameraMetadata::parse(blob.data() + offset, blob.size() - kAlignment);
  if (!parsed) parcel_error(rt, "read from", kBadValue);
  return std::move(*parsed);
}

void write_parcel(Runtime& rt, Handle parcel, const CameraMetadata& m) {
  if (m.entries.empty()) return parcel_write_i32(rt, parcel, 0);
  std::vector<uint8_t> packed = m.pack();
  packed.resize(packed.size() + kAlignment);
  if (packed.size() > size_t(kLargest)) parcel_error(rt, "write to", kBadValue);
  parcel_write_i32(rt, parcel, int32_t(packed.size()));
  parcel_write_i32(rt, parcel, int32_t(kBlobInPlace));
  parcel_write_raw(rt, parcel, packed.data(), uint32_t(packed.size()));
  parcel_write_i32(rt, parcel, 0);
}

}  // namespace

CameraMetadata* java_camera_metadata(int64_t ptr) {
  const auto h = holders().get(ptr);
  return h ? h->metadata.get() : nullptr;
}

void register_framework_camera_metadata(rt::NativeRegistry& r) {
  const char* c = "Landroid/hardware/camera2/impl/CameraMetadataNative;";
  const auto nothing = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  r.bind(c, "nativeSetupGlobalVendorTagDescriptor", "()I", nothing);
  r.bind(c, "nativeGetAllVendorKeys", "(JLjava/lang/Class;)Ljava/util/ArrayList;", nothing);
  r.bind(c, "nativeAllocate", "()J",
         [](Runtime&, NativeArgs&) -> uint64_t { return uint64_t(holders().add(std::make_shared<Holder>())); });
  r.bind(c, "nativeAllocateCopy", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto h = std::make_shared<Holder>();
    *h->metadata = metadata_of(rt, a.i64(0));
    return uint64_t(holders().add(std::move(h)));
  });
  r.bind(c, "nativeClose", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    holders().remove(a.i64(0));
    return 0;
  });
  r.bind(c, "nativeIsEmpty", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return metadata_of(rt, a.i64(0)).entries.empty() ? 1 : 0;
  });
  r.bind(c, "nativeGetEntryCount", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(int32_t(metadata_of(rt, a.i64(0)).entries.size()));
  });
  r.bind(c, "nativeGetBufferSize", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const CameraMetadata& m = metadata_of(rt, a.i64(0));
    return m.entries.empty() ? 0 : uint64_t(m.packed_size());
  });
  r.bind(c, "nativeSetVendorId", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    metadata_of(rt, a.i64(0)).vendor = uint64_t(a.i64(2));
    return 0;
  });
  r.bind(c, "nativeSwap", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    metadata_of(rt, a.i64(0)), metadata_of(rt, a.i64(2));
    std::swap(holders().get(a.i64(0))->metadata, holders().get(a.i64(2))->metadata);
    return 0;
  });
  // CameraMetadata::append: what the other has replaces what is there.
  r.bind(c, "nativeUpdate", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    CameraMetadata& to = metadata_of(rt, a.i64(0));
    const CameraMetadata from = metadata_of(rt, a.i64(2));
    for (const auto& [tag, e] : from.entries) to.entries[tag] = e;
    return 0;
  });
  r.bind(c, "nativeGetTagFromKey", "(Ljava/lang/String;J)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return tag_from_key(rt, a.h(0)); });
  r.bind(c, "nativeGetTagFromKeyLocal", "(JLjava/lang/String;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return tag_from_key(rt, a.h(2)); });
  r.bind(c, "nativeGetTypeFromTag", "(IJ)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return rt::ret_int(type_of(rt, uint32_t(a.i32(0)))); });
  r.bind(c, "nativeGetTypeFromTagLocal", "(JI)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return rt::ret_int(type_of(rt, uint32_t(a.i32(2)))); });
  r.bind(c, "nativeReadValues", "(IJ)[B", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const uint32_t tag = uint32_t(a.i32(0));
    const CameraMetadata& m = metadata_of(rt, a.i64(1));
    type_of(rt, tag);
    const auto it = m.entries.find(tag);
    if (it == m.entries.end()) return rt::ret_obj(rt::kNull);
    const std::vector<uint8_t> bytes = it->second.bytes;
    const Handle array = rt.new_array("[B", int32_t(bytes.size()));
    if (!bytes.empty()) std::memcpy(rt.array(array, "byte[]").data.data(), bytes.data(), bytes.size());
    return rt::ret_obj(array);
  });
  r.bind(c, "nativeWriteValues", "(I[BJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const uint32_t tag = uint32_t(a.i32(0));
    CameraMetadata& m = metadata_of(rt, a.i64(2));
    const int32_t type = type_of(rt, tag);
    if (!a.obj(1)) {
      m.entries.erase(tag);
      return 0;
    }
    const auto& data = rt.array(a.h(1), "byte[]");
    if (data.length % kCameraTypeSize[type] != 0) {
      rt.throw_new("Ljava/lang/IllegalArgumentException;", "Src byte array was poorly formed");
    }
    m.entries[tag] = {uint8_t(type), std::vector<uint8_t>(data.data.begin(), data.data.begin() + data.length)};
    return 0;
  });
  r.bind(c, "nativeReadFromParcel", "(Landroid/os/Parcel;J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    CameraMetadata& m = metadata_of(rt, a.i64(1));
    if (!a.obj(0)) rt.throw_new("Ljava/lang/NullPointerException;", "parcel");
    m = read_parcel(rt, a.h(0));
    return 0;
  });
  r.bind(c, "nativeWriteToParcel", "(Landroid/os/Parcel;J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const CameraMetadata& m = metadata_of(rt, a.i64(1));
    if (!a.obj(0)) rt.throw_new("Ljava/lang/NullPointerException;", "parcel");
    write_parcel(rt, a.h(0), m);
    return 0;
  });
  // The names, types and counts, without the values.
  r.bind(c, "nativeDump", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    for (const auto& [tag, e] : metadata_of(rt, a.i64(0)).entries) {
      const char* name = camera_tag_name(tag);
      log::debug("CameraMetadata", std::string(name ? name : "?") + " : type " + std::to_string(e.type) + ", " + std::to_string(e.count()));
    }
    return 0;
  });
}

}  // namespace aa::bridge
