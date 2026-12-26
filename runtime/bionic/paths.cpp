// The functions of unistd.h, sys/stat.h, fcntl.h, sys/xattr.h, sys/statvfs.h... that take a path, on
// the process's virtual file system (ADR-005). Each is its *at form, from the current directory or
// from the directory a descriptor is open on (files.h, absolute_at), with the checks bionic then
// Linux make of the flags. What the VFS does not keep: owners (the application's), access times,
// permission bits but the owner's write one.

#include <algorithm>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "bionic/files.h"
#include "bionic/internal.h"
#include "common/clock.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

using vfs::NodeType;
using vfs::VfsError;

std::mutex g_cwd_lock;
std::string& cwd() {
  static std::string dir = "/";
  return dir;
}
std::string current_directory() {
  std::lock_guard<std::mutex> lock(g_cwd_lock);
  return cwd();
}

}  // namespace

std::string absolute(const char* path) {
  if (!path) throw VfsError{kEFAULT, "path"};
  if (!*path) throw VfsError{kENOENT, "path"};
  return vfs::Vfs::normalize(path, current_directory());
}

std::string absolute_at(vfs::Vfs& v, int dirfd, const char* path) {
  if (dirfd == kAtFdCwd || !path || !*path || *path == '/') return absolute(path);
  if (is_std(dirfd) || v.fstat(dirfd).type != NodeType::kDirectory) throw VfsError{kENOTDIR, path};
  return vfs::Vfs::normalize(path, v.fd_path(dirfd));
}

void fill(LinuxStat* out, const vfs::VStat& s) {
  *out = {};
  out->st_dev = s.dev;
  out->st_ino = s.ino;
  out->st_nlink = s.nlink;
  out->st_mode = s.mode;
  out->st_uid = s.uid;
  out->st_gid = s.gid;
  out->st_size = int64_t(s.size);
  out->st_blksize = 4096;
  out->st_blocks = int64_t((s.size + 511) / 512);
  out->st_atime = out->st_mtime = out->st_ctime = s.mtime;
}
Arm64Stat to_arm64(const LinuxStat& s) {
  Arm64Stat a{};
  a.st_dev = s.st_dev;
  a.st_ino = s.st_ino;
  a.st_mode = s.st_mode;
  a.st_nlink = uint32_t(s.st_nlink);
  a.st_uid = s.st_uid;
  a.st_gid = s.st_gid;
  a.st_rdev = s.st_rdev;
  a.st_size = s.st_size;
  a.st_blksize = int32_t(s.st_blksize);
  a.st_blocks = s.st_blocks;
  a.st_atime = s.st_atime, a.st_atime_nsec = s.st_atime_nsec;
  a.st_mtime = s.st_mtime, a.st_mtime_nsec = s.st_mtime_nsec;
  a.st_ctime = s.st_ctime, a.st_ctime_nsec = s.st_ctime_nsec;
  return a;
}
void copy_stat(void* out, const LinuxStat& s, StatLayout layout) {
  if (layout == StatLayout::kX86) {
    std::memcpy(out, &s, sizeof s);
  } else {
    const Arm64Stat a = to_arm64(s);
    std::memcpy(out, &a, sizeof a);
  }
}

namespace {

vfs::VStat stat_of(vfs::Vfs& v, int fd) {
  if (!is_std(fd)) return v.fstat(fd);
  vfs::VStat s;  // a character device, as on a terminal
  s.type = NodeType::kCharDevice;
  s.mode = 020620;
  s.ino = uint64_t(fd) + 1;
  return s;
}
// What an *at function with these flags names: the file `dirfd` is open on for "" with
// AT_EMPTY_PATH, else the path.
vfs::VStat stat_named(vfs::Vfs& v, int dirfd, const char* path, int flags) {
  if ((flags & kAtEmptyPath) && path && !*path) {
    return dirfd == kAtFdCwd ? v.stat(current_directory()) : stat_of(v, dirfd);
  }
  return v.stat(absolute_at(v, dirfd, path), !(flags & kAtSymlinkNoFollow));
}

}  // namespace

int stat_at(int dirfd, const char* path, LinuxStat* out, int flags) {
  if (flags & ~(kAtSymlinkNoFollow | kAtNoAutomount | kAtEmptyPath)) return fail(kEINVAL);
  return done([&](vfs::Vfs& v) { fill(out, stat_named(v, dirfd, path, flags)); });
}

int change_directory(int fd) {
  return done([&](vfs::Vfs& v) {
    if (stat_of(v, fd).type != NodeType::kDirectory) throw VfsError{kENOTDIR, "fchdir"};
    std::string dir = v.fd_path(fd);
    std::lock_guard<std::mutex> lock(g_cwd_lock);
    cwd() = std::move(dir);
  });
}

