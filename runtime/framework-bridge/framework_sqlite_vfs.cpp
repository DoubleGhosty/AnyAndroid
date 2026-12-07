// SQLite's operating system layer for AnyAndroid (SQLITE_OS_OTHER): the
// "unix" VFS of Android's libsqlite, rewritten over AnyAndroid's virtual file
// system. Databases are files of the VFS (the application's /data sandbox);
// SQLite never touches a Windows path.
//
// Behaviour follows os_unix.c where an application can see it: open flags
// (read-only fallback, O_EXCL, delete on close), short reads filled with
// zeros (SQLITE_IOERR_SHORT_READ), xAccess(EXISTS) false for an empty file,
// SQLITE_IOERR_DELETE_NOENT, the 4096-byte sector and POWERSAFE_OVERWRITE.
// Locks are those of os_unix.c's inode locks, between the connections of
// this process (the only process that opens the application's databases).
// The shared memory of WAL mode lives in memory (os_unix.c maps a -shm
// file); readers and writers of the process share it. A busy wait sleeps
// with the runtime lock released, so the connection holding the lock can
// finish its transaction.
#define _CRT_RAND_S  // rand_s, the system's generator
#include <sqlite3.h>
#include <stdlib.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/sqlite_bridge.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

// --- Locks (os_unix.c unixLock/unixUnlock over an inode's counts) -----------

struct LockState {
  int shared = 0;          // connections holding at least SHARED
  void* reserved = nullptr;
  void* pending = nullptr;
  void* exclusive = nullptr;
};

// --- Shared memory of WAL mode (os_unix.c unixShmNode) ----------------------

struct ShmNode {
  std::vector<std::unique_ptr<char[]>> regions;
  int region_size = 0;
  int refs = 0;
  int shared[SQLITE_SHM_NLOCK] = {};
  void* exclusive[SQLITE_SHM_NLOCK] = {};
};

struct Shared {
  std::mutex lock;
  std::map<std::string, LockState> locks;
  std::map<std::string, std::shared_ptr<ShmNode>> shm;
};

Shared& shared() {
  static auto* s = new Shared;  // never destroyed: SQLite may close files at exit
  return *s;
}

struct AaFile {
  sqlite3_file base;  // first: SQLite sees an AaFile as an sqlite3_file
  int32_t fd;
  std::string path;
  int level;
  bool delete_on_close;
  bool read_only;
  std::shared_ptr<ShmNode> shm;
  uint16_t shm_shared_mask;
  uint16_t shm_exclusive_mask;
};

vfs::Vfs& fs() { return libcore_vfs(); }

// --- File methods -----------------------------------------------------------

int aa_close(sqlite3_file* f) {
  auto* p = reinterpret_cast<AaFile*>(f);
  try {
    fs().close(p->fd);
  } catch (...) {
  }
  if (p->delete_on_close) {
    try {
      fs().unlink(p->path);
    } catch (...) {
    }
  }
  {
    std::lock_guard<std::mutex> guard(shared().lock);
    auto it = shared().locks.find(p->path);
    if (it != shared().locks.end() && it->second.shared == 0 && !it->second.reserved && !it->second.pending &&
        !it->second.exclusive) {
      shared().locks.erase(it);
    }
  }
  p->path.~basic_string();
  p->shm.~shared_ptr();
  return SQLITE_OK;
}

int aa_read(sqlite3_file* f, void* buf, int amount, sqlite3_int64 offset) {
  auto* p = reinterpret_cast<AaFile*>(f);
  size_t got = 0;
  try {
    auto* out = static_cast<uint8_t*>(buf);
    while (got < size_t(amount)) {
      size_t n = fs().pread(p->fd, std::span<uint8_t>(out + got, size_t(amount) - got), uint64_t(offset) + got);
      if (n == 0) break;
      got += n;
    }
  } catch (...) {
    return SQLITE_IOERR_READ;
  }
  if (got < size_t(amount)) {
    // unixRead: the rest of the buffer is zeroed, as SQLite requires.
    std::memset(static_cast<uint8_t*>(buf) + got, 0, size_t(amount) - got);
    return SQLITE_IOERR_SHORT_READ;
  }
  return SQLITE_OK;
}

int aa_write(sqlite3_file* f, const void* buf, int amount, sqlite3_int64 offset) {
  auto* p = reinterpret_cast<AaFile*>(f);
  try {
    auto* in = static_cast<const uint8_t*>(buf);
    size_t done = 0;
    while (done < size_t(amount)) {
      size_t n = fs().pwrite(p->fd, std::span<const uint8_t>(in + done, size_t(amount) - done), uint64_t(offset) + done);
      if (n == 0) return SQLITE_FULL;
      done += n;
    }
  } catch (const vfs::VfsError& e) {
    return e.err == vfs::kENOSPC ? SQLITE_FULL : SQLITE_IOERR_WRITE;
  } catch (...) {
    return SQLITE_IOERR_WRITE;
  }
  return SQLITE_OK;
}

