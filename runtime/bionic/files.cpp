// unistd.h, fcntl.h and sys/stat.h on the process's virtual file system (ADR-005): the
// descriptors are the VFS's, shared with the libcore (a descriptor Java opened is usable here and
// conversely). 0, 1 and 2 are the host's standard streams, as for the libcore
// (framework-bridge/libcore_files.cpp). Errors are the VFS's Linux errno values.

#include <windows.h>
#include <bcrypt.h>
#include <io.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>

#include <algorithm>
#include <span>
#include <vector>
#include "common/clock.h"
#include "bionic/internal.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

constexpr int kAtFdCwd = -100;
constexpr int kAtRemoveDir = 0x200;
constexpr int kAtSymlinkNoFollow = 0x100;
constexpr int kF_OK = 0, kW_OK = 2;
constexpr int kO_TMPFILE = 020000000 | 0200000;

int AA_SYSV bi_fcntl(int fd, int cmd, ...);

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

int AA_SYSV bi_openat_2(int dirfd, const char* path, int flags) {
  if (needs_mode(flags)) fortify_fatal("open: called with O_CREAT/O_TMPFILE but no mode");
  if (dirfd != kAtFdCwd && path && path[0] != '/') return fail(kEBADF);  // only AT_FDCWD, as openat
  return fd_open(path, flags, 0);
}

// fdsan (android/fdsan.h, API 29): the owner tags of descriptors are not checked here (the
// level of a process that has not enabled it: ANDROID_FDSAN_ERROR_LEVEL_DISABLED).
void AA_SYSV bi_fdsan_exchange_owner_tag(int, uint64_t, uint64_t) {}
int AA_SYSV bi_fdsan_close_with_tag(int fd, uint64_t) { return fd_close(fd); }
uint64_t AA_SYSV bi_fdsan_get_owner_tag(int) { return 0; }
// android_fdsan_create_owner_tag: the type in the top byte, the tag below (bionic's fdsan.cpp).
uint64_t AA_SYSV bi_fdsan_create_owner_tag(int type, uint64_t tag) {
  return (uint64_t(uint8_t(type)) << 56) | (tag & ((uint64_t(1) << 56) - 1));
}
int AA_SYSV bi_fdsan_get_error_level() { return 0; }
int AA_SYSV bi_fdsan_set_error_level(int) { return 0; }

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
// The mask is shared with Java's Os.umask; as there, the VFS keeps its own permissions.
unsigned AA_SYSV bi_umask(unsigned mask) { return exchange_umask(mask); }

// exec: this process cannot become another program (one Windows process, ADR-003) and has no
// children to do it in (fork: ENOSYS). A file that cannot be run gets execve's error, any other
// ENOSYS, as posix_spawn.
int AA_SYSV bi_execve(const char* path, char* const*, char* const*) {
  return on_vfs(-1, [&](vfs::Vfs& v) -> int {
    if (!path) throw vfs::VfsError{kEFAULT, "execve"};
    const std::string p = absolute(path);
    if (v.stat(p, true).type != vfs::NodeType::kFile) throw vfs::VfsError{kEACCES, p};
    throw vfs::VfsError{kENOSYS, p};
  });
}
int AA_SYSV bi_execv(const char* path, char* const* argv) { return bi_execve(path, argv, nullptr); }
// execvpe (exec.cpp): a name without '/' is looked for in PATH.
int AA_SYSV bi_execvpe(const char* name, char* const* argv, char* const* envp) {
  if (!name || !*name) return fail(kENOENT);
  if (std::strchr(name, '/')) return bi_execve(name, argv, envp);
  std::string path = environment_value("PATH").value_or(
      "/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/apex/com.android.virt/bin:"
      "/system_ext/bin:/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin");  // _PATH_DEFPATH
  path += ':';
  bool refused = false;
  for (size_t at = 0, colon; (colon = path.find(':', at)) != path.npos; at = colon + 1) {
    const std::string dir = path.substr(at, colon - at);
    bi_execve(((dir.empty() ? "." : dir) + "/" + name).c_str(), argv, envp);
    const int e = error_number();
    if (e == kEACCES) refused = true;
    else if (e != kENOENT && e != kENOTDIR && e != kEISDIR && e != kELOOP && e != kENAMETOOLONG) return -1;
  }
  if (refused) set_errno(kEACCES);
  return -1;
}
int AA_SYSV bi_execvp(const char* name, char* const* argv) { return bi_execvpe(name, argv, nullptr); }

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
int64_t AA_SYSV bi_pread_chk(int fd, void* buf, size_t n, int64_t offset, size_t buf_size) {
  if (n > size_t(INT64_MAX)) fortify_fatal("pread: count " + std::to_string(n) + " > SSIZE_MAX");
  if (n > buf_size) {
    fortify_fatal("pread: prevented " + std::to_string(n) + "-byte write into " + std::to_string(buf_size) + "-byte buffer");
  }
  return bi_pread(fd, buf, n, offset);
}
int64_t AA_SYSV bi_write_chk(int fd, const void* buf, size_t n, size_t buf_size) {
  if (n > size_t(INT64_MAX)) fortify_fatal("write: count " + std::to_string(n) + " > SSIZE_MAX");
  if (n > buf_size) {
    fortify_fatal("write: prevented " + std::to_string(n) + "-byte read from " + std::to_string(buf_size) + "-byte buffer");
  }
  return fd_write(fd, buf, n);
}

}  // namespace

