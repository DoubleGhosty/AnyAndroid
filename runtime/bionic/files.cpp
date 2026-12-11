// unistd.h, fcntl.h and sys/stat.h on the process's virtual file system (ADR-005): the
// descriptors are the VFS's, shared with the libcore (a descriptor Java opened is usable here and
// conversely). 0, 1 and 2 are the host's standard streams, as for the libcore
// (framework-bridge/libcore_files.cpp). Errors are the VFS's Linux errno values.

#include <io.h>

#include <cstdio>
#include <exception>
#include <mutex>
#include <string>

#include "bionic/internal.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

constexpr int kAtFdCwd = -100;
constexpr int kAtRemoveDir = 0x200;
constexpr int kAtSymlinkNoFollow = 0x100;
constexpr int kF_OK = 0, kW_OK = 2;
constexpr int kO_TMPFILE = 020000000 | 0200000;

// bionic's needs_mode (libc/bionic/open.cpp): O_CREAT, or O_TMPFILE, takes a mode argument.
bool needs_mode(int flags) { return (flags & vfs::kO_CREAT) == vfs::kO_CREAT || (flags & kO_TMPFILE) == kO_TMPFILE; }

std::mutex g_cwd_lock;
std::string& cwd() {
  static std::string dir = "/";
  return dir;
}

std::string absolute(const char* path) {
  std::lock_guard<std::mutex> lock(g_cwd_lock);
  return vfs::Vfs::normalize(path, cwd());
}

// Runs `f` on the VFS, under the process's lock (Process::locked); a VfsError becomes errno and
// `failure`. errno is set after the lock is released: it is the calling thread's.
template <typename R, typename F>
R on_vfs(R failure, F f) {
  vfs::Vfs* v = process().vfs;
  if (!v) {
    set_errno(kENOENT);
    return failure;
  }
  R result = failure;
  int err = 0;
  auto work = [&] {
    try {
      result = f(*v);
    } catch (const vfs::VfsError& e) {
      err = e.err;
    } catch (const std::exception&) {
      err = kEIO;
    }
  };
  if (process().locked) {
    process().locked(work);
  } else {
    work();
  }
  if (err) {
    set_errno(err);
    return failure;
  }
  return result;
}

// bionic's struct stat on x86_64 (sys/stat.h, __STAT64_BODY): 144 bytes.
struct LinuxStat {
  uint64_t st_dev, st_ino, st_nlink;
  uint32_t st_mode, st_uid, st_gid, pad0;
  uint64_t st_rdev;
  int64_t st_size, st_blksize, st_blocks;
  int64_t st_atime, st_atime_nsec, st_mtime, st_mtime_nsec, st_ctime, st_ctime_nsec;
  int64_t pad3[3];
};
static_assert(sizeof(LinuxStat) == 144);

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

bool is_std(int fd) { return fd >= 0 && fd <= 2; }
FILE* std_stream(int fd) { return fd == 1 ? stdout : fd == 2 ? stderr : nullptr; }

int AA_SYSV bi_open(const char* path, int flags, ...) {
  uint32_t mode = 0;
  if (needs_mode(flags)) {
    AA_SYSV_VA_START(ap, flags);
    mode = uint32_t(va_next_gp(AA_SYSV_VA_PTR(ap)));
    AA_SYSV_VA_END(ap);
  }
  return fd_open(path, flags, mode);
}

int AA_SYSV bi_open_2(const char* path, int flags) {
  if (needs_mode(flags)) fortify_fatal("open: called with O_CREAT/O_TMPFILE but no mode");
  return fd_open(path, flags, 0);
}

int AA_SYSV bi_openat(int dirfd, const char* path, int flags, ...) {
  uint32_t mode = 0;
  if (needs_mode(flags)) {
    AA_SYSV_VA_START(ap, flags);
    mode = uint32_t(va_next_gp(AA_SYSV_VA_PTR(ap)));
    AA_SYSV_VA_END(ap);
  }
  if (dirfd != kAtFdCwd && path && path[0] != '/') return fail(kEBADF);  // only AT_FDCWD for now
  return fd_open(path, flags, mode);
}

int AA_SYSV bi_creat(const char* path, uint32_t mode) {
  return fd_open(path, vfs::kO_CREAT | vfs::kO_WRONLY | vfs::kO_TRUNC, mode);
}

int64_t AA_SYSV bi_read(int fd, void* buf, size_t n) { return fd_read(fd, buf, n); }
int64_t AA_SYSV bi_write(int fd, const void* buf, size_t n) { return fd_write(fd, buf, n); }
int AA_SYSV bi_close(int fd) { return fd_close(fd); }
int64_t AA_SYSV bi_lseek(int fd, int64_t offset, int whence) { return fd_seek(fd, offset, whence); }