int aa_truncate(sqlite3_file* f, sqlite3_int64 size) {
  try {
    fs().ftruncate(reinterpret_cast<AaFile*>(f)->fd, uint64_t(size));
  } catch (...) {
    return SQLITE_IOERR_TRUNCATE;
  }
  return SQLITE_OK;
}

int aa_sync(sqlite3_file* f, int) {
  try {
    fs().fsync(reinterpret_cast<AaFile*>(f)->fd);
  } catch (...) {
    return SQLITE_IOERR_FSYNC;
  }
  return SQLITE_OK;
}

int aa_file_size(sqlite3_file* f, sqlite3_int64* size) {
  try {
    *size = sqlite3_int64(fs().fstat(reinterpret_cast<AaFile*>(f)->fd).size);
  } catch (...) {
    return SQLITE_IOERR_FSTAT;
  }
  return SQLITE_OK;
}

// unixLock: SHARED, RESERVED, then EXCLUSIVE through PENDING.
int aa_lock(sqlite3_file* f, int level) {
  auto* p = reinterpret_cast<AaFile*>(f);
  if (p->level >= level) return SQLITE_OK;
  std::lock_guard<std::mutex> guard(shared().lock);
  LockState& s = shared().locks[p->path];
  if ((s.exclusive && s.exclusive != p) || (s.pending && s.pending != p && level >= SQLITE_LOCK_SHARED &&
                                            p->level < SQLITE_LOCK_SHARED)) {
    return SQLITE_BUSY;
  }
  if (level == SQLITE_LOCK_SHARED) {
    s.shared++;
    p->level = SQLITE_LOCK_SHARED;
    return SQLITE_OK;
  }
  if (level == SQLITE_LOCK_RESERVED) {
    if (s.reserved && s.reserved != p) return SQLITE_BUSY;
    s.reserved = p;
    p->level = SQLITE_LOCK_RESERVED;
    return SQLITE_OK;
  }
  // EXCLUSIVE (PENDING first, so that no new SHARED lock is granted).
  if (s.pending && s.pending != p) return SQLITE_BUSY;
  s.pending = p;
  if (s.shared > 1) {
    p->level = SQLITE_LOCK_PENDING;
    return SQLITE_BUSY;
  }
  s.exclusive = p;
  p->level = SQLITE_LOCK_EXCLUSIVE;
  return SQLITE_OK;
}

int aa_unlock(sqlite3_file* f, int level) {
  auto* p = reinterpret_cast<AaFile*>(f);
  if (p->level <= level) return SQLITE_OK;
  std::lock_guard<std::mutex> guard(shared().lock);
  LockState& s = shared().locks[p->path];
  if (s.exclusive == p) s.exclusive = nullptr;
  if (s.pending == p) s.pending = nullptr;
  if (s.reserved == p) s.reserved = nullptr;
  if (level == SQLITE_LOCK_NONE && p->level >= SQLITE_LOCK_SHARED) s.shared--;
  p->level = level;
  return SQLITE_OK;
}

int aa_check_reserved(sqlite3_file* f, int* out) {
  auto* p = reinterpret_cast<AaFile*>(f);
  std::lock_guard<std::mutex> guard(shared().lock);
  LockState& s = shared().locks[p->path];
  *out = (s.reserved || s.pending || s.exclusive) ? 1 : 0;
  return SQLITE_OK;
}

int aa_file_control(sqlite3_file*, int, void*) { return SQLITE_NOTFOUND; }

int aa_sector_size(sqlite3_file*) { return 4096; }  // SQLITE_DEFAULT_SECTOR_SIZE

int aa_device_characteristics(sqlite3_file*) { return SQLITE_IOCAP_POWERSAFE_OVERWRITE; }

// unixShmMap: region iRegion of szRegion bytes, created when extending.
int aa_shm_map(sqlite3_file* f, int region, int size, int extend, void volatile** out) {
  auto* p = reinterpret_cast<AaFile*>(f);
  std::lock_guard<std::mutex> guard(shared().lock);
  if (!p->shm) {
    auto& node = shared().shm[p->path];
    if (!node) node = std::make_shared<ShmNode>();
    node->refs++;
    p->shm = node;
  }
  ShmNode& n = *p->shm;
  if (n.region_size == 0) n.region_size = size;
  if (size != n.region_size) return SQLITE_IOERR_SHMSIZE;
  if (size_t(region) >= n.regions.size()) {
    if (!extend) {
      *out = nullptr;
      return SQLITE_OK;
    }
    while (n.regions.size() <= size_t(region)) {
      auto block = std::make_unique<char[]>(size_t(size));
      std::memset(block.get(), 0, size_t(size));
      n.regions.push_back(std::move(block));
    }
  }
  *out = n.regions[size_t(region)].get();
  return SQLITE_OK;
}

