// SQLite's operating system layer for AnyAndroid (SQLITE_OS_OTHER): the
// "unix" VFS of Android's libsqlite, rewritten over AnyAndroid's virtual file
// system. Databases are files of the VFS (the application's /data sandbox);
// SQLite never touches a Windows path.
//
// Behaviour follows os_unix.c where an application can see it: open flags
// (read-only fallback, O_EXCL, delete on close), short reads filled with
// zeros (SQLITE_IOERR_SHORT_READ), xAccess(EXISTS) false for an empty file,
// SQLITE_IOERR_DELETE_NOENT, the 4096-byte sector and POWERSAFE_OVERWRITE.
// Locks are those of os_unix.c's inode locks, between every connection of
// every process of the application (ADR-011): a table per database in a named
// Windows mapping, one entry per connection holding a lock (its lock level and
// its WAL slots); the levels each connection may take follow unixLock's rules.
// A process that has ended loses its locks, as the kernel drops a process's
// fcntl locks: its entries are freed when they would make another connection
// busy. The shared memory of WAL mode (os_unix.c maps a -shm file) is a named
// mapping per region, shared by the processes; the last unmap frees it, as a
// -shm file is reset by the first connection that opens it. A busy wait
// sleeps with the runtime lock released, so the connection holding the lock
// can finish its transaction.
#define _CRT_RAND_S  // rand_s, the system's generator
#include <sqlite3.h>
#include <stdlib.h>
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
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

// --- Locks (os_unix.c unixLock/unixUnlock), shared by the processes --------

// A connection with a lock on the database: its owner ((pid << 32) | number,
// 0 for a free entry), its lock level (SQLITE_LOCK_*: SHARED and above count
// as SHARED, RESERVED and above as RESERVED, PENDING and EXCLUSIVE as
// PENDING) and its WAL slots (unixShmLock), shared and exclusive.
constexpr int kMaxHolders = 128;
struct Holder {
  uint64_t owner;
  int32_t level;
  uint16_t shm_shared, shm_exclusive;
};
// The table of a database, as every process maps it (POD: zeroed when created).
struct LockTable {
  volatile LONG spin;
  uint32_t pad;
  Holder holders[kMaxHolders];
};

// The interlocked word of the table, held for a few instructions at a time.
class SpinGuard {
 public:
  explicit SpinGuard(LockTable* t) : t_(t) {
    for (int i = 0; InterlockedCompareExchange(&t_->spin, 1, 0) != 0; ++i) {
      if (i > 64) SwitchToThread();
    }
  }
  ~SpinGuard() { InterlockedExchange(&t_->spin, 0); }
  SpinGuard(const SpinGuard&) = delete;
  SpinGuard& operator=(const SpinGuard&) = delete;

 private:
  LockTable* t_;
};

// A named mapping of this process (the table, or a WAL region).
struct Mapping {
  HANDLE handle = nullptr;
  void* view = nullptr;
  ~Mapping() {
    if (view) UnmapViewOfFile(view);
    if (handle) CloseHandle(handle);
  }
};

std::unique_ptr<Mapping> map_named(const std::string& name, size_t size) {
  auto m = std::make_unique<Mapping>();
  std::wstring wide(name.begin(), name.end());
  m->handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, DWORD(uint64_t(size) >> 32),
                                 DWORD(size), wide.c_str());
  if (!m->handle) return nullptr;
  m->view = MapViewOfFile(m->handle, FILE_MAP_ALL_ACCESS, 0, 0, size);
  if (!m->view) return nullptr;
  return m;
}