int64_t AA_SYSV bi_pread(int fd, void* buf, size_t n, int64_t offset) {
  if (offset < 0) return fail(kEINVAL);
  if (is_std(fd)) return fail(kESPIPE);
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) {
    return int64_t(v.pread(fd, {static_cast<uint8_t*>(buf), n}, uint64_t(offset)));
  });
}
int64_t AA_SYSV bi_pwrite(int fd, const void* buf, size_t n, int64_t offset) {
  if (offset < 0) return fail(kEINVAL);
  if (is_std(fd)) return fail(kESPIPE);
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) {
    return int64_t(v.pwrite(fd, {static_cast<const uint8_t*>(buf), n}, uint64_t(offset)));
  });
}

int AA_SYSV bi_fstat(int fd, LinuxStat* out) {
  if (is_std(fd)) {  // the host's standard streams, a character device as on a terminal
    vfs::VStat s;
    s.type = vfs::NodeType::kCharDevice;
    s.mode = 020620;
    s.ino = uint64_t(fd) + 1;
    fill(out, s);
    return 0;
  }
  return on_vfs(-1, [&](vfs::Vfs& v) {
    fill(out, v.fstat(fd));
    return 0;
  });
}
int AA_SYSV bi_stat(const char* path, LinuxStat* out) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    fill(out, v.stat(absolute(path), true));
    return 0;
  });
}
int AA_SYSV bi_lstat(const char* path, LinuxStat* out) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    fill(out, v.stat(absolute(path), false));
    return 0;
  });
}
int AA_SYSV bi_fstatat(int dirfd, const char* path, LinuxStat* out, int flags) {
  if (dirfd != kAtFdCwd && path && path[0] != '/') return fail(kEBADF);
  return (flags & kAtSymlinkNoFollow) ? bi_lstat(path, out) : bi_stat(path, out);
}

int AA_SYSV bi_access(const char* path, int mode) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    std::string p = absolute(path);
    v.stat(p, true);  // ENOENT
    if (mode != kF_OK && (mode & kW_OK) && !v.writable(p)) throw vfs::VfsError{kEACCES, p};
    return 0;
  });
}
int AA_SYSV bi_faccessat(int dirfd, const char* path, int mode, int) {
  if (dirfd != kAtFdCwd && path && path[0] != '/') return fail(kEBADF);
  return bi_access(path, mode);
}

int AA_SYSV bi_unlink(const char* path) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.unlink(absolute(path));
    return 0;
  });
}
int AA_SYSV bi_rmdir(const char* path) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.rmdir(absolute(path));
    return 0;
  });
}
int AA_SYSV bi_unlinkat(int dirfd, const char* path, int flags) {
  if (dirfd != kAtFdCwd && path && path[0] != '/') return fail(kEBADF);
  return (flags & kAtRemoveDir) ? bi_rmdir(path) : bi_unlink(path);
}
int AA_SYSV bi_remove(const char* path) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    std::string p = absolute(path);
    if (v.stat(p, false).type == vfs::NodeType::kDirectory) {
      v.rmdir(p);
    } else {
      v.unlink(p);
    }
    return 0;
  });
}
int AA_SYSV bi_mkdir(const char* path, uint32_t mode) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.mkdir(absolute(path), mode);
    return 0;
  });
}
int AA_SYSV bi_rename(const char* from, const char* to) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.rename(absolute(from), absolute(to));
    return 0;
  });
}
int64_t AA_SYSV bi_readlink(const char* path, char* buf, size_t size) {
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) {
    std::string target = v.readlink(absolute(path));
    size_t n = target.size() < size ? target.size() : size;  // not terminated, as readlink(2)
    std::memcpy(buf, target.data(), n);
    return int64_t(n);
  });
}

int AA_SYSV bi_fsync(int fd) {
  if (is_std(fd)) return 0;
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.fsync(fd);
    return 0;
  });
}
int AA_SYSV bi_ftruncate(int fd, int64_t size) {
  if (size < 0) return fail(kEINVAL);
  if (is_std(fd)) return fail(kEINVAL);
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.ftruncate(fd, uint64_t(size));
    return 0;
  });
}
int AA_SYSV bi_dup(int fd) {
  if (is_std(fd)) return fail(kEBADF);  // the host's streams are not VFS descriptors
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.dup(fd); });
}
int AA_SYSV bi_dup2(int fd, int newfd) {
  if (is_std(fd) || is_std(newfd)) return fail(kEBADF);
  if (fd == newfd) {  // dup2 of a descriptor onto itself: fd if it is open
    return on_vfs(-1, [&](vfs::Vfs& v) {
      if (!v.is_open(fd)) throw vfs::VfsError{kEBADF, "dup2"};
      return fd;
    });
  }
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.dup2(fd, newfd);
    return newfd;
  });
}
int AA_SYSV bi_isatty(int fd) {
  if (is_std(fd) && _isatty(fd)) return 1;
  bool open = is_std(fd) || on_vfs(false, [&](vfs::Vfs& v) { return v.is_open(fd); });
  set_errno(open ? kENOTTY : kEBADF);
  return 0;
}