namespace {

int AA_SYSV bi_fchdir(int fd) { return change_directory(fd); }
int AA_SYSV bi_chdir(const char* path) {
  return done([&](vfs::Vfs& v) {
    std::string dir = v.resolve(absolute(path));
    if (v.stat(dir).type != NodeType::kDirectory) throw VfsError{kENOTDIR, dir};
    std::lock_guard<std::mutex> lock(g_cwd_lock);
    cwd() = std::move(dir);
  });
}
char* AA_SYSV bi_getcwd(char* buf, size_t size) {
  const std::string dir = current_directory();
  if (!buf) {  // bionic allocates when buf is null (size 0: as large as needed)
    const size_t n = size ? size : dir.size() + 1;
    if (dir.size() + 1 > n) return set_errno(kERANGE), nullptr;
    buf = static_cast<char*>(allocate(n));
    if (!buf) return nullptr;
  } else if (size == 0) {
    return set_errno(kEINVAL), nullptr;
  } else if (dir.size() + 1 > size) {
    return set_errno(kERANGE), nullptr;
  }
  std::memcpy(buf, dir.c_str(), dir.size() + 1);
  return buf;
}
char* AA_SYSV bi_getcwd_chk(char* buf, size_t size, size_t buf_size) {
  check_access("getcwd", "write into", size, buf_size);
  return bi_getcwd(buf, size);
}

// --- Attributes --------------------------------------------------------------------------------------

int AA_SYSV bi_fstat(int fd, LinuxStat* out) {
  return done([&](vfs::Vfs& v) { fill(out, stat_of(v, fd)); });
}
int AA_SYSV bi_stat(const char* path, LinuxStat* out) { return stat_at(kAtFdCwd, path, out, 0); }
int AA_SYSV bi_lstat(const char* path, LinuxStat* out) { return stat_at(kAtFdCwd, path, out, kAtSymlinkNoFollow); }
int AA_SYSV bi_fstatat(int dirfd, const char* path, LinuxStat* out, int flags) { return stat_at(dirfd, path, out, flags); }

// statx (linux/stat.h): the basic statistics; no birth time.
struct LinuxStatx {
  uint32_t mask, blksize;
  uint64_t attributes;
  uint32_t nlink, uid, gid;
  uint16_t mode, spare0;
  uint64_t ino, size, blocks, attributes_mask;
  struct Time {
    int64_t sec;
    uint32_t nsec;
    int32_t reserved;
  } atime, btime, ctime, mtime;
  uint32_t rdev_major, rdev_minor, dev_major, dev_minor;
  uint64_t rest[14];
};
static_assert(sizeof(LinuxStatx) == 256);
int AA_SYSV bi_statx(int dirfd, const char* path, int flags, unsigned mask, LinuxStatx* out) {
  constexpr int kSyncType = 0x6000;  // AT_STATX_FORCE_SYNC | AT_STATX_DONT_SYNC
  constexpr unsigned kReserved = 0x80000000, kBasicStats = 0x7ff;
  if ((mask & kReserved) || (flags & kSyncType) == kSyncType) return fail(kEINVAL);
  LinuxStat s;
  if (stat_at(dirfd, path, &s, flags & ~kSyncType)) return -1;
  *out = {};
  out->mask = kBasicStats;
  out->blksize = uint32_t(s.st_blksize);
  out->nlink = uint32_t(s.st_nlink);
  out->uid = s.st_uid;
  out->gid = s.st_gid;
  out->mode = uint16_t(s.st_mode);
  out->ino = s.st_ino;
  out->size = uint64_t(s.st_size);
  out->blocks = uint64_t(s.st_blocks);
  out->atime = {s.st_atime, uint32_t(s.st_atime_nsec), 0};
  out->ctime = {s.st_ctime, uint32_t(s.st_ctime_nsec), 0};
  out->mtime = {s.st_mtime, uint32_t(s.st_mtime_nsec), 0};
  out->dev_major = uint32_t((s.st_dev >> 8) & 0xfff);  // sys/sysmacros.h
  out->dev_minor = uint32_t((s.st_dev & 0xff) | ((s.st_dev >> 12) & 0xfff00));
  return 0;
}

// access: whether the file exists, and is on a file system that can be written for W_OK. The VFS keeps
// no execution bit: a program an application has unpacked and made executable passes X_OK.
int AA_SYSV bi_faccessat(int dirfd, const char* path, int mode, int flags) {
  constexpr int kAny = 7, kWrite = 2;
  if ((mode & ~kAny) || flags) return fail(kEINVAL);
  return done([&](vfs::Vfs& v) {
    const std::string p = absolute_at(v, dirfd, path);
    v.stat(p);
    if ((mode & kWrite) && !v.writable(p)) throw VfsError{kEACCES, p};
  });
}
int AA_SYSV bi_access(const char* path, int mode) { return bi_faccessat(kAtFdCwd, path, mode, 0); }

int AA_SYSV bi_fchmodat(int dirfd, const char* path, uint32_t mode, int flags) {
  if (flags & ~kAtSymlinkNoFollow) return fail(kEINVAL);
  return done([&](vfs::Vfs& v) {
    const std::string p = absolute_at(v, dirfd, path);
    // Linux changes no link's mode.
    if (flags && v.stat(p, false).type == NodeType::kSymlink) throw VfsError{vfs::kEOPNOTSUPP, p};
    v.chmod(p, mode);
  });
}
int AA_SYSV bi_chmod(const char* path, uint32_t mode) { return bi_fchmodat(kAtFdCwd, path, mode, 0); }
int AA_SYSV bi_lchmod(const char* path, uint32_t mode) { return bi_fchmodat(kAtFdCwd, path, mode, kAtSymlinkNoFollow); }
int AA_SYSV bi_fchmod(int fd, uint32_t mode) {
  if (is_std(fd)) return fail(kEPERM);
  return done([&](vfs::Vfs& v) { v.fchmod(fd, mode); });
}

// chown: an application owns its files and may give them to nobody else (EPERM without CAP_CHOWN);
// -1 keeps the owner or the group.
void check_owner(const vfs::VStat& s, uint32_t uid, uint32_t gid) {
  constexpr uint32_t kSame = ~0u;
  if ((uid != kSame && uid != s.uid) || (gid != kSame && gid != s.gid)) throw VfsError{kEPERM, "chown"};
}
int AA_SYSV bi_fchown(int fd, uint32_t uid, uint32_t gid) {
  return done([&](vfs::Vfs& v) {
    const vfs::VStat s = stat_of(v, fd);
    if ((s.type == NodeType::kFile || s.type == NodeType::kDirectory) && v.fd_path(fd).starts_with('/') &&
        !v.writable(v.fd_path(fd))) {
      throw VfsError{vfs::kEROFS, "fchown"};
    }
    check_owner(s, uid, gid);
  });
}
int AA_SYSV bi_fchownat(int dirfd, const char* path, uint32_t uid, uint32_t gid, int flags) {
  if (flags & ~(kAtSymlinkNoFollow | kAtEmptyPath)) return fail(kEINVAL);
  if ((flags & kAtEmptyPath) && path && !*path && dirfd != kAtFdCwd) return bi_fchown(dirfd, uid, gid);
  return done([&](vfs::Vfs& v) {
    const vfs::VStat s = stat_named(v, dirfd, path, flags);
    if (!v.writable(*path ? absolute_at(v, dirfd, path) : current_directory())) throw VfsError{vfs::kEROFS, path};
    check_owner(s, uid, gid);
  });
}
int AA_SYSV bi_chown(const char* path, uint32_t uid, uint32_t gid) { return bi_fchownat(kAtFdCwd, path, uid, gid, 0); }
int AA_SYSV bi_lchown(const char* path, uint32_t uid, uint32_t gid) {
  return bi_fchownat(kAtFdCwd, path, uid, gid, kAtSymlinkNoFollow);
}

// utimensat (do_utimes): two struct timespec, the access time (not kept) and the modification time;
// UTIME_NOW and UTIME_OMIT in tv_nsec. A null path: the file `dirfd` is open on.
int AA_SYSV bi_utimensat(int dirfd, const char* path, const int64_t* times, int flags) {
  constexpr int64_t kNow = 0x3fffffff, kOmit = 0x3ffffffe;
  if (times) {
    for (int64_t nsec : {times[1], times[3]}) {
      if (nsec != kNow && nsec != kOmit && (nsec < 0 || nsec > 999999999)) return fail(kEINVAL);
    }
    if (times[1] == kOmit && times[3] == kOmit) return 0;  // nothing to do, not even a look at the path
  }
  if (flags & ~(kAtSymlinkNoFollow | kAtEmptyPath)) return fail(kEINVAL);
  std::optional<int64_t> modified;
  if (!times || times[3] == kNow) modified = clock::unix_millis() / 1000;
  else if (times[3] != kOmit) modified = times[2];
  const bool descriptor = dirfd != kAtFdCwd && (!path || (!*path && (flags & kAtEmptyPath)));
  if (!path && descriptor && flags) return fail(kEINVAL);
  return done([&](vfs::Vfs& v) {
    if (descriptor) {
      const NodeType type = stat_of(v, dirfd).type;
      if ((type != NodeType::kFile && type != NodeType::kDirectory) || !v.fd_path(dirfd).starts_with('/')) return;
    }
    const std::string p = descriptor ? v.fd_path(dirfd) : absolute_at(v, dirfd, path);
    const bool follow = !(flags & kAtSymlinkNoFollow);
    v.stat(p, follow);
    if (modified) v.set_mtime(p, *modified, follow);
  });
}
int AA_SYSV bi_futimens(int fd, const int64_t* times) { return bi_utimensat(fd, nullptr, times, 0); }

// utimes and the like: microseconds, checked first (bionic's timeval_to_timespec).
bool nanoseconds(const int64_t* us, int64_t* ns) {
  for (int i = 0; i < 2; ++i) {
    if (us[2 * i + 1] < 0 || us[2 * i + 1] >= 1000000) return set_errno(kEINVAL), false;
    ns[2 * i] = us[2 * i], ns[2 * i + 1] = us[2 * i + 1] * 1000;
  }
  return true;
}
int set_times(int dirfd, const char* path, const int64_t* times, int flags) {
  int64_t ns[4];
  if (times && !nanoseconds(times, ns)) return -1;
  return bi_utimensat(dirfd, path, times ? ns : nullptr, flags);
}
int AA_SYSV bi_utimes(const char* path, const int64_t* times) { return set_times(kAtFdCwd, path, times, 0); }
int AA_SYSV bi_lutimes(const char* path, const int64_t* times) { return set_times(kAtFdCwd, path, times, kAtSymlinkNoFollow); }
int AA_SYSV bi_futimes(int fd, const int64_t* times) { return set_times(fd, nullptr, times, 0); }
int AA_SYSV bi_futimesat(int dirfd, const char* path, const int64_t* times) { return set_times(dirfd, path, times, 0); }
int AA_SYSV bi_utime(const char* path, const int64_t* times) {  // struct utimbuf: actime, modtime
  const int64_t ns[4] = {times ? times[0] : 0, 0, times ? times[1] : 0, 0};
  return bi_utimensat(kAtFdCwd, path, times ? ns : nullptr, 0);
}

// --- Names: creating, removing, renaming -----------------------------------------------------------

int AA_SYSV bi_unlinkat(int dirfd, const char* path, int flags) {
  if (flags & ~kAtRemoveDir) return fail(kEINVAL);
  return done([&](vfs::Vfs& v) {
    const std::string p = absolute_at(v, dirfd, path);
    if (flags & kAtRemoveDir) v.rmdir(p);
    else v.unlink(p);
  });
}
int AA_SYSV bi_unlink(const char* path) { return bi_unlinkat(kAtFdCwd, path, 0); }
int AA_SYSV bi_rmdir(const char* path) { return bi_unlinkat(kAtFdCwd, path, kAtRemoveDir); }
int AA_SYSV bi_remove(const char* path) {
  LinuxStat s;
  if (stat_at(kAtFdCwd, path, &s, kAtSymlinkNoFollow)) return -1;
  return bi_unlinkat(kAtFdCwd, path, (s.st_mode & 0170000) == 0040000 ? kAtRemoveDir : 0);
}
int AA_SYSV bi_mkdirat(int dirfd, const char* path, uint32_t mode) {
  return done([&](vfs::Vfs& v) { v.mkdir(absolute_at(v, dirfd, path), mode); });
}
int AA_SYSV bi_mkdir(const char* path, uint32_t mode) { return bi_mkdirat(kAtFdCwd, path, mode); }

// RENAME_EXCHANGE: by way of a third name beside the first, put back if a step fails.
void exchange(vfs::Vfs& v, const std::string& a, const std::string& b) {
  v.stat(a, false), v.stat(b, false);
  if (v.resolve(a, false) == v.resolve(b, false)) return;
  if (b.starts_with(a + "/") || a.starts_with(b + "/")) throw VfsError{kEINVAL, b};
  std::string aside;
  for (int i = 0; aside.empty() || v.exists(aside); ++i) aside = a + ".exchange" + std::to_string(i);
  v.rename(a, aside);
  try {
    v.rename(b, a);
  } catch (const VfsError&) {
    v.rename(aside, a);
    throw;
  }
  try {
    v.rename(aside, b);
  } catch (const VfsError&) {
    v.rename(a, b);
    v.rename(aside, a);
    throw;
  }
}
int AA_SYSV bi_renameat2(int from_fd, const char* from, int to_fd, const char* to, unsigned flags) {
  constexpr unsigned kNoReplace = 1, kExchange = 2, kWhiteout = 4;
  if ((flags & ~7u) || ((flags & kExchange) && (flags & (kNoReplace | kWhiteout)))) return fail(kEINVAL);
  if (flags & kWhiteout) return fail(kEPERM);  // a device node: privileged
  return done([&](vfs::Vfs& v) {
    const std::string a = absolute_at(v, from_fd, from), b = absolute_at(v, to_fd, to);
    if (flags & kExchange) return exchange(v, a, b);
    if (flags & kNoReplace) {
      v.stat(a, false);
      bool taken = true;
      try {
        v.stat(b, false);
      } catch (const VfsError& e) {
        if (e.err != kENOENT) throw;
        taken = false;
      }
      if (taken) throw VfsError{kEEXIST, b};
    }
    v.rename(a, b);
  });
}
int AA_SYSV bi_renameat(int from_fd, const char* from, int to_fd, const char* to) {
  return bi_renameat2(from_fd, from, to_fd, to, 0);
}
int AA_SYSV bi_rename(const char* from, const char* to) { return bi_renameat2(kAtFdCwd, from, kAtFdCwd, to, 0); }

int AA_SYSV bi_linkat(int from_fd, const char* from, int to_fd, const char* to, int flags) {
  if (flags & ~(kAtSymlinkFollow | kAtEmptyPath)) return fail(kEINVAL);
  return done([&](vfs::Vfs& v) {
    std::string a = absolute_at(v, from_fd, from);
    if (flags & kAtSymlinkFollow) a = v.resolve(a);
    v.link(a, absolute_at(v, to_fd, to));
  });
}
int AA_SYSV bi_link(const char* from, const char* to) { return bi_linkat(kAtFdCwd, from, kAtFdCwd, to, 0); }
int AA_SYSV bi_symlinkat(const char* target, int dirfd, const char* path) {
  if (!target) return fail(kEFAULT);
  return done([&](vfs::Vfs& v) { v.symlink(target, absolute_at(v, dirfd, path)); });
}
int AA_SYSV bi_symlink(const char* target, const char* path) { return bi_symlinkat(target, kAtFdCwd, path); }
int64_t AA_SYSV bi_readlinkat(int dirfd, const char* path, char* buf, size_t size) {
  if (int(size) <= 0) return fail(kEINVAL);
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) {
    const std::string target = v.readlink(absolute_at(v, dirfd, path));
    const size_t n = std::min(target.size(), size);  // not terminated, as readlink(2)
    std::memcpy(buf, target.data(), n);
    return int64_t(n);
  });
}
int64_t AA_SYSV bi_readlink(const char* path, char* buf, size_t size) { return bi_readlinkat(kAtFdCwd, path, buf, size); }
void check_buffer(const char* function, size_t size, size_t buf_size) {
  check_count(function, "size", size);
  check_access(function, "write into", size, buf_size);
}
int64_t AA_SYSV bi_readlink_chk(const char* path, char* buf, size_t size, size_t buf_size) {
  check_buffer("readlink", size, buf_size);
  return bi_readlink(path, buf, size);
}
int64_t AA_SYSV bi_readlinkat_chk(int dirfd, const char* path, char* buf, size_t size, size_t buf_size) {
  check_buffer("readlinkat", size, buf_size);
  return bi_readlinkat(dirfd, path, buf, size);
}

