// Families of libandroid that need no service of the system, at android-17.0.0_r1:
// - ADisplayLuts, ADisplayLutsEntry (native/android/display_luts.cpp): the look-up tables an application gives to
//   ASurfaceTransaction_setLuts;
// - ANativeService (native/android/native_service.cpp): the callbacks of a service without Java code;
// - AObbScanner, AObbInfo (native/android/obb.cpp over libs/androidfw/ObbFile.cpp);
// - ANpuManager, ANpuBuffer (packages/modules/NpuManager/ndk), on a device without the "npu" service.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "framework-bridge/native_symbols.h"

namespace aa::bridge {

namespace {

void set_errno(int linux_error) { *shim_function<int* AA_SYSV()>("__errno")() = linux_error; }
int linux_errno() { return *shim_function<int* AA_SYSV()>("__errno")(); }
std::string error_text() { return shim_function<const char* AA_SYSV(int)>("strerror")(linux_errno()); }
void close_descriptor(int fd) { shim_function<int AA_SYSV(int)>("close")(fd); }

template <typename... A>
std::string text(const char* format, A... values) {
  char line[512];
  std::snprintf(line, sizeof line, format, values...);
  return line;
}

// --- ADisplayLuts ---------------------------------------------------------------------------------

constexpr const char* kNoTag = nullptr;  // display_luts.cpp defines none
constexpr int32_t kOneDimension = 1, kThreeDimensions = 3;

// Shared by the caller that made it and the ADisplayLuts it was given to (RefBase).
struct LutsEntryData {
  std::vector<float> buffer;
  int32_t dimension, size, key;
};
struct LutsEntry {
  std::shared_ptr<const LutsEntryData> data;
};
struct Luts {
  std::vector<std::shared_ptr<const LutsEntryData>> entries;
};

void check_not_null(const void* p, const char* name) {
  if (!p) native_fatal(kNoTag, std::string("nullptr passed as ") + name + " argument");
}

LutsEntry* AA_SYSV luts_entry_create(const float* buffer, int32_t length, int32_t dimension, int32_t key) {
  check_not_null(buffer, "buffer");
  if (length >= 100000) native_fatal(kNoTag, "the lut raw buffer length is too big to handle");
  if (dimension != kOneDimension && dimension != kThreeDimensions) native_fatal(kNoTag, "the lut dimension is be either 1 or 3");
  int32_t size = length;
  if (dimension == kThreeDimensions) {
    if (length % 3 != 0) native_fatal(kNoTag, "the 3d lut raw buffer is not divisible by 3");
    const float side = std::cbrt(float(length / 3));
    if (side != float(int(side))) native_fatal(kNoTag, "the 3d lut buffer length is incorrect");
    size = int(side);
  }
  if (size < 2) native_fatal(kNoTag, "the lut size for each dimension is too small");
  return new LutsEntry{std::make_shared<const LutsEntryData>(LutsEntryData{{buffer, buffer + length}, dimension, size, key})};
}
void AA_SYSV luts_entry_destroy(LutsEntry* e) { delete e; }
const LutsEntryData& entry_of(const LutsEntry* e) {
  check_not_null(e, "entry");
  return *e->data;
}
int32_t AA_SYSV luts_entry_dimension(const LutsEntry* e) { return entry_of(e).dimension; }
int32_t AA_SYSV luts_entry_size(const LutsEntry* e) { return entry_of(e).size; }
int32_t AA_SYSV luts_entry_key(const LutsEntry* e) { return entry_of(e).key; }
const float* AA_SYSV luts_entry_buffer(const LutsEntry* e) { return entry_of(e).buffer.data(); }

Luts* AA_SYSV luts_create() { return new Luts; }
void AA_SYSV luts_destroy(Luts* l) { delete l; }
void AA_SYSV luts_set_entries(Luts* l, LutsEntry** entries, int32_t count) {
  check_not_null(l, "luts");
  l->entries.clear();
  if (!entries || count == 0) return;
  if (count > 2) native_fatal(kNoTag, "The number of entries should be not over 2!");
  // Both must be wrong, as there.
  if (count == 2 && entry_of(entries[0]).dimension != kOneDimension && entry_of(entries[1]).dimension != kThreeDimensions) {
    native_fatal(kNoTag, "The entries should be 1D and 3D in order!");
  }
  for (int32_t i = 0; i < count; ++i) l->entries.push_back(entries[i]->data);
}

// --- ANativeService --------------------------------------------------------------------------------

// The system makes one for each service whose code is native, and gives it to the library's ANativeService_onCreate.
// The runtime starts no such service: a library that has one loads, and is given none.
struct NativeService {
  std::array<void*, 5> callbacks{};  // onBind, onUnbind, onRebind, onDestroy, onTrimMemory
};
template <size_t Which>
void AA_SYSV service_callback(NativeService* service, void* callback) {
  service->callbacks[Which] = callback;
}

// --- AObbScanner ----------------------------------------------------------------------------------

constexpr const char* kObbTag = "ObbFile";

uint32_t little32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

int64_t seek(int fd, int64_t offset, int whence) { return shim_function<int64_t AA_SYSV(int, int64_t, int)>("lseek64")(fd, offset, whence); }
bool read_all(int fd, uint8_t* out, size_t size) {
  int64_t n;
  do {
    n = shim_function<int64_t AA_SYSV(int, void*, size_t)>("read")(fd, out, size);
  } while (n == -1 && linux_errno() == 4 /* EINTR */);
  return n == int64_t(size);
}

// ObbFile::parseObbFile: the footer ends with its size and the signature; before them, the version of the footer, those
// of the package and its flags, the salt, then the package's name after its length.
std::optional<ObbFile> parse_obb(int fd) {
  constexpr int64_t kTagSize = 8, kMinSize = 33, kMaxBuffer = 32768;
  constexpr uint32_t kSignature = 0x01059983;
  constexpr size_t kNameLength = 20, kName = 24;
  const auto warn = [](const std::string& why) {
    native_log(kLogWarn, kObbTag, why);
    return std::nullopt;
  };
  const int64_t length = seek(fd, 0, 2 /* SEEK_END */);
  if (length < 0) return warn("error seeking in ObbFile: " + error_text());
  if (length < kMinSize) return warn(text("file is only %lld (less than %d minimum)", static_cast<long long>(length), int(kMinSize)));
  uint8_t tag[kTagSize];
  seek(fd, length - kTagSize, 0);
  if (!read_all(fd, tag, sizeof tag)) return warn("couldn't read footer signature: " + error_text());
  if (little32(tag + 4) != kSignature) {
    return warn(text("footer didn't match magic string (expected 0x%08x; got 0x%08x)", kSignature, little32(tag + 4)));
  }
  const int64_t footer = little32(tag);
  if (footer > length - kTagSize || footer > kMaxBuffer) {
    return warn(text("claimed footer size is too large (0x%08llx; file size is 0x%08lld)", static_cast<long long>(footer),
                     static_cast<long long>(length)));
  }
  if (footer < kMinSize - kTagSize) {
    return warn(text("claimed footer size is too small (0x%llx; minimum size is 0x%x)", static_cast<long long>(footer),
                     unsigned(kMinSize - kTagSize)));
  }
  const int64_t start = length - footer - kTagSize;
  if (seek(fd, start, 0) != start) return warn(text("seek %lld failed: ", static_cast<long long>(start)) + error_text());
  std::vector<uint8_t> scan(size_t(footer), 0);
  if (!read_all(fd, scan.data(), scan.size())) {
    native_log(kLogInfo, kObbTag, "couldn't read ObbFile footer: " + error_text());
    return std::nullopt;
  }
  if (little32(scan.data()) != 1) return warn(text("Unsupported ObbFile version %d", int(little32(scan.data()))));
  const size_t name = little32(scan.data() + kNameLength), possible = scan.size() - kName;
  if (name == 0 || name > possible) return warn(text("bad ObbFile package name length (0x%04zx; 0x%04zx possible)", name, possible));
  ObbFile obb;
  obb.version = int32_t(little32(scan.data() + 4));
  obb.flags = int32_t(little32(scan.data() + 8));
  obb.package.assign(reinterpret_cast<const char*>(scan.data()) + kName, name);
  return obb;
}

ObbFile* AA_SYSV obb_scan(const char* filename) {
  std::optional<ObbFile> obb = read_obb(filename);
  return obb ? new ObbFile(std::move(*obb)) : nullptr;
}
void AA_SYSV obb_delete(ObbFile* obb) { delete obb; }
const char* AA_SYSV obb_package(const ObbFile* obb) { return obb->package.c_str(); }
int32_t AA_SYSV obb_version(const ObbFile* obb) { return obb->version; }
int32_t AA_SYSV obb_flags(const ObbFile* obb) { return obb->flags; }

// --- ANpuManager ----------------------------------------------------------------------------------

// No service "npu" is registered: NpuManagerDelegate::get_instance gives ENOSYS (npu_manager_delegate.rs), which every
// function that would talk to it reports. The requests themselves are the caller's own data (alloc_request.rs).
constexpr const char* kNpuTag = "npumanager";
constexpr int kNoNpu = 38;  // ENOSYS

struct Cookie {
  void* value = nullptr;
  void(AA_SYSV* deleter)(void*) = nullptr;
  Cookie() = default;
  Cookie(const Cookie&) = delete;
  Cookie& operator=(const Cookie&) = delete;
  ~Cookie() {
    if (deleter) deleter(value);
  }
};
using AllocCallback = void(AA_SYSV*)(void* cookie, int error, void* buffer);
struct AllocRequest {
  std::unique_ptr<Cookie> cookie = std::make_unique<Cookie>();
  AllocCallback on_alloc = nullptr;
  int fd = -1;  // of the file to load, owned
  AllocRequest() = default;
  AllocRequest(const AllocRequest&) = delete;
  AllocRequest& operator=(const AllocRequest&) = delete;
  ~AllocRequest() { set_file(-1); }
  void set_file(int file) {
    if (fd >= 0) close_descriptor(fd);
    fd = file;
  }
};

AllocRequest* AA_SYSV npu_request_create() { return new AllocRequest; }
void AA_SYSV npu_request_free(AllocRequest* r) { delete r; }
void AA_SYSV npu_request_cookie(AllocRequest* r, void* value, void(AA_SYSV* deleter)(void*)) {
  auto cookie = std::make_unique<Cookie>();
  cookie->value = value, cookie->deleter = deleter;
  r->cookie = std::move(cookie);
}
// The device, the type, the priority and the protection: what the service would read of the request.
void AA_SYSV npu_request_value(AllocRequest*, int32_t) {}
void AA_SYSV npu_request_size(AllocRequest*, int64_t) {}
void AA_SYSV npu_request_file(AllocRequest* r, int fd, int64_t, int64_t, int64_t) { r->set_file(fd); }
void AA_SYSV npu_request_on_alloc(AllocRequest* r, AllocCallback callback) {
  if (!callback) native_fatal(kNpuTag, "onAlloc is null");
  r->on_alloc = callback;
}
void AA_SYSV npu_request_on_preempt(AllocRequest*, void(AA_SYSV*)(void*)) {}  // nothing is ever allocated to preempt

int no_npu() {
  set_errno(kNoNpu);
  return -1;
}
int AA_SYSV npu_supported(AllocRequest* const*, size_t, bool*) { return no_npu(); }
void AA_SYSV npu_alloc(AllocRequest* const* requests, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (!requests[i]->on_alloc) native_fatal(kNpuTag, "onAlloc must be set before calling ANpuManager_allocAsync()");
    requests[i]->on_alloc(requests[i]->cookie->value, kNoNpu, nullptr);
  }
}
// The buffers: no allocation succeeds, so that no caller has one.
int AA_SYSV npu_buffer_free(void* const*, size_t) { return no_npu(); }
void* AA_SYSV npu_buffer_map(void*, void*, size_t, int, int, int64_t) {
  no_npu();
  return reinterpret_cast<void*>(intptr_t(-1));  // MAP_FAILED
}
int AA_SYSV npu_buffer_unmap(void*, void* address, size_t length) {
  return shim_function<int AA_SYSV(void*, size_t)>("munmap")(address, length);
}
int AA_SYSV npu_buffer_priority(void*, int32_t) { return no_npu(); }
void AA_SYSV npu_buffer_load(void* buffer, int fd, int64_t, int64_t, int64_t, AllocCallback on_load) {
  if (fd >= 0) close_descriptor(fd);  // it is ours
  if (!on_load) native_fatal(kNpuTag, "onLoad is null");
  on_load(nullptr, kNoNpu, buffer);
}

}  // namespace