// unixShmLock: shared and exclusive locks on the WAL slots, between connections.
int aa_shm_lock(sqlite3_file* f, int offset, int count, int flags) {
  auto* p = reinterpret_cast<AaFile*>(f);
  std::lock_guard<std::mutex> guard(shared().lock);
  if (!p->shm) return SQLITE_IOERR_SHMLOCK;
  ShmNode& n = *p->shm;
  uint16_t mask = uint16_t(((1u << count) - 1) << offset);
  if (flags & SQLITE_SHM_UNLOCK) {
    for (int i = offset; i < offset + count; ++i) {
      if (p->shm_exclusive_mask & (1u << i)) n.exclusive[i] = nullptr;
      if (p->shm_shared_mask & (1u << i)) n.shared[i]--;
    }
    p->shm_exclusive_mask = uint16_t(p->shm_exclusive_mask & ~mask);
    p->shm_shared_mask = uint16_t(p->shm_shared_mask & ~mask);
    return SQLITE_OK;
  }
  if (flags & SQLITE_SHM_SHARED) {
    if (p->shm_shared_mask & mask) return SQLITE_OK;
    if (n.exclusive[offset] && n.exclusive[offset] != p) return SQLITE_BUSY;
    n.shared[offset]++;
    p->shm_shared_mask = uint16_t(p->shm_shared_mask | mask);
    return SQLITE_OK;
  }
  for (int i = offset; i < offset + count; ++i) {
    if ((n.exclusive[i] && n.exclusive[i] != p) || n.shared[i] > ((p->shm_shared_mask & (1u << i)) ? 1 : 0)) {
      return SQLITE_BUSY;
    }
  }
  for (int i = offset; i < offset + count; ++i) n.exclusive[i] = p;
  p->shm_exclusive_mask = uint16_t(p->shm_exclusive_mask | mask);
  return SQLITE_OK;
}

void aa_shm_barrier(sqlite3_file*) { std::atomic_thread_fence(std::memory_order_seq_cst); }

int aa_shm_unmap(sqlite3_file* f, int delete_flag) {
  auto* p = reinterpret_cast<AaFile*>(f);
  std::lock_guard<std::mutex> guard(shared().lock);
  if (!p->shm) return SQLITE_OK;
  if (--p->shm->refs == 0 && delete_flag) shared().shm.erase(p->path);
  p->shm.reset();
  p->shm_shared_mask = 0;
  p->shm_exclusive_mask = 0;
  return SQLITE_OK;
}

const sqlite3_io_methods kMethods = {
    2,  // iVersion: shared memory, no memory-mapped I/O
    aa_close,
    aa_read,
    aa_write,
    aa_truncate,
    aa_sync,
    aa_file_size,
    aa_lock,
    aa_unlock,
    aa_check_reserved,
    aa_file_control,
    aa_sector_size,
    aa_device_characteristics,
    aa_shm_map,
    aa_shm_lock,
    aa_shm_barrier,
    aa_shm_unmap,
    nullptr,
    nullptr,
};

// --- VFS methods ------------------------------------------------------------

std::atomic<uint64_t> temp_counter{0};

int aa_open(sqlite3_vfs*, sqlite3_filename name, sqlite3_file* file, int flags, int* out_flags) {
  auto* p = reinterpret_cast<AaFile*>(file);
  p->base.pMethods = nullptr;
  std::string path;
  if (name) {
    path = vfs::Vfs::normalize(name);
  } else {
    // A temporary file without a name (unixGetTempname): in the application's cache, deleted on close.
    path = "/data/local/tmp/etilqs_" + std::to_string(temp_counter.fetch_add(1)) + "_" +
           std::to_string(clock::monotonic_nanos());
    flags |= SQLITE_OPEN_DELETEONCLOSE | SQLITE_OPEN_CREATE | SQLITE_OPEN_READWRITE;
  }
  int32_t vflags = (flags & SQLITE_OPEN_READWRITE) ? vfs::kO_RDWR : vfs::kO_RDONLY;
  if (flags & SQLITE_OPEN_CREATE) vflags |= vfs::kO_CREAT;
  if (flags & SQLITE_OPEN_EXCLUSIVE) vflags |= vfs::kO_EXCL;
  int32_t fd = -1;
  bool read_only = (flags & SQLITE_OPEN_READWRITE) == 0;
  try {
    fd = fs().open(path, vflags, 0600);  // SQLITE_DEFAULT_FILE_PERMISSIONS
  } catch (const vfs::VfsError& e) {
    // unixOpen: a read-write open refused with EACCES or EROFS is retried read-only.
    if ((flags & SQLITE_OPEN_READWRITE) && e.err != vfs::kEISDIR && (e.err == vfs::kEACCES || e.err == vfs::kEROFS)) {
      try {
        fd = fs().open(path, vfs::kO_RDONLY, 0);
        read_only = true;
        flags = (flags & ~(SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE)) | SQLITE_OPEN_READONLY;
      } catch (...) {
        return SQLITE_CANTOPEN;
      }
    } else {
      return e.err == vfs::kEISDIR ? SQLITE_CANTOPEN_ISDIR : SQLITE_CANTOPEN;
    }
  } catch (...) {
    return SQLITE_CANTOPEN;
  }
  new (&p->path) std::string(path);
  new (&p->shm) std::shared_ptr<ShmNode>();
  p->fd = fd;
  p->level = SQLITE_LOCK_NONE;
  p->delete_on_close = (flags & SQLITE_OPEN_DELETEONCLOSE) != 0;
  p->read_only = read_only;
  p->shm_shared_mask = 0;
  p->shm_exclusive_mask = 0;
  p->base.pMethods = &kMethods;
  if (out_flags) *out_flags = flags;
  return SQLITE_OK;
}