// mknod: a regular file or a FIFO; devices need privileges (EPERM).
int AA_SYSV bi_mknodat(int dirfd, const char* path, uint32_t mode, uint64_t) {
  constexpr uint32_t kIfmt = 0170000, kIfreg = 0100000, kIfifo = 0010000, kIfchr = 0020000, kIfblk = 0060000, kIfdir = 0040000,
                     kIfsock = 0140000;
  switch (mode & kIfmt) {
    case 0: case kIfreg: {
      const int fd = open_at(dirfd, path, vfs::kO_WRONLY | vfs::kO_CREAT | vfs::kO_EXCL, mode & 07777);
      return fd < 0 ? -1 : fd_close(fd);
    }
    case kIfifo: {
      // The node's identity: the libcore's, whose open waits for the other end (Process::open_fifo).
      const std::string identity = process().new_fifo ? process().new_fifo() : "fifo";
      return done([&](vfs::Vfs& v) { v.mknod(absolute_at(v, dirfd, path), NodeType::kFifo, identity); });
    }
    case kIfchr: case kIfblk: case kIfdir: case kIfsock: return fail(kEPERM);
    default: return fail(kEINVAL);
  }
}
int AA_SYSV bi_mknod(const char* path, uint32_t mode, uint64_t device) { return bi_mknodat(kAtFdCwd, path, mode, device); }
int AA_SYSV bi_mkfifoat(int dirfd, const char* path, uint32_t mode) {
  return bi_mknodat(dirfd, path, (mode & ~0170000u) | 0010000, 0);
}
int AA_SYSV bi_mkfifo(const char* path, uint32_t mode) { return bi_mkfifoat(kAtFdCwd, path, mode); }