// The name of the mappings of an open database: its file's identity (os_unix.c's unixFileId, dev and ino), which is the
// same for every process that opens it, by whatever path and of whatever package (android:sharedUserId, /sdcard). For a
// file that is not one of the host's: the sandbox (its host directory) and the path, hashed (FNV-1a), so that two
// AnyAndroid runs on other data directories never share them.
std::string mapping_base(int32_t fd, const std::string& path) {
  if (HANDLE file = static_cast<HANDLE>(libcore_vfs().open_file(fd)->host_handle())) {
    FILE_ID_INFO id;
    if (GetFileInformationByHandleEx(file, FileIdInfo, &id, sizeof id)) {
      char buf[64];
      int n = std::snprintf(buf, sizeof buf, "%016llx-", static_cast<unsigned long long>(id.VolumeSerialNumber));
      for (BYTE b : id.FileId.Identifier) n += std::snprintf(buf + n, sizeof buf - size_t(n), "%02x", unsigned(b));
      return std::string("Local\\anyandroid-sqlite-") + buf;
    }
  }
  std::string area;
  if (auto& v = libcore_config().vfs) {
    std::u8string u = v->host_area().u8string();
    area.assign(u.begin(), u.end());
  }
  if (area.empty()) area = "pid-" + std::to_string(GetCurrentProcessId());
  uint64_t h = 1469598103934665603ULL;
  for (char c : area + "|" + path) h = (h ^ uint8_t(c)) * 1099511628211ULL;
  char buf[32];
  std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
  return std::string("Local\\anyandroid-sqlite-") + buf;
}

bool process_alive(uint32_t pid) {
  if (pid == GetCurrentProcessId()) return true;
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
  bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
  CloseHandle(h);
  return alive;
}

// The entries of processes that have ended are freed (their fcntl locks are gone); true if any.
bool sweep_dead(LockTable* t) {
  bool freed = false;
  for (Holder& h : t->holders) {
    if (h.owner && !process_alive(uint32_t(h.owner >> 32))) {
      h = Holder{};
      freed = true;
    }
  }
  return freed;
}

// --- Shared memory of WAL mode (os_unix.c unixShmNode) ----------------------

struct ShmNode {
  std::string base;  // the name of the database's mappings
  std::vector<std::unique_ptr<Mapping>> regions;
  int region_size = 0;
  int refs = 0;
};

// The mappings of this process, by name (mapping_base).
struct TableRef {
  std::unique_ptr<Mapping> mapping;
  int refs = 0;
};
struct Shared {
  std::mutex lock;
  std::map<std::string, TableRef> tables;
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
  std::string mappings;  // mapping_base, once needed: most files are never locked
  int level;
  bool delete_on_close;
  bool read_only;
  std::shared_ptr<ShmNode> shm;
  LockTable* table;  // mapped at the first lock (nullptr before)
  Holder* holder;    // this connection's entry in it, nullptr while it holds nothing
  uint64_t owner;
};

std::atomic<uint32_t> next_connection{1};

const std::string& mappings_of(AaFile* p) {
  if (p->mappings.empty()) p->mappings = mapping_base(p->fd, p->path);
  return p->mappings;
}

// The lock table of the connection's database, mapped once per process and file.
LockTable* table_of(AaFile* p) {
  if (p->table) return p->table;
  std::lock_guard<std::mutex> guard(shared().lock);
  TableRef& ref = shared().tables[mappings_of(p)];
  if (!ref.mapping) ref.mapping = map_named(p->mappings + "-locks", sizeof(LockTable));
  if (!ref.mapping) return nullptr;
  ref.refs++;
  p->table = static_cast<LockTable*>(ref.mapping->view);
  return p->table;
}

// The connection's entry (under the table's spin), taken when it first needs one.
Holder* holder_of(AaFile* p, LockTable* t) {
  if (p->holder) return p->holder;
  for (Holder& h : t->holders) {
    if (h.owner == 0) {
      h = Holder{p->owner, SQLITE_LOCK_NONE, 0, 0};
      p->holder = &h;
      return p->holder;
    }
  }
  return nullptr;
}

// The entry goes once the connection holds nothing.
void release_if_idle(AaFile* p) {
  Holder* h = p->holder;
  if (h && h->level == SQLITE_LOCK_NONE && h->shm_shared == 0 && h->shm_exclusive == 0) {
    *h = Holder{};
    p->holder = nullptr;
  }
}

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
  if (p->table) {
    {
      SpinGuard spin(p->table);
      if (p->holder) *p->holder = Holder{};
      p->holder = nullptr;
    }
    std::lock_guard<std::mutex> guard(shared().lock);
    auto it = shared().tables.find(p->mappings);
    if (it != shared().tables.end() && --it->second.refs == 0) shared().tables.erase(it);
    p->table = nullptr;
  }
  p->path.~basic_string();
  p->mappings.~basic_string();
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