char* AA_SYSV bi_getcwd(char* buf, size_t size) {
  std::string dir;
  {
    std::lock_guard<std::mutex> lock(g_cwd_lock);
    dir = cwd();
  }
  if (!buf) {  // bionic allocates when buf is null (size 0: as large as needed)
    size_t n = size ? size : dir.size() + 1;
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
int AA_SYSV bi_chdir(const char* path) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    std::string p = absolute(path);
    if (v.stat(p, true).type != vfs::NodeType::kDirectory) throw vfs::VfsError{kENOTDIR, p};
    std::lock_guard<std::mutex> lock(g_cwd_lock);
    cwd() = v.resolve(p);
    return 0;
  });
}

int64_t AA_SYSV bi_read_chk(int fd, void* buf, size_t n, size_t buf_size) {
  if (n > size_t(INT64_MAX)) fortify_fatal("read: count " + std::to_string(n) + " > SSIZE_MAX");
  if (n > buf_size) {
    fortify_fatal("read: prevented " + std::to_string(n) + "-byte write into " + std::to_string(buf_size) + "-byte buffer");
  }
  return fd_read(fd, buf, n);
}
int64_t AA_SYSV bi_write_chk(int fd, const void* buf, size_t n, size_t buf_size) {
  if (n > size_t(INT64_MAX)) fortify_fatal("write: count " + std::to_string(n) + " > SSIZE_MAX");
  if (n > buf_size) {
    fortify_fatal("write: prevented " + std::to_string(n) + "-byte read from " + std::to_string(buf_size) + "-byte buffer");
  }
  return fd_write(fd, buf, n);
}

}  // namespace

int fd_open(const char* path, int flags, uint32_t mode) {
  if (!path) return fail(kEFAULT);
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.open(absolute(path), flags, mode); });
}

int64_t fd_read(int fd, void* buf, size_t n) {
  if (fd == 0) return int64_t(std::fread(buf, 1, n, stdin));
  if (is_std(fd)) return fail(kEBADF);
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) { return int64_t(v.read(fd, {static_cast<uint8_t*>(buf), n})); });
}

int64_t fd_write(int fd, const void* buf, size_t n) {
  if (FILE* out = std_stream(fd)) {
    size_t done = std::fwrite(buf, 1, n, out);
    std::fflush(out);
    return int64_t(done);
  }
  if (fd == 0) return fail(kEBADF);
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) { return int64_t(v.write(fd, {static_cast<const uint8_t*>(buf), n})); });
}

int fd_close(int fd) {
  if (is_std(fd)) return 0;  // the host's standard streams stay open
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.close(fd);
    return 0;
  });
}

int64_t fd_seek(int fd, int64_t offset, int whence) {
  if (is_std(fd)) return fail(kESPIPE);
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) { return v.lseek(fd, offset, whence); });
}

void add_files(Table& t) {
  t["open"] = addr(&bi_open);
  t["open64"] = addr(&bi_open);
  t["__open_2"] = addr(&bi_open_2);
  t["openat"] = addr(&bi_openat);
  t["openat64"] = addr(&bi_openat);
  t["creat"] = addr(&bi_creat);
  t["creat64"] = addr(&bi_creat);
  t["read"] = addr(&bi_read);
  t["write"] = addr(&bi_write);
  t["close"] = addr(&bi_close);
  t["lseek"] = addr(&bi_lseek);
  t["lseek64"] = addr(&bi_lseek);
  t["pread"] = addr(&bi_pread);
  t["pread64"] = addr(&bi_pread);
  t["pwrite"] = addr(&bi_pwrite);
  t["pwrite64"] = addr(&bi_pwrite);
  t["fstat"] = addr(&bi_fstat);
  t["fstat64"] = addr(&bi_fstat);
  t["stat"] = addr(&bi_stat);
  t["stat64"] = addr(&bi_stat);
  t["lstat"] = addr(&bi_lstat);
  t["lstat64"] = addr(&bi_lstat);
  t["fstatat"] = addr(&bi_fstatat);
  t["fstatat64"] = addr(&bi_fstatat);
  t["access"] = addr(&bi_access);
  t["faccessat"] = addr(&bi_faccessat);
  t["unlink"] = addr(&bi_unlink);
  t["unlinkat"] = addr(&bi_unlinkat);
  t["rmdir"] = addr(&bi_rmdir);
  t["remove"] = addr(&bi_remove);
  t["mkdir"] = addr(&bi_mkdir);
  t["rename"] = addr(&bi_rename);
  t["readlink"] = addr(&bi_readlink);
  t["fsync"] = addr(&bi_fsync);
  t["fdatasync"] = addr(&bi_fsync);
  t["ftruncate"] = addr(&bi_ftruncate);
  t["ftruncate64"] = addr(&bi_ftruncate);
  t["dup"] = addr(&bi_dup);
  t["dup2"] = addr(&bi_dup2);
  t["isatty"] = addr(&bi_isatty);
  t["getcwd"] = addr(&bi_getcwd);
  t["chdir"] = addr(&bi_chdir);
  t["__read_chk"] = addr(&bi_read_chk);
  t["__write_chk"] = addr(&bi_write_chk);
}

}  // namespace aa::bionic