int AA_SYSV bi_truncate(const char* path, int64_t size) {
  if (size < 0) return fail(kEINVAL);
  return done([&](vfs::Vfs& v) {
    const int32_t fd = v.open(absolute(path), vfs::kO_WRONLY, 0);
    try {
      v.ftruncate(fd, uint64_t(size));
    } catch (...) {
      v.close(fd);
      throw;
    }
    v.close(fd);
  });
}

// realpath: every link resolved, the file must exist; a buffer of PATH_MAX (4096) or malloc'ed.
char* AA_SYSV bi_realpath(const char* path, char* resolved) {
  if (!path) return set_errno(kEINVAL), nullptr;
  const std::string out = on_vfs<std::string>(std::string(), [&](vfs::Vfs& v) {
    std::string r = v.resolve(absolute(path), true);
    v.stat(r, false);
    return r;
  });
  if (out.empty()) return nullptr;
  if (out.size() >= 4096) return set_errno(kENAMETOOLONG), nullptr;
  char* buf = resolved ? resolved : static_cast<char*>(allocate(out.size() + 1));
  if (buf) std::memcpy(buf, out.c_str(), out.size() + 1);
  return buf;
}

// --- Extended attributes (sys/xattr.h) --------------------------------------------------------------

// The file an attribute function names: a path (its link itself for the l forms) or a descriptor.
struct Named {
  int fd = -1;
  const char* path = nullptr;
  bool follow = true;
};
// Its path in the VFS; nullopt for what holds no attribute: a link, a socket, a pipe, shared memory.
std::optional<std::string> holder(vfs::Vfs& v, const Named& n) {
  if (n.path || n.fd == -1) {
    const std::string p = absolute(n.path);
    const NodeType type = v.stat(p, n.follow).type;
    if (type == NodeType::kFile || type == NodeType::kDirectory) return p;
    return std::nullopt;
  }
  const NodeType type = stat_of(v, n.fd).type;
  if ((type != NodeType::kFile && type != NodeType::kDirectory) || !v.fd_path(n.fd).starts_with('/')) return std::nullopt;
  return v.fd_path(n.fd);
}
std::string attribute_name(const char* name) {
  if (!name) throw VfsError{kEFAULT, "xattr"};
  const size_t n = std::strlen(name);
  if (n == 0 || n > 255) throw VfsError{kERANGE, "xattr"};
  return name;
}
int64_t give(const std::vector<uint8_t>& value, void* buf, size_t size) {  // size 0: only its length
  if (size && value.size() > size) throw VfsError{kERANGE, "xattr"};
  if (size && !value.empty()) std::memcpy(buf, value.data(), value.size());
  return int64_t(value.size());
}
int64_t get_attribute(const Named& n, const char* name, void* value, size_t size) {
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) {
    const std::string attribute = attribute_name(name);
    const auto p = holder(v, n);
    if (!p) throw VfsError{vfs::kENODATA, attribute};
    return give(v.getxattr(*p, attribute), value, size);
  });
}
int64_t list_attributes(const Named& n, char* list, size_t size) {
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) {
    std::vector<uint8_t> all;
    if (const auto p = holder(v, n)) {
      for (const std::string& name : v.listxattr(*p)) all.insert(all.end(), name.c_str(), name.c_str() + name.size() + 1);
    }
    return give(all, list, size);
  });
}
int set_attribute(const Named& n, const char* name, const void* value, size_t size, int flags) {
  if (flags & ~3) return fail(kEINVAL);
  if (size > 65536) return fail(vfs::kE2BIG);
  return done([&](vfs::Vfs& v) {
    const std::string attribute = attribute_name(name);
    const auto p = holder(v, n);
    if (!p) throw VfsError{kEPERM, attribute};
    v.setxattr(*p, attribute, {static_cast<const uint8_t*>(value), size}, flags);
  });
}
int remove_attribute(const Named& n, const char* name) {
  return done([&](vfs::Vfs& v) {
    const std::string attribute = attribute_name(name);
    const auto p = holder(v, n);
    if (!p) throw VfsError{kEPERM, attribute};
    v.removexattr(*p, attribute);
  });
}
int64_t AA_SYSV bi_getxattr(const char* p, const char* name, void* value, size_t size) { return get_attribute({-1, p}, name, value, size); }
int64_t AA_SYSV bi_lgetxattr(const char* p, const char* name, void* value, size_t size) {
  return get_attribute({-1, p, false}, name, value, size);
}
int64_t AA_SYSV bi_fgetxattr(int fd, const char* name, void* value, size_t size) {
  return fd < 0 ? fail(kEBADF) : get_attribute({fd}, name, value, size);
}
int64_t AA_SYSV bi_listxattr(const char* p, char* list, size_t size) { return list_attributes({-1, p}, list, size); }
int64_t AA_SYSV bi_llistxattr(const char* p, char* list, size_t size) { return list_attributes({-1, p, false}, list, size); }
int64_t AA_SYSV bi_flistxattr(int fd, char* list, size_t size) { return fd < 0 ? fail(kEBADF) : list_attributes({fd}, list, size); }
int AA_SYSV bi_setxattr(const char* p, const char* name, const void* value, size_t size, int flags) {
  return set_attribute({-1, p}, name, value, size, flags);
}
int AA_SYSV bi_lsetxattr(const char* p, const char* name, const void* value, size_t size, int flags) {
  return set_attribute({-1, p, false}, name, value, size, flags);
}
int AA_SYSV bi_fsetxattr(int fd, const char* name, const void* value, size_t size, int flags) {
  return fd < 0 ? fail(kEBADF) : set_attribute({fd}, name, value, size, flags);
}
int AA_SYSV bi_removexattr(const char* p, const char* name) { return remove_attribute({-1, p}, name); }
int AA_SYSV bi_lremovexattr(const char* p, const char* name) { return remove_attribute({-1, p, false}, name); }
int AA_SYSV bi_fremovexattr(int fd, const char* name) { return fd < 0 ? fail(kEBADF) : remove_attribute({fd}, name); }

