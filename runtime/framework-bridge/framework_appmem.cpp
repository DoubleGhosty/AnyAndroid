// com.android.internal.os.ApplicationSharedMemory and the nonce block of
// android.app.PropertyInvalidatedCache (ADR-006).
//
// On a phone, system_server creates an ashmem region that every application
// maps read-only: flags, the animator scale, the network time and the nonces
// that invalidate binder caches. Here the region is a named Windows file
// mapping (Local\anyandroid-asm-<pid>-<n>) with a fixed layout, so that the
// processes of an application (ADR-011) share it as ashmem would be shared;
// its lock is an interlocked word of the region. The "file descriptor" is
// /dev/zero of the VFS, as an anonymous mapping's would be, and names the
// region: every mapping of it, or of a descriptor duplicated from it, shares
// its contents. A descriptor sent to another process travels as the
// mapping's name (process_ipc.cpp).
#include <windows.h>

#include "common/log.h"
#include "framework-bridge/internal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <cstdio>
#include <string>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "framework-bridge/handles.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;

constexpr int32_t kMaxFlags = 32;             // ApplicationSharedMemory.MAX_FLAGS
constexpr int32_t kMaxNonce = 64;             // nonces of the PropertyInvalidatedCache block
constexpr int32_t kMaxByte = 8192;            // their name block
constexpr size_t kMaxFeatureVersions = 1024;  // SystemFeaturesCache (191 entries in Android 17)

// The region, as every process maps it.
struct Block {
  volatile LONG spin;
  uint32_t magic;
  int32_t device_upgrading;  // PM_DEVICE_UPGRADING_UNSET: -1
  float animator_scale;
  int64_t network_time;  // INVALID_NETWORK_TIME: -1
  uint32_t bit_flags;
  int32_t feature_count;
  int32_t features[kMaxFeatureVersions];
  int64_t nonces[kMaxNonce];
  int32_t byte_hash;
  int8_t bytes[kMaxByte];
};
constexpr uint32_t kBlockMagic = 0x41534d31;  // "ASM1"

// A lock shared by the processes that map the region.
struct SpinLock {
  volatile LONG* word = nullptr;
  void lock() {
    while (InterlockedCompareExchange(word, 1, 0) != 0) SwitchToThread();
  }
  void unlock() { InterlockedExchange(word, 0); }
};

struct SharedState {
  std::string name;
  HANDLE file = nullptr;
  Block* b = nullptr;
  SpinLock lock;
  int64_t nonce_handle = 0;  // handle of this state in the nonce table, once asked for (this process)
  int32_t mapped = 0;        // live mappings in this process
  SharedState() = default;
  SharedState(const SharedState&) = delete;
  SharedState& operator=(const SharedState&) = delete;
  ~SharedState() {
    if (b) UnmapViewOfFile(b);
    if (file) CloseHandle(file);
  }
};

// Maps the region `name` (creating it when `create`); nullptr if that fails.
std::shared_ptr<SharedState> map_region(const std::string& name, bool create) {
  std::wstring wname(name.begin(), name.end());
  HANDLE file = create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(sizeof(Block)), wname.c_str())
                       : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, wname.c_str());
  if (!file) return nullptr;
  void* view = MapViewOfFile(file, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block));
  if (!view) {
    CloseHandle(file);
    return nullptr;
  }
  auto s = std::make_shared<SharedState>();
  s->name = name;
  s->file = file;
  s->b = static_cast<Block*>(view);
  s->lock.word = &s->b->spin;
  if (create) {  // a new mapping is zeroed
    s->b->device_upgrading = -1;
    s->b->network_time = -1;
    s->b->animator_scale = 1.0f;
    s->b->magic = kBlockMagic;
  }
  return s;
}

std::shared_ptr<SharedState> new_region() {
  static std::atomic<uint32_t> counter{0};
  std::string name = "Local\\anyandroid-asm-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++counter);
  auto s = map_region(name, true);
  if (!s) throw std::runtime_error("CreateFileMapping : erreur " + std::to_string(GetLastError()));
  return s;
}

// Kind tags: unique across the runtime (tests/check_handle_kinds.cmake).
struct Tables {
  HandleTable<SharedState> mappings{0x1001};
  HandleTable<SharedState> nonce_blocks{0x1002};
  std::mutex lock;
  // By open file description (shared by a descriptor's duplicates, as an ashmem's), with that
  // description held weakly: a description freed and its address reused is another file.
  struct Entry {
    std::weak_ptr<void> description;
    std::shared_ptr<SharedState> region;
  };
  std::map<const void*, Entry> regions;
};


// The open file description of a descriptor (null for an unknown one).
std::shared_ptr<void> description_of(int32_t fd) {
  try {
    return libcore_vfs().description(fd);
  } catch (const vfs::VfsError&) {
    return nullptr;
  }
}