// unixLock: SHARED, RESERVED, then EXCLUSIVE through PENDING, against every other connection.
int lock_locked(AaFile* p, LockTable* t, int level, bool* busy_on_other) {
  Holder* me = holder_of(p, t);
  if (!me) return SQLITE_BUSY;  // more connections than entries
  int shared = 0;
  bool other_reserved = false, other_pending = false, other_exclusive = false;
  for (const Holder& h : t->holders) {
    if (h.owner == 0) continue;
    if (h.level >= SQLITE_LOCK_SHARED) ++shared;
    if (&h == me) continue;
    other_reserved |= h.level >= SQLITE_LOCK_RESERVED;
    other_pending |= h.level >= SQLITE_LOCK_PENDING;
    other_exclusive |= h.level == SQLITE_LOCK_EXCLUSIVE;
  }
  *busy_on_other = true;
  if (other_exclusive || (other_pending && level >= SQLITE_LOCK_SHARED && me->level < SQLITE_LOCK_SHARED)) {
    return SQLITE_BUSY;
  }
  if (level == SQLITE_LOCK_SHARED) {
    me->level = SQLITE_LOCK_SHARED;
    p->level = me->level;
    return SQLITE_OK;
  }
  if (level == SQLITE_LOCK_RESERVED) {
    if (other_reserved) return SQLITE_BUSY;
    me->level = SQLITE_LOCK_RESERVED;
    p->level = me->level;
    return SQLITE_OK;
  }
  // EXCLUSIVE (PENDING first, so that no new SHARED lock is granted).
  if (other_pending) return SQLITE_BUSY;
  me->level = SQLITE_LOCK_PENDING;
  p->level = me->level;
  if (shared > 1) return SQLITE_BUSY;
  me->level = SQLITE_LOCK_EXCLUSIVE;
  p->level = me->level;
  return SQLITE_OK;
}

int aa_lock(sqlite3_file* f, int level) {
  auto* p = reinterpret_cast<AaFile*>(f);
  if (p->level >= level) return SQLITE_OK;
  LockTable* t = table_of(p);
  if (!t) return SQLITE_IOERR_LOCK;
  SpinGuard spin(t);
  bool other = false;
  int rc = lock_locked(p, t, level, &other);
  // A holder whose process has ended keeps nothing: freed, then the request again.
  if (rc == SQLITE_BUSY && other && sweep_dead(t)) rc = lock_locked(p, t, level, &other);
  release_if_idle(p);
  return rc;
}

int aa_unlock(sqlite3_file* f, int level) {
  auto* p = reinterpret_cast<AaFile*>(f);
  if (p->level <= level) return SQLITE_OK;
  LockTable* t = table_of(p);
  if (!t) return SQLITE_IOERR_UNLOCK;
  SpinGuard spin(t);
  if (p->holder) p->holder->level = level;
  p->level = level;
  release_if_idle(p);
  return SQLITE_OK;
}

int aa_check_reserved(sqlite3_file* f, int* out) {
  auto* p = reinterpret_cast<AaFile*>(f);
  LockTable* t = table_of(p);
  if (!t) return SQLITE_IOERR_CHECKRESERVEDLOCK;
  SpinGuard spin(t);
  *out = 0;
  for (const Holder& h : t->holders) {
    if (h.owner && h.level >= SQLITE_LOCK_RESERVED && process_alive(uint32_t(h.owner >> 32))) *out = 1;
  }
  return SQLITE_OK;
}

int aa_file_control(sqlite3_file*, int, void*) { return SQLITE_NOTFOUND; }

int aa_sector_size(sqlite3_file*) { return 4096; }  // SQLITE_DEFAULT_SECTOR_SIZE

int aa_device_characteristics(sqlite3_file*) { return SQLITE_IOCAP_POWERSAFE_OVERWRITE; }