int aa_delete(sqlite3_vfs*, const char* name, int) {
  try {
    fs().unlink(vfs::Vfs::normalize(name));
  } catch (const vfs::VfsError& e) {
    return e.err == vfs::kENOENT ? SQLITE_IOERR_DELETE_NOENT : SQLITE_IOERR_DELETE;
  } catch (...) {
    return SQLITE_IOERR_DELETE;
  }
  return SQLITE_OK;
}

// unixAccess: EXISTS is false for an empty regular file.
int aa_access(sqlite3_vfs*, const char* name, int flags, int* out) {
  std::string path = vfs::Vfs::normalize(name);
  *out = 0;
  try {
    vfs::VStat st = fs().stat(path);
    if (flags == SQLITE_ACCESS_READWRITE) {
      *out = fs().writable(path) ? 1 : 0;
    } else {
      *out = (st.type != vfs::NodeType::kFile || st.size > 0) ? 1 : 0;
    }
  } catch (...) {
    *out = 0;
  }
  return SQLITE_OK;
}

int aa_full_pathname(sqlite3_vfs*, const char* name, int size, char* out) {
  std::string path = vfs::Vfs::normalize(name);
  if (path.size() + 1 > size_t(size)) return SQLITE_CANTOPEN_FULLPATH;
  std::memcpy(out, path.c_str(), path.size() + 1);
  return SQLITE_OK;
}

// unixRandomness reads /dev/urandom: the system's generator.
int aa_randomness(sqlite3_vfs*, int n, char* out) {
  for (int i = 0; i < n;) {
    unsigned int bits = 0;
    if (rand_s(&bits) != 0) bits = unsigned(clock::monotonic_nanos());
    for (int k = 0; k < 4 && i < n; ++k, ++i) out[i] = char(bits >> (8 * k));
  }
  return n;
}

int aa_sleep(sqlite3_vfs*, int micros) {
  sqlite_sleep(micros);
  return micros;
}

int aa_current_time_int64(sqlite3_vfs*, sqlite3_int64* out) {
  // unixCurrentTimeInt64: Julian day number in milliseconds.
  *out = sqlite3_int64(210866760000000LL) + clock::unix_millis();
  return SQLITE_OK;
}

int aa_current_time(sqlite3_vfs* v, double* out) {
  sqlite3_int64 ms = 0;
  aa_current_time_int64(v, &ms);
  *out = double(ms) / 86400000.0;
  return SQLITE_OK;
}

int aa_last_error(sqlite3_vfs*, int, char*) { return 0; }

sqlite3_vfs kVfs = {
    2,                // iVersion
    sizeof(AaFile),   // szOsFile
    512,              // mxPathname (MAX_PATHNAME of os_unix.c)
    nullptr,          // pNext
    "unix",           // zName: the name Android's libsqlite registers
    nullptr,          // pAppData
    aa_open,
    aa_delete,
    aa_access,
    aa_full_pathname,
    nullptr,  // xDlOpen (SQLITE_OMIT_LOAD_EXTENSION)
    nullptr,
    nullptr,
    nullptr,
    aa_randomness,
    aa_sleep,
    aa_current_time,
    aa_last_error,
    aa_current_time_int64,
    nullptr,
    nullptr,
    nullptr,
};

}  // namespace

void sqlite_vfs_link() {}

}  // namespace aa::bridge

// SQLITE_OS_OTHER: SQLite calls these from sqlite3_initialize and sqlite3_shutdown.
extern "C" int sqlite3_os_init(void) { return sqlite3_vfs_register(&aa::bridge::kVfs, 1); }

extern "C" int sqlite3_os_end(void) { return SQLITE_OK; }