Tables& tables() {
  static auto* t = new Tables;
  return *t;
}

// The region a descriptor names (a new one for an unknown descriptor).
std::shared_ptr<SharedState> region_of(int32_t fd) {
  Tables& t = tables();
  std::lock_guard<std::mutex> guard(t.lock);
  std::shared_ptr<void> d = description_of(fd);
  Tables::Entry& e = t.regions[d.get()];
  if (e.description.expired()) e = Tables::Entry{d, nullptr};
  auto& region = e.region;
  if (!region) region = new_region();
  return region;
}

std::shared_ptr<SharedState> mapping(Runtime& rt, int64_t h) {
  auto s = tables().mappings.get(h);
  if (!s) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] ApplicationSharedMemory non projetée");
  return s;
}

std::shared_ptr<SharedState> nonce_block(Runtime& rt, int64_t h) {
  auto s = tables().nonce_blocks.get(h);
  if (!s) rt.throw_new("Ljava/lang/IllegalArgumentException;", "[AnyAndroid] bloc de nonces invalide");
  return s;
}

int32_t open_zero(Runtime& rt, int32_t flags) {
  try {
    return libcore_vfs().open("/dev/zero", flags, 0);
  } catch (const vfs::VfsError& e) {
    throw_errno(rt, "open", e.err);
  }
}

void check_flag(Runtime& rt, int32_t bit) {
  if (bit < 0 || bit >= kMaxFlags) rt.throw_new("Ljava/lang/IllegalArgumentException;", "drapeau hors limites");
}

}  // namespace

// The region a descriptor names, for another process (process_ipc.cpp): its mapping's name, or ""
// when the descriptor is not one of this process's regions.
std::string appmem_region_name(int32_t fd) {
  Tables& t = tables();
  std::lock_guard<std::mutex> guard(t.lock);
  std::shared_ptr<void> d = description_of(fd);
  auto it = t.regions.find(d.get());
  return it == t.regions.end() || it->second.description.expired() || !it->second.region ? std::string()
                                                                                          : it->second.region->name;
}

// A new descriptor of this process for the region `name` of another one (-1 if it is gone).
int32_t appmem_attach_region(rt::Runtime& rt, const std::string& name, bool read_only) {
  auto region = map_region(name, false);
  if (!region) return -1;
  int32_t fd = open_zero(rt, read_only ? vfs::kO_RDONLY : vfs::kO_RDWR);
  Tables& t = tables();
  std::lock_guard<std::mutex> guard(t.lock);
  std::shared_ptr<void> d = description_of(fd);
  t.regions[d.get()] = Tables::Entry{d, std::move(region)};
  return fd;
}