// --- What the file systems are ------------------------------------------------------------------------

// pathconf and statvfs as on Android's /data (f2fs): 4096-byte blocks, names of 255 bytes. The
// capacities are the libcore's fixed ones (Os.statvfs); read-only outside the writable areas.
long pathconf_value(int name) {
  switch (name) {
    case 0: return 64;     // _PC_FILESIZEBITS
    case 1: return 127;    // _PC_LINK_MAX (LINK_MAX)
    case 2: case 3: return 255;  // _PC_MAX_CANON, _PC_MAX_INPUT
    case 4: return 255;    // _PC_NAME_MAX
    case 5: return 4096;   // _PC_PATH_MAX
    case 6: return 4096;   // _PC_PIPE_BUF
    case 7: return 1;      // _PC_2_SYMLINKS
    case 8: case 12: return 4096;  // _PC_ALLOC_SIZE_MIN, _PC_REC_XFER_ALIGN
    case 11: return 4096;  // _PC_REC_MIN_XFER_SIZE
    case 14: return 1;     // _PC_CHOWN_RESTRICTED
    case 15: return 1;     // _PC_NO_TRUNC
    case 16: return 0;     // _PC_VDISABLE
    case 9: case 10: case 13: case 17: case 18: case 19: return -1;
    default: return fail(kEINVAL);
  }
}
int64_t AA_SYSV bi_pathconf(const char* path, int name) {
  if (on_vfs(-1, [&](vfs::Vfs& v) { v.stat(absolute(path), true); return 0; }) != 0) return -1;
  return pathconf_value(name);
}
int64_t AA_SYSV bi_fpathconf(int, int name) { return pathconf_value(name); }
struct LinuxStatvfs {
  uint64_t f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail, f_fsid, f_flag, f_namemax;
  uint32_t reserved[6];
};
static_assert(sizeof(LinuxStatvfs) == 112);
void fill_statvfs(LinuxStatvfs* out, bool writable) {
  *out = LinuxStatvfs{4096, 4096, uint64_t(1) << 22, uint64_t(1) << 21, uint64_t(1) << 21, uint64_t(1) << 20,
                      uint64_t(1) << 19, uint64_t(1) << 19, 0, writable ? 0u : 1u, 255, {}};
}
int AA_SYSV bi_statvfs(const char* path, LinuxStatvfs* out) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    std::string p = absolute(path);
    v.stat(p, true);
    fill_statvfs(out, v.writable(p));
    return 0;
  });
}
int AA_SYSV bi_fstatvfs(int fd, LinuxStatvfs* out) {
  if (is_std(fd)) return fill_statvfs(out, false), 0;
  return on_vfs(-1, [&](vfs::Vfs& v) {
    fill_statvfs(out, v.writable(v.fd_path(fd)));
    return 0;
  });
}
// statfs/fstatfs (bionic's x86_64 struct statfs, 120 bytes): the sizes statvfs reports, on an
// ext4 file system (EXT4_SUPER_MAGIC, as /data and the image's partitions of a device),
// ST_RDONLY for a read-only area.
struct LinuxStatfs {
  uint64_t f_type, f_bsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree;
  int32_t f_fsid[2];
  uint64_t f_namelen, f_frsize, f_flags, f_spare[4];
};
static_assert(sizeof(LinuxStatfs) == 120);
void fill_statfs(LinuxStatfs* out, bool writable) {
  LinuxStatvfs v;
  fill_statvfs(&v, writable);
  *out = LinuxStatfs{0xEF53, v.f_bsize, v.f_blocks, v.f_bfree, v.f_bavail, v.f_files, v.f_ffree, {0, 0},
                     v.f_namemax, v.f_frsize, v.f_flag, {}};
}
int AA_SYSV bi_statfs(const char* path, LinuxStatfs* out) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    std::string p = absolute(path);
    v.stat(p, true);
    fill_statfs(out, v.writable(p));
    return 0;
  });
}
int AA_SYSV bi_fstatfs(int fd, LinuxStatfs* out) {
  if (is_std(fd)) return fill_statfs(out, false), 0;
  return on_vfs(-1, [&](vfs::Vfs& v) {
    fill_statfs(out, v.writable(v.fd_path(fd)));
    return 0;
  });
}