uint32_t exchange_umask(uint32_t mask) {
  static std::atomic<uint32_t> current{077};
  return current.exchange(mask & 0777);
}

int fd_open(const char* path, int flags, uint32_t mode) {
  if (!path) return fail(kEFAULT);
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.open(absolute(path), flags, mode); });
}

int64_t fd_read(int fd, void* buf, size_t n) {
  if (int64_t r = socket_read(fd, buf, n); r != -2) return r;
  // The host's standard input, read as read(2) does: what is there (a line of a console, the
  // bytes a pipe holds) without waiting for `n` bytes, which fread would, blocking a program
  // that answers each line it reads (a GTP engine started by an application).
  if (fd == 0) {
    int got = _read(0, buf, unsigned(std::min<size_t>(n, 1u << 30)));
    return got < 0 ? fail(kEIO) : int64_t(got);
  }
  if (is_std(fd)) return fail(kEBADF);
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) { return int64_t(v.read(fd, {static_cast<uint8_t*>(buf), n})); });
}

int64_t fd_write(int fd, const void* buf, size_t n) {
  if (int64_t r = socket_write(fd, buf, n); r != -2) return r;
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
int fd_flags(int fd) { return bi_fcntl(fd, 3); }  // F_GETFL, F_SETFL
int fd_set_flags(int fd, int flags) { return bi_fcntl(fd, 4, uint64_t(uint32_t(flags))); }
int fd_duplicate(int fd, int to) { return bi_dup2(fd, to); }
int fd_unlink(const char* path) { return bi_unlink(path); }

int make_temporary(char* path, int suffix, Temporary kind, int flags) {
  constexpr size_t kMinX = 6;
  constexpr int kO_DSYNC = 010000, kO_SYNC = 04010000;
  if (!path) return fail(kEFAULT);
  const size_t length = std::strlen(path);
  if (length < kMinX || suffix < 0 || size_t(suffix) > length - kMinX) return fail(kEINVAL);
  const size_t end = length - size_t(suffix);
  size_t start = end;
  while (start && path[start - 1] == 'X') --start;
  if (end - start < kMinX || (flags & ~(vfs::kO_APPEND | kO_CLOEXEC | kO_DSYNC | kO_SYNC))) return fail(kEINVAL);
  for (int tries = 0; tries < 100000; ++tries) {
    for (size_t i = start; i < end; ++i) {
      static const char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
      uint16_t random;
      BCryptGenRandom(nullptr, reinterpret_cast<uint8_t*>(&random), sizeof random, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
      path[i] = kChars[random % 62];
    }
    int r = 0;
    if (kind == Temporary::kName) {
      LinuxStat st;
      if (bi_lstat(path, &st)) return error_number() == kENOENT ? 0 : -1;
      continue;
    }
    if (kind == Temporary::kFile) r = fd_open(path, flags | vfs::kO_CREAT | vfs::kO_EXCL | vfs::kO_RDWR, 0600);
    else r = bi_mkdir(path, 0700);
    if (r != -1 || error_number() != kEEXIST) return r;
  }
  return fail(kEEXIST);
}

namespace {

// --- Directories (dirent.h) -------------------------------------------------------------------------

// bionic's struct dirent on LP64 (d_name of 256): 280 bytes. readdir lists "." and ".." first,
// as getdents64 does, then the entries with their type (DT_DIR 4, DT_REG 8, DT_LNK 10...).
struct LinuxDirent {
  uint64_t d_ino;
  int64_t d_off;
  uint16_t d_reclen;
  uint8_t d_type;
  char d_name[256];
};
static_assert(sizeof(LinuxDirent) == 280);
struct Dir {
  std::string path;
  std::vector<std::string> names;
  size_t next = 0;
  int fd = -1;
  LinuxDirent entry;
};
uint8_t dirent_type(vfs::NodeType t) {
  switch (t) {
    case vfs::NodeType::kDirectory: return 4;
    case vfs::NodeType::kFile: return 8;
    case vfs::NodeType::kSymlink: return 10;
    default: return 0;
  }
}
Dir* open_dir(const std::string& path, int fd) {
  return on_vfs<Dir*>(nullptr, [&](vfs::Vfs& v) {
    if (v.stat(path, true).type != vfs::NodeType::kDirectory) throw vfs::VfsError{kENOTDIR, path};
    auto* d = new Dir();
    d->path = path;
    d->fd = fd;
    d->names = {".", ".."};
    for (const auto& n : v.list(path)) d->names.push_back(n);
    return d;
  });
}
Dir* AA_SYSV bi_opendir(const char* path) { return open_dir(absolute(path), -1); }
Dir* AA_SYSV bi_fdopendir(int fd) {
  if (is_std(fd)) return set_errno(kENOTDIR), nullptr;
  std::string path = on_vfs<std::string>(std::string(), [&](vfs::Vfs& v) { return v.fd_path(fd); });
  if (path.empty()) return nullptr;
  return open_dir(path, fd);
}
LinuxDirent* AA_SYSV bi_readdir(Dir* d) {
  if (d->next >= d->names.size()) return nullptr;  // end: errno unchanged
  const std::string& name = d->names[d->next++];
  LinuxDirent& e = d->entry;
  std::memset(&e, 0, sizeof e);
  e.d_off = int64_t(d->next);
  e.d_reclen = sizeof(LinuxDirent);
  size_t n = std::min<size_t>(name.size(), 255);
  std::memcpy(e.d_name, name.data(), n);
  std::string full = name == "." ? d->path : name == ".." ? vfs::Vfs::normalize(d->path + "/..") : d->path + "/" + name;
  int saved = error_number();
  on_vfs(0, [&](vfs::Vfs& v) {
    vfs::VStat st = v.stat(full, false);
    e.d_ino = st.ino;
    e.d_type = dirent_type(st.type);
    return 0;
  });
  error_number() = saved;  // a vanished entry keeps DT_UNKNOWN, not an error
  return &e;
}
int AA_SYSV bi_closedir(Dir* d) {
  if (!d) return fail(kEINVAL);
  if (d->fd >= 0) fd_close(d->fd);
  delete d;
  return 0;
}
void AA_SYSV bi_rewinddir(Dir* d) { d->next = 0; }
int AA_SYSV bi_dirfd(Dir* d) { return d->fd >= 0 ? d->fd : fail(kEINVAL); }

// --- Attributes, links, paths ---------------------------------------------------------------------

int AA_SYSV bi_chmod(const char* path, uint32_t mode) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.chmod(absolute(path), mode);
    return 0;
  });
}
int AA_SYSV bi_fchmod(int fd, uint32_t mode) {
  if (is_std(fd)) return fail(kEPERM);
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.fchmod(fd, mode);
    return 0;
  });
}
int AA_SYSV bi_fchmodat(int dirfd, const char* path, uint32_t mode, int flags) {
  if (dirfd != kAtFdCwd && path && path[0] != '/') return fail(kEBADF);
  if (flags & ~kAtSymlinkNoFollow) return fail(kEINVAL);
  if (flags & kAtSymlinkNoFollow) return fail(95);  // EOPNOTSUPP: Linux has no lchmod
  return bi_chmod(path, mode);
}
int AA_SYSV bi_link(const char* from, const char* to) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.link(absolute(from), absolute(to));
    return 0;
  });
}
int AA_SYSV bi_symlink(const char* target, const char* path) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.symlink(target, absolute(path));
    return 0;
  });
}
int AA_SYSV bi_truncate(const char* path, int64_t size) {
  if (size < 0) return fail(kEINVAL);
  return on_vfs(-1, [&](vfs::Vfs& v) {
    int32_t fd = v.open(absolute(path), vfs::kO_WRONLY, 0);
    try {
      v.ftruncate(fd, uint64_t(size));
    } catch (...) {
      v.close(fd);
      throw;
    }
    v.close(fd);
    return 0;
  });
}
// utimensat: the modification time (UTIME_NOW 0x3fffffff, UTIME_OMIT 0x3ffffffe); the VFS keeps
// no access time.
int AA_SYSV bi_utimensat(int dirfd, const char* path, const int64_t* times, int) {
  if (dirfd != kAtFdCwd && path && path[0] != '/') return fail(kEBADF);
  constexpr int64_t kNow = 0x3fffffff, kOmit = 0x3ffffffe;
  int64_t seconds;
  if (!times || times[3] == kNow) seconds = clock::unix_millis() / 1000;
  else if (times[3] == kOmit) seconds = -1;
  else seconds = times[2];
  return on_vfs(-1, [&](vfs::Vfs& v) {
    std::string p = absolute(path);
    v.stat(p, true);  // ENOENT
    if (seconds >= 0) v.set_mtime(p, seconds);
    return 0;
  });
}
// realpath: every link resolved, the file must exist; a buffer of PATH_MAX (4096) or malloc'ed.
char* AA_SYSV bi_realpath(const char* path, char* resolved) {
  if (!path) return set_errno(kEINVAL), nullptr;
  std::string out = on_vfs<std::string>(std::string(), [&](vfs::Vfs& v) {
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

int AA_SYSV bi_mkstemp(char* path) { return make_temporary(path, 0, Temporary::kFile, 0); }
int AA_SYSV bi_mkostemp(char* path, int flags) { return make_temporary(path, 0, Temporary::kFile, flags); }
int AA_SYSV bi_mkstemps(char* path, int suffix) { return make_temporary(path, suffix, Temporary::kFile, 0); }
int AA_SYSV bi_mkostemps(char* path, int suffix, int flags) { return make_temporary(path, suffix, Temporary::kFile, flags); }

// sendfile: from a file descriptor to another, at *offset (unchanged descriptor offset) or at
// the input's offset.
int64_t AA_SYSV bi_sendfile(int out_fd, int in_fd, int64_t* offset, size_t count) {
  std::vector<uint8_t> buf(std::min<size_t>(count, 1 << 20));
  int64_t done = 0;
  while (size_t(done) < count) {
    size_t want = std::min(buf.size(), count - size_t(done));
    int64_t n = offset ? on_vfs<int64_t>(-1, [&](vfs::Vfs& v) {
      return int64_t(v.pread(in_fd, std::span<uint8_t>(buf.data(), want), uint64_t(*offset + done)));
    }) : fd_read(in_fd, buf.data(), want);
    if (n < 0) return done ? done : -1;
    if (n == 0) break;
    int64_t w = fd_write(out_fd, buf.data(), size_t(n));
    if (w < 0) return done ? done : -1;
    done += w;
    if (w < n) break;
  }
  if (offset) *offset += done;
  return done;
}
// ioctl: FIONREAD (0x541b) on a file (bytes left), FIOCLEX/FIONCLEX (0x5451/0x5450) accepted;
// a terminal request is ENOTTY, as on a file; others EINVAL.
int AA_SYSV bi_ioctl(int fd, int request, ...) {
  AA_SYSV_VA_START(ap, request);
  uint64_t arg = va_next_gp(AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  uint32_t r = uint32_t(request);
  if (r == 0x5451 || r == 0x5450) return 0;
  if (r == 0x541b) {
    if (is_std(fd)) return fail(kENOTTY);
    return on_vfs(-1, [&](vfs::Vfs& v) {
      int64_t pos = v.lseek(fd, 0, 1);
      int64_t size = int64_t(v.fstat(fd).size);
      int value = int(std::max<int64_t>(0, size - pos));
      std::memcpy(reinterpret_cast<void*>(arg), &value, 4);
      return 0;
    });
  }
  if ((r & 0xff00) == 0x5400) return fail(kENOTTY);
  return fail(kEINVAL);
}
// fcntl: F_GETFD/F_SETFD (no FD_CLOEXEC kept), F_GETFL/F_SETFL (O_APPEND and O_NONBLOCK),
// F_DUPFD and F_DUPFD_CLOEXEC; others EINVAL.
int AA_SYSV bi_fcntl(int fd, int cmd, ...) {
  AA_SYSV_VA_START(ap, cmd);
  uint64_t arg = va_next_gp(AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  switch (cmd) {
    case 1: return 0;  // F_GETFD
    case 2: return 0;  // F_SETFD
    case 3:            // F_GETFL
      if (is_std(fd)) return fd == 0 ? vfs::kO_RDONLY : vfs::kO_WRONLY;
      return on_vfs(-1, [&](vfs::Vfs& v) { return v.open_flags(fd); });
    case 4:            // F_SETFL
      if (is_std(fd)) return 0;
      socket_status_flags(fd, int32_t(arg));
      return on_vfs(-1, [&](vfs::Vfs& v) {
        v.set_status_flags(fd, int32_t(arg));
        return 0;
      });
    case 0: case 1030: {  // F_DUPFD, F_DUPFD_CLOEXEC: the lowest free descriptor >= arg
      if (is_std(fd)) return fail(kEBADF);
      return on_vfs(-1, [&](vfs::Vfs& v) {
        int32_t d = v.dup(fd);
        if (d >= int32_t(arg)) return d;
        int32_t target = int32_t(arg);
        while (v.is_open(target)) ++target;
        v.dup2(fd, target);
        v.close(d);
        return target;
      });
    }
    // Record locks (F_GETLK, F_SETLK, F_SETLKW and their OFD forms): POSIX locks of one process
    // never conflict with each other, and this process is the only one using its sandbox, so
    // a lock is always granted and F_GETLK finds none (l_type F_UNLCK, the first field of
    // struct flock). LevelDB locks its LOCK file so.
    case 5: case 36: {  // F_GETLK, F_OFD_GETLK
      if (arg == 0) return fail(kEFAULT);
      *reinterpret_cast<int16_t*>(arg) = 2;  // F_UNLCK
      return 0;
    }
    case 6: case 7: case 37: case 38:  // F_SETLK, F_SETLKW, F_OFD_SETLK, F_OFD_SETLKW
      if (arg == 0) return fail(kEFAULT);
      return 0;
    default: return fail(kEINVAL);
  }
}

// writev: the buffers one after the other, as one write each (no atomicity between them).
struct LinuxIovec {
  const void* base;
  size_t len;
};
int64_t AA_SYSV bi_writev(int fd, const LinuxIovec* iov, int count) {
  if (count < 0 || count > 1024) return fail(kEINVAL);
  if (int64_t r = socket_vector(fd, iov, count, true); r != -2) return r;
  int64_t total = 0;
  for (int i = 0; i < count; ++i) {
    if (iov[i].len == 0) continue;
    int64_t n = fd_write(fd, iov[i].base, iov[i].len);
    if (n < 0) return total > 0 ? total : n;
    total += n;
    if (size_t(n) < iov[i].len) break;
  }
  return total;
}
int64_t AA_SYSV bi_readv(int fd, const LinuxIovec* iov, int count) {
  if (count < 0 || count > 1024) return fail(kEINVAL);
  if (int64_t r = socket_vector(fd, iov, count, false); r != -2) return r;
  int64_t total = 0;
  for (int i = 0; i < count; ++i) {
    if (iov[i].len == 0) continue;
    int64_t n = fd_read(fd, const_cast<void*>(iov[i].base), iov[i].len);
    if (n < 0) return total > 0 ? total : n;
    total += n;
    if (size_t(n) < iov[i].len) break;
  }
  return total;
}

// __pwrite_chk (FORTIFY): pwrite once the buffer's known size covers the count.
int64_t AA_SYSV bi_pwrite_chk(int fd, const void* buf, size_t n, int64_t offset, size_t buf_size) {
  if (n > buf_size) fortify_fatal("pwrite: prevented " + std::to_string(n) + "-byte read from " + std::to_string(buf_size) + "-byte buffer");
  return bi_pwrite(fd, buf, n, offset);
}

// fallocate (mode 0 only): the file grows to offset + len if shorter.
int AA_SYSV bi_fallocate(int fd, int mode, int64_t offset, int64_t len) {
  if (mode != 0) return fail(95);  // EOPNOTSUPP
  if (offset < 0 || len <= 0) return fail(kEINVAL);
  LinuxStat st;
  if (bi_fstat(fd, &st) != 0) return -1;
  if (st.st_size >= offset + len) return 0;
  return bi_ftruncate(fd, offset + len);
}

// posix_fallocate: the error itself is returned, errno is untouched.
int AA_SYSV bi_posix_fallocate(int fd, int64_t offset, int64_t len) {
  const int saved = error_number();
  const int e = bi_fallocate(fd, 0, offset, len) == 0 ? 0 : error_number();
  error_number() = saved;
  return e;
}

// posix_fadvise: advice only, ignored (returns the error, not -1).
int AA_SYSV bi_posix_fadvise(int, int64_t, int64_t, int) { return 0; }

// fchown: owners are fixed in the virtual file system (as chown in libcore): nothing changes.
int AA_SYSV bi_fchown(int, uint32_t, uint32_t) { return 0; }

// futimens: utimensat on the descriptor (its path).
int AA_SYSV bi_futimens(int fd, const int64_t* times) {
  if (is_std(fd)) return fail(kEBADF);
  std::string path = on_vfs<std::string>(std::string(), [&](vfs::Vfs& v) { return v.fd_path(fd); });
  if (path.empty()) return -1;
  return bi_utimensat(kAtFdCwd, path.c_str(), times, 0);
}

// utimes and futimes: utimensat with microseconds, checked first (bionic's timeval_to_timespec).
bool nanoseconds(const int64_t* us, int64_t* ns) {
  for (int i = 0; i < 2; ++i) {
    if (us[2 * i + 1] < 0 || us[2 * i + 1] >= 1000000) return set_errno(kEINVAL), false;
    ns[2 * i] = us[2 * i], ns[2 * i + 1] = us[2 * i + 1] * 1000;
  }
  return true;
}
int AA_SYSV bi_utimes(const char* path, const int64_t* times) {
  int64_t ns[4];
  if (times && !nanoseconds(times, ns)) return -1;
  return bi_utimensat(kAtFdCwd, path, times ? ns : nullptr, 0);
}
int AA_SYSV bi_futimes(int fd, const int64_t* times) {
  int64_t ns[4];
  if (times && !nanoseconds(times, ns)) return -1;
  return bi_futimens(fd, times ? ns : nullptr);
}

char* AA_SYSV bi_mkdtemp(char* path) { return make_temporary(path, 0, Temporary::kDirectory, 0) == -1 ? nullptr : path; }

// mknod: a regular file or a FIFO (S_IFREG, S_IFIFO); devices need privileges (EPERM).
int AA_SYSV bi_mknod(const char* path, uint32_t mode, uint64_t) {
  constexpr uint32_t kIfmt = 0170000, kIfreg = 0100000, kIfifo = 0010000;
  uint32_t type = mode & kIfmt;
  if (type == 0 || type == kIfreg) {
    int fd = fd_open(path, vfs::kO_WRONLY | vfs::kO_CREAT | vfs::kO_EXCL, mode & 07777);
    if (fd < 0) return -1;
    fd_close(fd);
    return 0;
  }
  if (type != kIfifo) return fail(kEPERM);
  return on_vfs(-1, [&](vfs::Vfs& v) {
    v.mknod(absolute(path), vfs::NodeType::kFifo, "");
    return 0;
  });
}

// nftw: the tree under `path`, each entry given to `fn` with its stat and type (FTW_F, FTW_D,
// FTW_DNR, FTW_NS, FTW_SL, FTW_DP with FTW_DEPTH); a non-zero return stops the walk and is
// returned. FTW_PHYS: links are not followed. FTW_CHDIR and FTW_MOUNT are not supported (EINVAL).
struct LinuxFtw {
  int base, level;
};
using NftwFn = int(AA_SYSV*)(const char*, const LinuxStat*, int, LinuxFtw*);
int nftw_walk(const std::string& path, NftwFn fn, int flags, int level) {
  constexpr int kF = 0, kD = 1, kDnr = 2, kNs = 3, kSl = 4, kDp = 5, kSln = 6;
  constexpr uint32_t kIfmt = 0170000, kIfdir = 0040000, kIflnk = 0120000;
  bool phys = (flags & 1) != 0, depth = (flags & 4) != 0;
  LinuxStat st;
  int type;
  if ((phys ? bi_lstat(path.c_str(), &st) : bi_stat(path.c_str(), &st)) != 0) {
    type = (!phys && bi_lstat(path.c_str(), &st) == 0) ? kSln : kNs;
  } else if ((st.st_mode & kIfmt) == kIflnk) {
    type = kSl;
  } else if ((st.st_mode & kIfmt) == kIfdir) {
    type = depth ? kDp : kD;
  } else {
    type = kF;
  }
  size_t slash = path.find_last_of('/');
  LinuxFtw ftw{int(slash == std::string::npos ? 0 : slash + 1), level};
  if (type != kD && type != kDp) return fn(path.c_str(), &st, type, &ftw);
  if (!depth) {
    if (int r = fn(path.c_str(), &st, kD, &ftw)) return r;
  }
  Dir* d = bi_opendir(path.c_str());
  if (!d) {
    return fn(path.c_str(), &st, kDnr, &ftw);
  }
  std::vector<std::string> names;
  while (LinuxDirent* e = bi_readdir(d)) {
    std::string n = e->d_name;
    if (n != "." && n != "..") names.push_back(n);
  }
  bi_closedir(d);
  for (const std::string& n : names) {
    std::string child = path == "/" ? "/" + n : path + "/" + n;
    if (int r = nftw_walk(child, fn, flags, level + 1)) return r;
  }
  if (depth) return fn(path.c_str(), &st, kDp, &ftw);
  return 0;
}
int AA_SYSV bi_nftw(const char* path, NftwFn fn, int, int flags) {
  if (!path || !fn) return fail(kEINVAL);
  if (flags & (2 | 8)) return fail(kEINVAL);  // FTW_MOUNT, FTW_CHDIR
  return nftw_walk(path, fn, flags, 0);
}

// splice, vmsplice: pipes of the kernel's page cache, none here (ENOSYS: libfuse then copies).
int64_t AA_SYSV bi_splice(int, int64_t*, int, int64_t*, size_t, unsigned) { return fail(kENOSYS); }
int64_t AA_SYSV bi_vmsplice(int, const void*, size_t, unsigned) { return fail(kENOSYS); }

// mount, umount2: an application has no CAP_SYS_ADMIN (EPERM).
int AA_SYSV bi_mount(const char*, const char*, const char*, unsigned long, const void*) { return fail(kEPERM); }
int AA_SYSV bi_umount2(const char*, int) { return fail(kEPERM); }

}  // namespace

void add_files(Table& t) {
  t["readv"] = addr(&bi_readv);
  t["writev"] = addr(&bi_writev);
  t["__pwrite_chk"] = addr(&bi_pwrite_chk);
  t["fallocate"] = addr(&bi_fallocate);
  t["fallocate64"] = addr(&bi_fallocate);
  t["posix_fallocate"] = addr(&bi_posix_fallocate);
  t["posix_fallocate64"] = addr(&bi_posix_fallocate);
  t["posix_fadvise"] = addr(&bi_posix_fadvise);
  t["posix_fadvise64"] = addr(&bi_posix_fadvise);
  t["fchown"] = addr(&bi_fchown);
  t["futimens"] = addr(&bi_futimens);
  t["mkdtemp"] = addr(&bi_mkdtemp);
  t["mknod"] = addr(&bi_mknod);
  t["nftw"] = addr(&bi_nftw);
  t["nftw64"] = addr(&bi_nftw);
  t["splice"] = addr(&bi_splice);
  t["vmsplice"] = addr(&bi_vmsplice);
  t["mount"] = addr(&bi_mount);
  t["umount2"] = addr(&bi_umount2);
  t["open"] = addr(&bi_open);
  t["open64"] = addr(&bi_open);
  t["__open_2"] = addr(&bi_open_2);
  t["__openat_2"] = addr(&bi_openat_2);
  t["android_fdsan_exchange_owner_tag"] = addr(&bi_fdsan_exchange_owner_tag);
  t["android_fdsan_close_with_tag"] = addr(&bi_fdsan_close_with_tag);
  t["android_fdsan_get_owner_tag"] = addr(&bi_fdsan_get_owner_tag);
  t["android_fdsan_create_owner_tag"] = addr(&bi_fdsan_create_owner_tag);
  t["android_fdsan_get_error_level"] = addr(&bi_fdsan_get_error_level);
  t["android_fdsan_set_error_level"] = addr(&bi_fdsan_set_error_level);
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
  t["umask"] = addr(&bi_umask);
  t["execve"] = addr(&bi_execve);
  t["execv"] = addr(&bi_execv);
  t["execvpe"] = addr(&bi_execvpe);
  t["execvp"] = addr(&bi_execvp);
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
  t["__pread_chk"] = addr(&bi_pread_chk);
  t["__pread64_chk"] = addr(&bi_pread_chk);
  t["__write_chk"] = addr(&bi_write_chk);
  t["opendir"] = addr(&bi_opendir);
  t["fdopendir"] = addr(&bi_fdopendir);
  t["readdir"] = addr(&bi_readdir);
  t["readdir64"] = addr(&bi_readdir);
  t["closedir"] = addr(&bi_closedir);
  t["rewinddir"] = addr(&bi_rewinddir);
  t["dirfd"] = addr(&bi_dirfd);
  t["chmod"] = addr(&bi_chmod);
  t["fchmod"] = addr(&bi_fchmod);
  t["fchmodat"] = addr(&bi_fchmodat);
  t["link"] = addr(&bi_link);
  t["symlink"] = addr(&bi_symlink);
  t["truncate"] = addr(&bi_truncate);
  t["truncate64"] = addr(&bi_truncate);
  t["utimes"] = addr(&bi_utimes);
  t["futimes"] = addr(&bi_futimes);
  t["utimensat"] = addr(&bi_utimensat);
  t["realpath"] = addr(&bi_realpath);
  t["pathconf"] = addr(&bi_pathconf);
  t["fpathconf"] = addr(&bi_fpathconf);
  t["statvfs"] = addr(&bi_statvfs);
  t["statfs"] = addr(&bi_statfs);
  t["statfs64"] = addr(&bi_statfs);
  t["fstatfs"] = addr(&bi_fstatfs);
  t["fstatfs64"] = addr(&bi_fstatfs);
  t["mkstemp"] = addr(&bi_mkstemp);
  t["mkstemp64"] = addr(&bi_mkstemp);
  t["mkostemp"] = addr(&bi_mkostemp);
  t["mkostemp64"] = addr(&bi_mkostemp);
  t["mkstemps"] = t["mkstemps64"] = addr(&bi_mkstemps);
  t["mkostemps"] = t["mkostemps64"] = addr(&bi_mkostemps);
  t["statvfs64"] = addr(&bi_statvfs);
  t["fstatvfs"] = addr(&bi_fstatvfs);
  t["fstatvfs64"] = addr(&bi_fstatvfs);
  t["sendfile"] = addr(&bi_sendfile);
  t["sendfile64"] = addr(&bi_sendfile);
  t["ioctl"] = addr(&bi_ioctl);
  t["fcntl"] = addr(&bi_fcntl);
}

}  // namespace aa::bionic
