// The metadata and the requests of libcamera2ndk: see camera2ndk.h. After NdkCameraMetadata.cpp, NdkCaptureRequest.cpp and
// impl/ACameraMetadata.cpp.
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>

#include "common/log.h"
#include "dex-engine/jni.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/camera2ndk.h"
#include "framework-bridge/native_symbols.h"

namespace aa::bridge::ndk_camera {

namespace {

constexpr const char* kTag = "ACameraMetadata";
constexpr uint32_t kVendorSection = 0x8000;
constexpr int32_t kBlob = 0x21, kJpeg = 0x100;  // HAL_PIXEL_FORMAT_BLOB, AIMAGE_FORMAT_JPEG

template <typename T>
std::vector<T> values_of(const CameraMetadata::Entry& e) {
  std::vector<T> v(e.bytes.size() / sizeof(T));
  if (!v.empty()) std::memcpy(v.data(), e.bytes.data(), v.size() * sizeof(T));
  return v;
}
template <typename T>
void put(CameraMetadata::Entry& e, const std::vector<T>& v) {
  e.bytes.resize(v.size() * sizeof(T));
  if (!v.empty()) std::memcpy(e.bytes.data(), v.data(), e.bytes.size());
}

CameraMetadata::Entry* find(CameraMetadata& m, const char* name, uint8_t type) {
  const auto it = m.entries.find(camera_tag_of(name).value_or(~0u));
  return it != m.entries.end() && it->second.type == type ? &it->second : nullptr;
}

// filterUnsupportedFeatures, filterStreamConfigurations and filterDurations: no reprocessing, no input, and the formats
// of AImageReader. This device has neither depth nor HEIC.
void filter(CameraMetadata& m) {
  if (auto* e = find(m, "android.request.availableCapabilities", 0)) {
    std::vector<uint8_t> kept;
    for (uint8_t c : e->bytes) {
      if (c != 4 && c != 7 && c != 9) kept.push_back(c);  // PRIVATE_, YUV_REPROCESSING, CONSTRAINED_HIGH_SPEED_VIDEO
    }
    e->bytes = std::move(kept);
  }
  if (auto* e = find(m, "android.scaler.availableStreamConfigurations", 1)) {
    const auto all = values_of<int32_t>(*e);
    std::vector<int32_t> kept;
    for (size_t i = 0; i + 4 <= all.size(); i += 4) {
      if (all[i + 3] == 1) continue;
      kept.insert(kept.end(), {all[i] == kBlob ? kJpeg : all[i], all[i + 1], all[i + 2], all[i + 3]});
    }
    if (!kept.empty()) put(*e, kept);
  }
  for (const char* name : {"android.scaler.availableMinFrameDurations", "android.scaler.availableStallDurations"}) {
    auto* e = find(m, name, 3);
    if (!e) continue;
    const auto all = values_of<int64_t>(*e);
    std::vector<int64_t> more;
    for (size_t i = 0; i + 4 <= all.size(); i += 4) {
      // The first one is left for applications that knew it so.
      more.insert(more.end(), {all[i], all[i + 1], all[i + 2], all[i + 3]});
      if (all[i] == kBlob) more.insert(more.end(), {int64_t(kJpeg), all[i + 1], all[i + 2], all[i + 3]});
    }
    put(*e, more);
  }
}

}  // namespace

int32_t invalid(const char* function) {
  log::error("NdkCamera", std::string(function) + ": invalid argument!");
  return kInvalidParameter;
}

Metadata::Metadata(CameraMetadata d, Kind k) : kind(k), data_(std::move(d)) {
  if (kind == Kind::kCharacteristics) filter(data_);
}

Metadata::Metadata(const Metadata& other) : kind(other.kind), data_(other.copy()) {}

CameraMetadata Metadata::copy() const {
  std::lock_guard<std::mutex> guard(lock_);
  return data_;
}

int32_t Metadata::get(uint32_t tag, ConstEntry* entry) const {
  std::lock_guard<std::mutex> guard(lock_);
  const auto it = data_.entries.find(tag);
  if (it == data_.entries.end() || it->second.bytes.empty()) return kNotFound;
  *entry = {tag, it->second.type, it->second.count(), it->second.bytes.data()};
  return kOk;
}

int32_t Metadata::set(uint32_t tag, uint8_t type, uint32_t count, const void* values) {
  if (kind != Kind::kRequest) {
    log::error(kTag, "Error: Write to metadata is only allowed for capture request!");
    return kInvalidParameter;
  }
  if ((tag >> 16) < kVendorSection && camera_tag_use(tag) != CameraTagUse::kRequest) {
    log::error(kTag, "Error: tag " + std::to_string(int32_t(tag)) + " is not writable!");
    return kInvalidParameter;
  }
  std::lock_guard<std::mutex> guard(lock_);
  if (count == 0 && !values) {
    data_.entries.erase(tag);
  } else {
    // CameraMetadata::checkType; no more than a packed buffer may hold.
    if (camera_tag_type(tag) != int32_t(type) || uint64_t(count) * kCameraTypeSize[type] > (16u << 20)) return kInvalidParameter;
    const auto* from = static_cast<const uint8_t*>(values);
    data_.entries[tag] = {type, count ? std::vector<uint8_t>(from, from + size_t(count) * kCameraTypeSize[type]) : std::vector<uint8_t>()};
  }
  tags_.clear();
  return kOk;
}

void Metadata::tags(int32_t* count, const uint32_t** out) const {
  std::lock_guard<std::mutex> guard(lock_);
  if (tags_.empty()) {
    for (const auto& [tag, e] : data_.entries) {
      if (camera_tag_use(tag) != CameraTagUse::kHidden) tags_.push_back(tag);
    }
  }
  *count = int32_t(tags_.size());
  *out = tags_.data();
}

namespace {

// --- NdkCameraMetadata.cpp ---

int32_t AA_SYSV m_get(const Metadata* m, uint32_t tag, ConstEntry* entry) {
  return m && entry ? m->get(tag, entry) : invalid("ACameraMetadata_getConstEntry");
}
int32_t AA_SYSV m_tags(const Metadata* m, int32_t* count, const uint32_t** tags) {
  if (!m || !count || !tags) return invalid("ACameraMetadata_getAllTags");
  m->tags(count, tags);
  return kOk;
}
int32_t AA_SYSV m_tag_of(const Metadata* m, const char* name, uint32_t* tag) {
  if (!m || !name || !tag) return invalid("ACameraMetadata_getTagFromName");
  const auto found = camera_tag_of(name);
  if (!found) return kNotFound;
  *tag = *found;
  return kOk;
}
Metadata* AA_SYSV m_copy(const Metadata* m) {
  if (m) return new Metadata(*m);
  invalid("ACameraMetadata_copy");
  return nullptr;
}
void AA_SYSV m_free(Metadata* m) { delete m; }
bool AA_SYSV m_is_logical(const Metadata* m, size_t* count, const char* const** ids) {
  if (!m || !count || !ids) invalid("ACameraMetadata_isLogicalMultiCamera");
  return false;
}

// Android shares the data with the Java object, which nothing but the filter for the NDK changes: a copy keeps it whole.
Metadata* AA_SYSV m_from_java(JNIEnv* env, jobject object) {
  if (!env || !object) return nullptr;
  const JNINativeInterface* f = env->functions;
  const auto is = [&](const char* name) {
    jclass c = f->FindClass(env, name);
    const bool yes = c && f->IsInstanceOf(env, object, c);
    if (c) f->DeleteLocalRef(env, c);
    return yes;
  };
  const bool characteristics = is("android/hardware/camera2/CameraCharacteristics");
  if (!characteristics && !is("android/hardware/camera2/CaptureResult")) return nullptr;
  jclass c = f->FindClass(env, "android/hardware/camera2/CameraMetadata");
  jmethodID get = c ? f->GetMethodID(env, c, "getNativeMetadataPtr", "()J") : nullptr;
  if (c) f->DeleteLocalRef(env, c);
  if (!get) return nullptr;
  const int64_t ptr = f->CallLongMethodA(env, object, get, nullptr);
  if (f->ExceptionCheck(env)) return nullptr;
  CameraMetadata copy;
  bool found = false;
  with_native_runtime([&](rt::Runtime&) {
    if (const CameraMetadata* data = java_camera_metadata(ptr)) copy = *data, found = true;
  });
  return found ? new Metadata(std::move(copy), characteristics ? Metadata::Kind::kCharacteristics : Metadata::Kind::kResult) : nullptr;
}

// --- NdkCaptureRequest.cpp ---

struct Target {  // ACameraOutputTarget
  void* window;
};

int32_t AA_SYSV t_create(void* window, Target** out) {
  if (!window || !out) return invalid("ACameraOutputTarget_create");
  *out = new Target{window};
  return kOk;
}
void AA_SYSV t_free(Target* t) { delete t; }

int32_t AA_SYSV r_add_target(Request* r, const Target* t) {
  if (!r || !t) return invalid("ACaptureRequest_addTarget");
  r->targets.insert(t->window);
  return kOk;
}
int32_t AA_SYSV r_remove_target(Request* r, const Target* t) {
  if (!r || !t) return invalid("ACaptureRequest_removeTarget");
  r->targets.erase(t->window);
  return kOk;
}
int32_t AA_SYSV r_get(const Request* r, uint32_t tag, ConstEntry* entry) {
  return r && entry ? r->settings.get(tag, entry) : invalid("ACaptureRequest_getConstEntry");
}
// Failed to find metadata for physical camera id: whatever it is.
int32_t AA_SYSV r_get_physical(const Request*, const char*, uint32_t, ConstEntry*) {
  return invalid("ACaptureRequest_getConstEntry_physicalCamera");
}
int32_t AA_SYSV r_set_physical(Request*, const char*, uint32_t, uint32_t, const void*) {
  return invalid("ACaptureRequest_setEntry_physicalCamera");
}
int32_t AA_SYSV r_tags(const Request* r, int32_t* count, const uint32_t** tags) {
  if (!r || !count || !tags) return invalid("ACaptureRequest_getAllTags");
  r->settings.tags(count, tags);
  return kOk;
}
template <uint8_t kType>
int32_t AA_SYSV r_set(Request* r, uint32_t tag, uint32_t count, const void* values) {
  if (!r || (count > 0 && !values)) return invalid("ACaptureRequest_setEntry");
  return r->settings.set(tag, kType, count, values);
}
void AA_SYSV r_free(Request* r) { delete r; }
Request* AA_SYSV r_copy(const Request* r) {
  if (r) return new Request(*r);
  invalid("ACaptureRequest_copy");
  return nullptr;
}
int32_t AA_SYSV r_set_context(Request* r, void* context) {
  if (!r) return invalid("ACaptureRequest_setUserContext");
  r->context = context;
  return kOk;
}
int32_t AA_SYSV r_context(const Request* r, void** context) {
  if (!r || !context) return invalid("ACaptureRequest_getUserContext");
  *context = r->context;
  return kOk;
}

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

}  // namespace

void* metadata_symbol(std::string_view name) {
  static const auto* all = new std::unordered_map<std::string_view, void*>{
      {"ACameraMetadata_getConstEntry", addr(&m_get)},
      {"ACameraMetadata_getAllTags", addr(&m_tags)},
      {"ACameraMetadata_getTagFromName", addr(&m_tag_of)},
      {"ACameraMetadata_copy", addr(&m_copy)},
      {"ACameraMetadata_free", addr(&m_free)},
      {"ACameraMetadata_isLogicalMultiCamera", addr(&m_is_logical)},
      {"ACameraMetadata_fromCameraMetadata", addr(&m_from_java)},
      {"ACameraOutputTarget_create", addr(&t_create)},
      {"ACameraOutputTarget_free", addr(&t_free)},
      {"ACaptureRequest_addTarget", addr(&r_add_target)},
      {"ACaptureRequest_removeTarget", addr(&r_remove_target)},
      {"ACaptureRequest_getConstEntry", addr(&r_get)},
      {"ACaptureRequest_getConstEntry_physicalCamera", addr(&r_get_physical)},
      {"ACaptureRequest_getAllTags", addr(&r_tags)},
      {"ACaptureRequest_setEntry_u8", addr(&r_set<0>)},
      {"ACaptureRequest_setEntry_i32", addr(&r_set<1>)},
      {"ACaptureRequest_setEntry_float", addr(&r_set<2>)},
      {"ACaptureRequest_setEntry_i64", addr(&r_set<3>)},
      {"ACaptureRequest_setEntry_double", addr(&r_set<4>)},
      {"ACaptureRequest_setEntry_rational", addr(&r_set<5>)},
      {"ACaptureRequest_setEntry_physicalCamera_u8", addr(&r_set_physical)},
      {"ACaptureRequest_setEntry_physicalCamera_i32", addr(&r_set_physical)},
      {"ACaptureRequest_setEntry_physicalCamera_float", addr(&r_set_physical)},
      {"ACaptureRequest_setEntry_physicalCamera_i64", addr(&r_set_physical)},
      {"ACaptureRequest_setEntry_physicalCamera_double", addr(&r_set_physical)},
      {"ACaptureRequest_setEntry_physicalCamera_rational", addr(&r_set_physical)},
      {"ACaptureRequest_free", addr(&r_free)},
      {"ACaptureRequest_copy", addr(&r_copy)},
      {"ACaptureRequest_setUserContext", addr(&r_set_context)},
      {"ACaptureRequest_getUserContext", addr(&r_context)},
  };
  const auto it = all->find(name);
  return it == all->end() ? nullptr : it->second;
}

}  // namespace aa::bridge::ndk_camera