void register_appmem_natives(rt::NativeRegistry& r) {
  // android_os_storage_StorageManager.cpp setQuotaProjectId: the project quota id of a file
  // (FS_IOC_FSSETXATTR), which every device's /data accepts and MediaProvider sets on each file it
  // indexes. Only the quota accounts of installd read it back, and there are none here: the file is
  // opened as the original does, then the id is dropped.
  r.bind("Landroid/os/storage/StorageManager;", "setQuotaProjectId", "(Ljava/lang/String;J)Z",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == rt::kNull) rt.throw_npe("path");
           const std::string path = rt.string_utf8(a.h(0));
           const int64_t project = a.i64(1);
           if (project > int64_t(UINT32_MAX)) {
             aa::log::print_error("E/StorageManager: Invalid project id: %lld\n", static_cast<long long>(project));
             return rt::ret_bool(false);
           }
           try {
             libcore_vfs().stat(path);
           } catch (const vfs::VfsError&) {
             aa::log::print_error("E/StorageManager: Failed to open %s to set project id.\n", path.c_str());
             return rt::ret_bool(false);
           }
           return rt::ret_bool(true);
         }, S::kPartial, "identifiant de quota non conservé : aucun compte d'espace par projet");
  // android.os.SharedMemory (android_os_SharedMemory.cpp): ashmem_create_region, its size and
  // its protection mask, on a Windows section (vfs::shared_memory): Os.mmap maps it, and a
  // descriptor of it travels to another process as the section, duplicated (process_ipc.cpp).
  const char* shm = "Landroid/os/SharedMemory;";
  r.bind(shm, "nCreate", "(Ljava/lang/String;I)Ljava/io/FileDescriptor;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t size = a.i32(1);
    if (size <= 0) throw_errno(rt, "SharedMemory_create", vfs::kEINVAL);
    int32_t fd;
    try {
      fd = libcore_vfs().install(vfs::shared_memory(uint64_t(size)), vfs::kO_RDWR, "/dev/ashmem");
    } catch (const vfs::VfsError& e) {
      throw_errno(rt, "SharedMemory_create", e.err);
    }
    return rt::ret_obj(new_file_descriptor(rt, fd));
  });
  r.bind(shm, "nGetSize", "(Ljava/io/FileDescriptor;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int32_t fd = fd_of(rt, a.h(0));
    std::shared_ptr<vfs::OpenFile> f;
    try {
      f = libcore_vfs().open_file(fd);
    } catch (const vfs::VfsError& e) {
      throw_errno(rt, "ashmem_get_size_region", e.err);
    }
    if (!f || !f->host_section()) throw_errno(rt, "ashmem_get_size_region", vfs::kENOTTY);
    return uint32_t(int32_t(f->stat().size));
  });
  r.bind(shm, "nSetProt", "(Ljava/io/FileDescriptor;I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    // The errno of ashmem_set_prot_region, 0 when done (SharedMemory.setProtect throws it).
    int32_t fd = fd_of(rt, a.h(0));
    std::shared_ptr<vfs::OpenFile> f;
    try {
      f = libcore_vfs().open_file(fd);
    } catch (const vfs::VfsError& e) {
      return uint32_t(e.err);
    }
    if (!f || !f->host_section()) return uint32_t(vfs::kENOTTY);
    return f->set_prot_mask(a.i32(1) & 7) ? 0 : uint32_t(vfs::kEINVAL);
  });

  const char* asm_ = "Lcom/android/internal/os/ApplicationSharedMemory;";
  r.bind(asm_, "nativeCreate", "()I", [](Runtime& rt, NativeArgs&) -> uint64_t {
    int32_t fd = open_zero(rt, vfs::kO_RDWR);
    Tables& t = tables();
    std::lock_guard<std::mutex> guard(t.lock);
    std::shared_ptr<void> d = description_of(fd);
    t.regions[d.get()] = Tables::Entry{d, new_region()};
    return rt::ret_int(fd);
  }, S::kPartial, "mémoire du processus (pas d'ashmem)");
  r.bind(asm_, "nativeDupAsReadOnly", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::shared_ptr<SharedState> region = region_of(a.i32(0));
    int32_t fd = open_zero(rt, vfs::kO_RDONLY);
    Tables& t = tables();
    std::lock_guard<std::mutex> guard(t.lock);
    std::shared_ptr<void> d = description_of(fd);
  t.regions[d.get()] = Tables::Entry{d, std::move(region)};
    return rt::ret_int(fd);
  });
  r.bind(asm_, "nativeMap", "(IZ)J", [](Runtime&, NativeArgs& a) -> uint64_t {
    std::shared_ptr<SharedState> region = region_of(a.i32(0));
    {
      std::lock_guard<SpinLock> guard(region->lock);
      ++region->mapped;
    }
    return uint64_t(tables().mappings.add(std::move(region)));
  });
  r.bind(asm_, "nativeUnmap", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (auto s = tables().mappings.get(a.i64(0))) {
      std::lock_guard<SpinLock> guard(s->lock);
      if (--s->mapped == 0 && s->nonce_handle) {
        tables().nonce_blocks.remove(s->nonce_handle);
        s->nonce_handle = 0;
      }
    }
    tables().mappings.remove(a.i64(0));
    return 0;
  });
  r.bind(asm_, "nativeInit", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = mapping(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    s->b->device_upgrading = -1;
    s->b->network_time = -1;
    s->b->animator_scale = 1.0f;
    s->b->bit_flags = 0;
    return 0;
  });
  r.bind(asm_, "nativeGetBitFlag", "(JI)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    check_flag(rt, a.i32(2));
    auto s = mapping(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    return rt::ret_bool((s->b->bit_flags >> a.i32(2)) & 1);
  });
  r.bind(asm_, "nativeSetBitFlag", "(JIZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    check_flag(rt, a.i32(2));
    auto s = mapping(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    uint32_t bit = 1u << a.i32(2);
    s->b->bit_flags = a.z(3) ? (s->b->bit_flags | bit) : (s->b->bit_flags & ~bit);
    return 0;
  });
  r.bind(asm_, "nativeGetCurrentAnimatorScale", "(J)F", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = mapping(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    return rt::ret_float(s->b->animator_scale);
  });
  r.bind(asm_, "nativeSetCurrentAnimatorScale", "(JF)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = mapping(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    s->b->animator_scale = a.f32(2);
    return 0;
  });
  r.bind(asm_, "nativeGetIsDeviceUpgrading", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = mapping(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    return rt::ret_int(s->b->device_upgrading);
  });
  r.bind(asm_, "nativeSetIsDeviceUpgrading", "(JZ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = mapping(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    s->b->device_upgrading = a.z(2) ? 1 : 0;
    return 0;
  });
  r.bind(asm_, "nativeGetLatestNetworkTimeUnixEpochMillisAtZeroElapsedRealtimeMillis", "(J)J",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto s = mapping(rt, a.i64(0));
           std::lock_guard<SpinLock> guard(s->lock);
           return rt::ret_long(s->b->network_time);
         });
  r.bind(asm_, "nativeSetLatestNetworkTimeUnixEpochMillisAtZeroElapsedRealtimeMillis", "(JJ)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           auto s = mapping(rt, a.i64(0));
           std::lock_guard<SpinLock> guard(s->lock);
           s->b->network_time = a.i64(2);
           return 0;
         });
  r.bind(asm_, "nativeGetSystemNonceBlock", "(J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = mapping(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    if (!s->nonce_handle) s->nonce_handle = tables().nonce_blocks.add(s);
    return uint64_t(s->nonce_handle);
  });
  r.bind(asm_, "nativeWriteSystemFeaturesCache", "(J[I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = mapping(rt, a.i64(0));
    if (a.h(2) == kNull) rt.throw_npe("features");
    rt::ArrayObject& arr = rt.array(a.h(2), "int[]");
    if (arr.length > kMaxFeatureVersions) rt.throw_new("Ljava/lang/IllegalArgumentException;", "trop de fonctionnalités");
    std::lock_guard<SpinLock> guard(s->lock);
    s->b->feature_count = int32_t(arr.length);
    if (arr.length) std::memcpy(s->b->features, arr.data.data(), size_t(arr.length) * 4);
    return 0;
  });
  r.bind(asm_, "nativeReadSystemFeaturesCache", "(J)[I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = mapping(rt, a.i64(0));
    std::vector<int32_t> features;
    {
      std::lock_guard<SpinLock> guard(s->lock);
      features.assign(s->b->features, s->b->features + std::min<int32_t>(s->b->feature_count, int32_t(kMaxFeatureVersions)));
    }
    Handle out = rt.new_array("[I", int32_t(features.size()));
    if (!features.empty()) std::memcpy(rt.array(out, "int[]").data.data(), features.data(), features.size() * 4);
    return out;
  });

  // PropertyInvalidatedCache's nonce block: nonces by index, and the block of
  // names with the hash its writer computed (Arrays.hashCode).
  const char* pic = "Landroid/app/PropertyInvalidatedCache;";
  r.bind(pic, "nativeGetMaxNonce", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    nonce_block(rt, a.i64(0));
    return rt::ret_int(kMaxNonce);
  });
  r.bind(pic, "nativeGetMaxByte", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    nonce_block(rt, a.i64(0));
    return rt::ret_int(kMaxByte);
  });
  r.bind(pic, "nativeGetNonce", "(JI)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = nonce_block(rt, a.i64(0));
    int32_t i = a.i32(2);
    if (i < 0 || i >= kMaxNonce) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", std::to_string(i));
    std::lock_guard<SpinLock> guard(s->lock);
    return rt::ret_long(s->b->nonces[i]);
  });
  r.bind(pic, "nativeSetNonce", "(JIJ)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = nonce_block(rt, a.i64(0));
    int32_t i = a.i32(2);
    if (i < 0 || i >= kMaxNonce) return rt::ret_bool(false);
    std::lock_guard<SpinLock> guard(s->lock);
    s->b->nonces[i] = a.i64(3);
    return rt::ret_bool(true);
  });
  r.bind(pic, "nativeGetByteBlockHash", "(J)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = nonce_block(rt, a.i64(0));
    std::lock_guard<SpinLock> guard(s->lock);
    return rt::ret_int(s->b->byte_hash);
  });
  r.bind(pic, "nativeGetByteBlock", "(JI[B)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = nonce_block(rt, a.i64(0));
    if (a.h(3) == kNull) rt.throw_npe("block");
    rt::ArrayObject& arr = rt.array(a.h(3), "byte[]");
    std::lock_guard<SpinLock> guard(s->lock);
    std::memcpy(arr.data.data(), s->b->bytes, std::min<size_t>(arr.length, sizeof(s->b->bytes)));
    return rt::ret_int(s->b->byte_hash);
  });
  r.bind(pic, "nativeSetByteBlock", "(JI[B)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto s = nonce_block(rt, a.i64(0));
    if (a.h(3) == kNull) rt.throw_npe("block");
    rt::ArrayObject& arr = rt.array(a.h(3), "byte[]");
    std::lock_guard<SpinLock> guard(s->lock);
    std::memset(s->b->bytes, 0, sizeof(s->b->bytes));
    std::memcpy(s->b->bytes, arr.data.data(), std::min<size_t>(arr.length, sizeof(s->b->bytes)));
    s->b->byte_hash = a.i32(2);
    return 0;
  });
}

}  // namespace aa::bridge