// mount and umount: an application has no CAP_SYS_ADMIN (EPERM).
int AA_SYSV bi_mount(const char*, const char*, const char*, unsigned long, const void*) { return fail(kEPERM); }
int AA_SYSV bi_umount(const char*) { return fail(kEPERM); }
int AA_SYSV bi_umount2(const char*, int) { return fail(kEPERM); }

}  // namespace

int fd_unlink(const char* path) { return bi_unlink(path); }
int make_directory(const char* path, uint32_t mode) { return bi_mkdir(path, mode); }

void add_paths(Table& t) {
  t["stat"] = t["stat64"] = addr(&bi_stat);
  t["lstat"] = t["lstat64"] = addr(&bi_lstat);
  t["fstat"] = t["fstat64"] = addr(&bi_fstat);
  t["fstatat"] = t["fstatat64"] = addr(&bi_fstatat);
  t["statx"] = addr(&bi_statx);
  t["access"] = addr(&bi_access);
  t["faccessat"] = addr(&bi_faccessat);
  t["chdir"] = addr(&bi_chdir);
  t["fchdir"] = addr(&bi_fchdir);
  t["getcwd"] = addr(&bi_getcwd);
  t["__getcwd_chk"] = addr(&bi_getcwd_chk);
  t["chmod"] = addr(&bi_chmod);
  t["lchmod"] = addr(&bi_lchmod);
  t["fchmod"] = addr(&bi_fchmod);
  t["fchmodat"] = addr(&bi_fchmodat);
  t["chown"] = addr(&bi_chown);
  t["lchown"] = addr(&bi_lchown);
  t["fchown"] = addr(&bi_fchown);
  t["fchownat"] = addr(&bi_fchownat);
  t["utimensat"] = addr(&bi_utimensat);
  t["futimens"] = addr(&bi_futimens);
  t["utimes"] = addr(&bi_utimes);
  t["lutimes"] = addr(&bi_lutimes);
  t["futimes"] = addr(&bi_futimes);
  t["futimesat"] = addr(&bi_futimesat);
  t["utime"] = addr(&bi_utime);
  t["unlink"] = addr(&bi_unlink);
  t["unlinkat"] = addr(&bi_unlinkat);
  t["rmdir"] = addr(&bi_rmdir);
  t["remove"] = addr(&bi_remove);
  t["mkdir"] = addr(&bi_mkdir);
  t["mkdirat"] = addr(&bi_mkdirat);
  t["rename"] = addr(&bi_rename);
  t["renameat"] = addr(&bi_renameat);
  t["renameat2"] = addr(&bi_renameat2);
  t["link"] = addr(&bi_link);
  t["linkat"] = addr(&bi_linkat);
  t["symlink"] = addr(&bi_symlink);
  t["symlinkat"] = addr(&bi_symlinkat);
  t["readlink"] = addr(&bi_readlink);
  t["readlinkat"] = addr(&bi_readlinkat);
  t["__readlink_chk"] = addr(&bi_readlink_chk);
  t["__readlinkat_chk"] = addr(&bi_readlinkat_chk);
  t["mknod"] = addr(&bi_mknod);
  t["mknodat"] = addr(&bi_mknodat);
  t["mkfifo"] = addr(&bi_mkfifo);
  t["mkfifoat"] = addr(&bi_mkfifoat);
  t["truncate"] = t["truncate64"] = addr(&bi_truncate);
  t["realpath"] = addr(&bi_realpath);
  t["getxattr"] = addr(&bi_getxattr);
  t["lgetxattr"] = addr(&bi_lgetxattr);
  t["fgetxattr"] = addr(&bi_fgetxattr);
  t["listxattr"] = addr(&bi_listxattr);
  t["llistxattr"] = addr(&bi_llistxattr);
  t["flistxattr"] = addr(&bi_flistxattr);
  t["setxattr"] = addr(&bi_setxattr);
  t["lsetxattr"] = addr(&bi_lsetxattr);
  t["fsetxattr"] = addr(&bi_fsetxattr);
  t["removexattr"] = addr(&bi_removexattr);
  t["lremovexattr"] = addr(&bi_lremovexattr);
  t["fremovexattr"] = addr(&bi_fremovexattr);
  t["pathconf"] = addr(&bi_pathconf);
  t["fpathconf"] = addr(&bi_fpathconf);
  t["statvfs"] = t["statvfs64"] = addr(&bi_statvfs);
  t["fstatvfs"] = t["fstatvfs64"] = addr(&bi_fstatvfs);
  t["statfs"] = t["statfs64"] = addr(&bi_statfs);
  t["fstatfs"] = t["fstatfs64"] = addr(&bi_fstatfs);
  t["mount"] = addr(&bi_mount);
  t["umount"] = addr(&bi_umount);
  t["umount2"] = addr(&bi_umount2);
}

}  // namespace aa::bionic