// unixShmMap: region iRegion of szRegion bytes, created when extending; each region a named
// mapping every process of the application maps (zeroed when created).
int aa_shm_map(sqlite3_file* f, int region, int size, int extend, void volatile** out) {
  auto* p = reinterpret_cast<AaFile*>(f);
  std::lock_guard<std::mutex> guard(shared().lock);
  if (!p->shm) {
    auto& node = shared().shm[mappings_of(p)];
    if (!node) {
      node = std::make_shared<ShmNode>();
      node->base = p->mappings;
    }
    node->refs++;
    p->shm = node;
  }
  ShmNode& n = *p->shm;
  if (n.region_size == 0) n.region_size = size;
  if (size != n.region_size) return SQLITE_IOERR_SHMSIZE;
  while (n.regions.size() <= size_t(region)) {
    std::string name = n.base + "-shm-" + std::to_string(size) + "-" + std::to_string(n.regions.size());
    if (!extend) {
      // Without extending: only a region another connection created.
      std::wstring wide(name.begin(), name.end());
      HANDLE h = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, wide.c_str());
      if (!h) {
        *out = nullptr;
        return SQLITE_OK;
      }
      CloseHandle(h);
    }
    auto m = map_named(name, size_t(size));
    if (!m) return SQLITE_IOERR_SHMMAP;
    n.regions.push_back(std::move(m));
  }
  *out = n.regions[size_t(region)]->view;
  return SQLITE_OK;
}

// unixShmLock: shared and exclusive locks on the WAL slots, against every other connection.
int shm_lock_locked(AaFile* p, LockTable* t, int offset, int count, int flags) {
  Holder* me = holder_of(p, t);
  if (!me) return SQLITE_BUSY;
  uint16_t mask = uint16_t(((1u << count) - 1) << offset);
  if (flags & SQLITE_SHM_UNLOCK) {
    me->shm_shared = uint16_t(me->shm_shared & ~mask);
    me->shm_exclusive = uint16_t(me->shm_exclusive & ~mask);
    return SQLITE_OK;
  }
  uint16_t others_shared = 0, others_exclusive = 0;
  for (const Holder& h : t->holders) {
    if (h.owner == 0 || &h == me) continue;
    others_shared = uint16_t(others_shared | h.shm_shared);
    others_exclusive = uint16_t(others_exclusive | h.shm_exclusive);
  }
  if (flags & SQLITE_SHM_SHARED) {
    if (me->shm_shared & mask) return SQLITE_OK;
    if (others_exclusive & mask) return SQLITE_BUSY;
    me->shm_shared = uint16_t(me->shm_shared | mask);
    return SQLITE_OK;
  }
  if ((others_exclusive | others_shared) & mask) return SQLITE_BUSY;
  me->shm_exclusive = uint16_t(me->shm_exclusive | mask);
  return SQLITE_OK;
}

int aa_shm_lock(sqlite3_file* f, int offset, int count, int flags) {
  auto* p = reinterpret_cast<AaFile*>(f);
  if (!p->shm) return SQLITE_IOERR_SHMLOCK;
  LockTable* t = table_of(p);
  if (!t) return SQLITE_IOERR_SHMLOCK;
  SpinGuard spin(t);
  int rc = shm_lock_locked(p, t, offset, count, flags);
  if (rc == SQLITE_BUSY && sweep_dead(t)) rc = shm_lock_locked(p, t, offset, count, flags);
  release_if_idle(p);
  return rc;
}

void aa_shm_barrier(sqlite3_file*) { std::atomic_thread_fence(std::memory_order_seq_cst); }

int aa_shm_unmap(sqlite3_file* f, int delete_flag) {
  auto* p = reinterpret_cast<AaFile*>(f);
  std::lock_guard<std::mutex> guard(shared().lock);
  if (!p->shm) return SQLITE_OK;
  // The regions stay mapped by this process while another of its connections uses them; once
  // no process maps one, Windows frees it (delete_flag: os_unix.c deletes the -shm file).
  if (--p->shm->refs == 0) shared().shm.erase(p->mappings);
  p->shm.reset();
  if (p->table) {
    SpinGuard spin(p->table);
    if (p->holder) {
      p->holder->shm_shared = 0;
      p->holder->shm_exclusive = 0;
    }
    release_if_idle(p);
  }
  (void)delete_flag;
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
  new (&p->mappings) std::string();
  new (&p->shm) std::shared_ptr<ShmNode>();
  p->fd = fd;
  p->level = SQLITE_LOCK_NONE;
  p->delete_on_close = (flags & SQLITE_OPEN_DELETEONCLOSE) != 0;
  p->read_only = read_only;
  p->table = nullptr;
  p->holder = nullptr;
  p->owner = (uint64_t(GetCurrentProcessId()) << 32) | next_connection.fetch_add(1);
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