std::optional<ObbFile> read_obb(const char* path) {
  const int fd = shim_function<int AA_SYSV(const char*, int, ...)>("open")(path, 0 /* O_RDONLY */);
  if (fd < 0) {
    native_log(kLogWarn, kObbTag, text("couldn't open file %s: ", path ? path : "(null)") + error_text());
    return std::nullopt;
  }
  std::optional<ObbFile> obb = parse_obb(fd);
  close_descriptor(fd);
  if (!obb) native_log(kLogWarn, kObbTag, text("failed to read from %s (fd=%d)", path, fd));
  return obb;
}

void* family_symbol(std::string_view name) {
  static const auto* all = new NativeSymbols{
      {"ADisplayLutsEntry_createEntry", native_address(&luts_entry_create)},
      {"ADisplayLutsEntry_destroy", native_address(&luts_entry_destroy)},
      {"ADisplayLutsEntry_getDimension", native_address(&luts_entry_dimension)},
      {"ADisplayLutsEntry_getSize", native_address(&luts_entry_size)},
      {"ADisplayLutsEntry_getSamplingKey", native_address(&luts_entry_key)},
      {"ADisplayLutsEntry_getBuffer", native_address(&luts_entry_buffer)},
      {"ADisplayLuts_create", native_address(&luts_create)},
      {"ADisplayLuts_setEntries", native_address(&luts_set_entries)},
      {"ADisplayLuts_destroy", native_address(&luts_destroy)},
      {"ANativeService_setOnBindCallback", native_address(&service_callback<0>)},
      {"ANativeService_setOnUnbindCallback", native_address(&service_callback<1>)},
      {"ANativeService_setOnRebindCallback", native_address(&service_callback<2>)},
      {"ANativeService_setOnDestroyCallback", native_address(&service_callback<3>)},
      {"ANativeService_setOnTrimMemoryCallback", native_address(&service_callback<4>)},
      {"AObbScanner_getObbInfo", native_address(&obb_scan)},
      {"AObbInfo_delete", native_address(&obb_delete)},
      {"AObbInfo_getPackageName", native_address(&obb_package)},
      {"AObbInfo_getVersion", native_address(&obb_version)},
      {"AObbInfo_getFlags", native_address(&obb_flags)},
      {"ANpuManager_AllocRequest_create", native_address(&npu_request_create)},
      {"ANpuManager_AllocRequest_free", native_address(&npu_request_free)},
      {"ANpuManager_AllocRequest_setCookie", native_address(&npu_request_cookie)},
      {"ANpuManager_AllocRequest_setDeviceNumber", native_address(&npu_request_value)},
      {"ANpuManager_AllocRequest_setBufferType", native_address(&npu_request_value)},
      {"ANpuManager_AllocRequest_setBufferPriority", native_address(&npu_request_value)},
      {"ANpuManager_AllocRequest_setProtectionFlags", native_address(&npu_request_value)},
      {"ANpuManager_AllocRequest_setSize", native_address(&npu_request_size)},
      {"ANpuManager_AllocRequest_setFileSegmentToLoad", native_address(&npu_request_file)},
      {"ANpuManager_AllocRequest_setOnAlloc", native_address(&npu_request_on_alloc)},
      {"ANpuManager_AllocRequest_setOnPreempt", native_address(&npu_request_on_preempt)},
      {"ANpuManager_isSupported", native_address(&npu_supported)},
      {"ANpuManager_allocAsync", native_address(&npu_alloc)},
      {"ANpuBuffer_free", native_address(&npu_buffer_free)},
      {"ANpuBuffer_map", native_address(&npu_buffer_map)},
      {"ANpuBuffer_unmap", native_address(&npu_buffer_unmap)},
      {"ANpuBuffer_setPriority", native_address(&npu_buffer_priority)},
      {"ANpuBuffer_loadAsync", native_address(&npu_buffer_load)},
  };
  return native_symbol(*all, name);
}

}  // namespace aa::bridge
