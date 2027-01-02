// Descriptors: unistd.h, fcntl.h, sys/uio.h, sys/file.h on the process's virtual file system
// (ADR-005; the functions of a path are paths.cpp's). They are the VFS's, shared with the libcore (a
// descriptor Java opened is usable here and conversely). 0, 1 and 2 are the host's standard streams,
// as for the libcore (framework-bridge/libcore_files.cpp). Errors are the VFS's Linux errno values.

#include <windows.h>
#include <bcrypt.h>
#include <io.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "bionic/files.h"
#include "bionic/internal.h"
#include "common/log.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

constexpr int kO_TMPFILE = 020000000 | 0200000;

int AA_SYSV bi_fcntl(int fd, int cmd, ...);

// bionic's needs_mode (libc/bionic/open.cpp): O_CREAT, or O_TMPFILE, takes a mode argument.
bool needs_mode(int flags) { return (flags & vfs::kO_CREAT) == vfs::kO_CREAT || (flags & kO_TMPFILE) == kO_TMPFILE; }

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
  return open_at(dirfd, path, flags, 0);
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
const char* AA_SYSV bi_fdsan_get_tag_type(uint64_t tag) {
  static constexpr const char* kTypes[] = {
      "native object of unknown type", "FILE*", "DIR*", "unique_fd", "sqlite", "FileInputStream", "FileOutputStream",
      "RandomAccessFile", "ParcelFileDescriptor", "ART FdFile", "DatagramSocketImpl", "SocketImpl", "ZipArchive",
      "native_handle_t", "Parcel"};
  const uint64_t type = tag >> 56;
  if (type < std::size(kTypes)) return kTypes[type];
  // Sign-extended, the pointer of a native object.
  return type == 0xff && tag >> 48 != 0xffff ? "Java object of unknown type" : kTypes[0];
}
uint64_t AA_SYSV bi_fdsan_get_tag_value(uint64_t tag) { return uint64_t(int64_t(tag << 8) >> 8); }
int AA_SYSV bi_fdsan_get_error_level() { return 0; }
int AA_SYSV bi_fdsan_set_error_level(int) { return 0; }

int AA_SYSV bi_openat(int dirfd, const char* path, int flags, ...) {
  uint32_t mode = 0;
  if (needs_mode(flags)) {
    AA_SYSV_VA_START(ap, flags);
    mode = uint32_t(va_next_gp(AA_SYSV_VA_PTR(ap)));
    AA_SYSV_VA_END(ap);
  }
  return open_at(dirfd, path, flags, mode);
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

// The mask is shared with Java's Os.umask; as there, the VFS keeps its own permissions.
unsigned AA_SYSV bi_umask(unsigned mask) { return exchange_umask(mask); }
unsigned AA_SYSV bi_umask_chk(unsigned mask) {
  if (mask & ~0777u) {
    char octal[16];
    std::snprintf(octal, sizeof octal, "%o", mask);
    fortify_fatal("umask: called with invalid mask " + std::string(octal));
  }
  return bi_umask(mask);
}

// exec: a program of the application is replaced (children.cpp); an application's process cannot become
// another program (ADR-003) and has no fork to do it in (ENOSYS), but posix_spawn. A file that cannot be run
// gets execve's error.
int AA_SYSV bi_execve(const char* path, char* const* argv, char* const* envp) {
  const std::string file = on_vfs(std::string(), [&](vfs::Vfs& v) {
    if (!path) throw vfs::VfsError{kEFAULT, "execve"};
    const std::string p = absolute(path);
    if (v.stat(p, true).type != vfs::NodeType::kFile) throw vfs::VfsError{kEACCES, p};
    return p;
  });
  return file.empty() ? -1 : fail(replace_program(file, argv, envp));
}
int AA_SYSV bi_execv(const char* path, char* const* argv) { return bi_execve(path, argv, nullptr); }
// execvpe (exec.cpp): a name without '/' is looked for in PATH.
int AA_SYSV bi_execvpe(const char* name, char* const* argv, char* const* envp) {
  const int e = search_program(name, [&](const std::string& path) {
    bi_execve(path.c_str(), argv, envp);
    return error_number();
  });
  return fail(e);
}
int AA_SYSV bi_execvp(const char* name, char* const* argv) { return bi_execvpe(name, argv, nullptr); }
// execl and its kin: the arguments end with a null pointer (execle's environment follows it).
std::vector<char*> listed(const char* first, SysvVaList* ap) {
  std::vector<char*> argv{const_cast<char*>(first)};
  while (argv.back()) argv.push_back(reinterpret_cast<char*>(va_next_gp(ap)));
  return argv;
}
int AA_SYSV bi_execl(const char* name, const char* first, ...) {
  AA_SYSV_VA_START(ap, first);
  const std::vector<char*> argv = listed(first, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return bi_execve(name, argv.data(), nullptr);
}
int AA_SYSV bi_execle(const char* name, const char* first, ...) {
  AA_SYSV_VA_START(ap, first);
  const std::vector<char*> argv = listed(first, AA_SYSV_VA_PTR(ap));
  auto* const envp = reinterpret_cast<char* const*>(va_next_gp(AA_SYSV_VA_PTR(ap)));
  AA_SYSV_VA_END(ap);
  return bi_execve(name, argv.data(), envp);
}
int AA_SYSV bi_execlp(const char* name, const char* first, ...) {
  AA_SYSV_VA_START(ap, first);
  const std::vector<char*> argv = listed(first, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return bi_execvpe(name, argv.data(), nullptr);
}
int AA_SYSV bi_fexecve(int fd, char* const* argv, char* const* envp) {
  const std::string path = on_vfs(std::string(), [&](vfs::Vfs& v) { return v.fd_path(fd); });
  return path.empty() ? fail(kEBADF) : bi_execve(path.c_str(), argv, envp);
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
int AA_SYSV bi_dup3(int fd, int newfd, int flags) {
  if (fd == newfd || (flags & ~kO_CLOEXEC)) return fail(kEINVAL);
  const int r = bi_dup2(fd, newfd);
  if (r >= 0 && flags) done([&](vfs::Vfs& v) { v.set_close_on_exec(newfd, true); });
  return r;
}
// close_range: every open descriptor from `first` to `last` closed, or marked with
// CLOSE_RANGE_CLOEXEC; the host's standard streams stay. The table is the process's own already
// (CLOSE_RANGE_UNSHARE).
int AA_SYSV bi_close_range(unsigned first, unsigned last, int flags) {
  constexpr int kUnshare = 2, kCloexec = 4;
  if ((flags & ~(kUnshare | kCloexec)) || first > last) return fail(kEINVAL);
  const int from = int(std::min<unsigned>(std::max(first, 3u), INT32_MAX)), to = int(std::min<unsigned>(last, INT32_MAX));
  return done([&](vfs::Vfs& v) {
    for (const int32_t fd : v.open_descriptors(from, to)) {
      if (flags & kCloexec) v.set_close_on_exec(fd, true);
      else v.close(fd);
    }
  });
}
int AA_SYSV bi_isatty(int fd) {
  if (is_std(fd) && _isatty(fd)) return 1;
  bool open = is_std(fd) || on_vfs(false, [&](vfs::Vfs& v) { return v.is_open(fd); });
  set_errno(open ? kENOTTY : kEBADF);
  return 0;
}

int64_t AA_SYSV bi_read_chk(int fd, void* buf, size_t n, size_t buf_size) {
  check_count("read", "count", n);
  check_access("read", "write into", n, buf_size);
  return fd_read(fd, buf, n);
}
int64_t AA_SYSV bi_write_chk(int fd, const void* buf, size_t n, size_t buf_size) {
  check_count("write", "count", n);
  check_access("write", "read from", n, buf_size);
  return fd_write(fd, buf, n);
}
int64_t pread_checked(const char* function, int fd, void* buf, size_t n, int64_t offset, size_t buf_size) {
  check_count(function, "count", n);
  check_access(function, "write into", n, buf_size);
  return bi_pread(fd, buf, n, offset);
}
int64_t AA_SYSV bi_pread_chk(int fd, void* buf, size_t n, int64_t offset, size_t buf_size) {
  return pread_checked("pread", fd, buf, n, offset, buf_size);
}
int64_t AA_SYSV bi_pread64_chk(int fd, void* buf, size_t n, int64_t offset, size_t buf_size) {
  return pread_checked("pread64", fd, buf, n, offset, buf_size);
}
int64_t pwrite_checked(const char* function, int fd, const void* buf, size_t n, int64_t offset, size_t buf_size) {
  check_count(function, "count", n);
  check_access(function, "read from", n, buf_size);
  return bi_pwrite(fd, buf, n, offset);
}
int64_t AA_SYSV bi_pwrite_chk(int fd, const void* buf, size_t n, int64_t offset, size_t buf_size) {
  return pwrite_checked("pwrite", fd, buf, n, offset, buf_size);
}
int64_t AA_SYSV bi_pwrite64_chk(int fd, const void* buf, size_t n, int64_t offset, size_t buf_size) {
  return pwrite_checked("pwrite64", fd, buf, n, offset, buf_size);
}

}  // namespace

static std::atomic<uint32_t> g_umask{077};
uint32_t exchange_umask(uint32_t mask) { return g_umask.exchange(mask & 0777); }
uint32_t umask_now() { return g_umask.load(); }

int open_at(int dirfd, const char* path, int flags, uint32_t mode) {
  std::string fifo;
  const int fd = on_vfs(-1, [&](vfs::Vfs& v) {
    const std::string p = absolute_at(v, dirfd, path);
    try {
      return v.open(p, flags, mode);
    } catch (const vfs::VfsError& e) {
      // A FIFO is the libcore's to open: it waits for the other end, which the VFS does not.
      if (e.err == vfs::kENXIO && process().open_fifo && v.node(p).first == vfs::NodeType::kFifo) fifo = p;
      throw;
    }
  });
  if (fifo.empty()) return fd;
  const int opened = process().open_fifo(fifo, flags);
  return opened < 0 ? fail(-opened) : opened;
}
int fd_open(const char* path, int flags, uint32_t mode) { return open_at(kAtFdCwd, path, flags, mode); }

int search_program(const char* name, const std::function<int(const std::string&)>& attempt) {
  if (!name || !*name) return kENOENT;
  if (std::strchr(name, '/')) return attempt(name);
  std::string path = environment_value("PATH").value_or(
      "/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/apex/com.android.virt/bin:"
      "/system_ext/bin:/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin");  // _PATH_DEFPATH
  path += ':';
  bool refused = false;
  int error = kENOENT;
  for (size_t at = 0, colon; (colon = path.find(':', at)) != path.npos; at = colon + 1) {
    const std::string dir = path.substr(at, colon - at);
    error = attempt((dir.empty() ? "." : dir) + "/" + name);
    if (error == kEACCES) refused = true;
    else if (error != kENOENT && error != kENOTDIR && error != kEISDIR && error != kELOOP && error != kENAMETOOLONG) return error;
  }
  return refused ? kEACCES : error;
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
  if (std_stream(fd)) return int64_t(aa::log::write_standard(fd, {static_cast<const char*>(buf), n}));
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
      if (stat_at(kAtFdCwd, path, &st, kAtSymlinkNoFollow)) return error_number() == kENOENT ? 0 : -1;
      continue;
    }
    if (kind == Temporary::kFile) r = fd_open(path, flags | vfs::kO_CREAT | vfs::kO_EXCL | vfs::kO_RDWR, 0600);
    else r = make_directory(path, 0700);
    if (r != -1 || error_number() != kEEXIST) return r;
  }
  return fail(kEEXIST);
}

namespace {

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
// ioctl: FIONREAD (0x541b) on a file (bytes left), FIOCLEX and FIONCLEX (0x5451, 0x5450); a terminal
// request is ENOTTY, as on a file; others EINVAL.
int AA_SYSV bi_ioctl(int fd, int request, ...) {
  AA_SYSV_VA_START(ap, request);
  uint64_t arg = va_next_gp(AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  uint32_t r = uint32_t(request);
  if (r == 0x5451 || r == 0x5450) return bi_fcntl(fd, 2, uint64_t(r == 0x5451));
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
  if (!is_std(fd) && done([&](vfs::Vfs& v) { v.fstat(fd); })) return -1;  // EBADF
  return fail((r & 0xff00) == 0x5400 ? kENOTTY : kEINVAL);
}
// fcntl: F_GETFD and F_SETFD (FD_CLOEXEC), F_GETFL and F_SETFL (O_APPEND and O_NONBLOCK), F_DUPFD and
// F_DUPFD_CLOEXEC; others EINVAL.
int AA_SYSV bi_fcntl(int fd, int cmd, ...) {
  AA_SYSV_VA_START(ap, cmd);
  uint64_t arg = va_next_gp(AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  switch (cmd) {
    case 1:            // F_GETFD
      if (is_std(fd)) return 0;
      return on_vfs(-1, [&](vfs::Vfs& v) { return int(v.close_on_exec(fd)); });
    case 2:            // F_SETFD
      if (is_std(fd)) return 0;
      return done([&](vfs::Vfs& v) { v.set_close_on_exec(fd, arg & 1); });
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
      if (int32_t(arg) < 0 || int32_t(arg) >= int32_t(vfs::kMaxOpenFiles)) return fail(kEINVAL);
      return on_vfs(-1, [&](vfs::Vfs& v) { return v.dup_from(fd, int32_t(arg), cmd == 1030); });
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

// preadv, pwritev and their v2 forms: the buffers at `offset`, the descriptor's own place unmoved; for
// v2, -1 is that place (and moves it), RWF_APPEND the end of the file.
int64_t vector_at(int fd, const LinuxIovec* iov, int count, int64_t offset, int flags, bool write) {
  constexpr int kDsync = 2, kSync = 4, kAppend = 0x10, kKnown = 0x1f;  // RWF_HIPRI 1, RWF_NOWAIT 8: nothing here waits
  if (flags & ~kKnown) return fail(vfs::kEOPNOTSUPP);
  if (count < 0 || count > 1024 || offset < -1) return fail(kEINVAL);
  const bool own_place = offset == -1;
  int64_t total = 0;
  if (own_place && !(write && (flags & kAppend))) {
    total = write ? bi_writev(fd, iov, count) : bi_readv(fd, iov, count);
  } else {
    if (write && (flags & kAppend)) {
      LinuxStat s;
      if (stat_at(fd, "", &s, kAtEmptyPath)) return -1;
      offset = s.st_size;
    }
    for (int i = 0; i < count; ++i) {
      const int64_t n = write ? bi_pwrite(fd, iov[i].base, iov[i].len, offset + total)
                              : bi_pread(fd, const_cast<void*>(iov[i].base), iov[i].len, offset + total);
      if (n < 0) {
        if (total == 0) return n;
        break;
      }
      total += n;
      if (size_t(n) < iov[i].len) break;
    }
    if (own_place && total > 0) fd_seek(fd, offset + total, 0);
  }
  if (write && total > 0 && (flags & (kDsync | kSync))) bi_fsync(fd);
  return total;
}
int64_t AA_SYSV bi_preadv(int fd, const LinuxIovec* iov, int count, int64_t offset) {
  return offset < 0 ? fail(kEINVAL) : vector_at(fd, iov, count, offset, 0, false);
}
int64_t AA_SYSV bi_pwritev(int fd, const LinuxIovec* iov, int count, int64_t offset) {
  return offset < 0 ? fail(kEINVAL) : vector_at(fd, iov, count, offset, 0, true);
}
int64_t AA_SYSV bi_preadv2(int fd, const LinuxIovec* iov, int count, int64_t offset, int flags) {
  return vector_at(fd, iov, count, offset, flags, false);
}
int64_t AA_SYSV bi_pwritev2(int fd, const LinuxIovec* iov, int count, int64_t offset, int flags) {
  return vector_at(fd, iov, count, offset, flags, true);
}

// copy_file_range: between two regular files (or two places of one, that do not overlap), at the
// offsets given, which move, or at the descriptors' own places.
int64_t AA_SYSV bi_copy_file_range(int in, int64_t* in_offset, int out, int64_t* out_offset, size_t length, unsigned flags) {
  if (flags) return fail(kEINVAL);
  if (is_std(in) || is_std(out)) return fail(kEINVAL);
  return on_vfs<int64_t>(-1, [&](vfs::Vfs& v) {
    const vfs::VStat from = v.fstat(in), to = v.fstat(out);
    for (const vfs::VStat& s : {from, to}) {
      if (s.type == vfs::NodeType::kDirectory) throw vfs::VfsError{kEISDIR, "copy_file_range"};
      if (s.type != vfs::NodeType::kFile) throw vfs::VfsError{kEINVAL, "copy_file_range"};
    }
    if (v.open_flags(out) & vfs::kO_APPEND) throw vfs::VfsError{kEBADF, "copy_file_range"};
    const int64_t a = in_offset ? *in_offset : v.lseek(in, 0, 1), b = out_offset ? *out_offset : v.lseek(out, 0, 1);
    if (a < 0 || b < 0) throw vfs::VfsError{kEINVAL, "copy_file_range"};
    v.pwrite(out, {}, uint64_t(b));  // EBADF of a descriptor that is not open for writing
    const int64_t available = std::max<int64_t>(0, int64_t(from.size) - a);
    const int64_t wanted = int64_t(std::min<uint64_t>(length, uint64_t(available)));
    if (v.fd_path(in) == v.fd_path(out) && a < b + wanted && b < a + wanted) throw vfs::VfsError{kEINVAL, "copy_file_range"};
    std::vector<uint8_t> chunk(size_t(std::min<int64_t>(wanted, 1 << 20)));
    int64_t done = 0;
    while (done < wanted) {
      const size_t n = v.pread(in, std::span(chunk).first(size_t(std::min<int64_t>(wanted - done, int64_t(chunk.size())))),
                               uint64_t(a + done));
      if (n == 0) break;
      done += int64_t(v.pwrite(out, std::span<const uint8_t>(chunk).first(n), uint64_t(b + done)));
    }
    if (in_offset) *in_offset = a + done;
    else v.lseek(in, a + done, 0);
    if (out_offset) *out_offset = b + done;
    else v.lseek(out, b + done, 0);
    return done;
  });
}

// sync: what the process has open; syncfs and sync_file_range: the file itself.
void AA_SYSV bi_sync() {
  const int saved = error_number();
  std::vector<int32_t> open;
  done([&](vfs::Vfs& v) { open = v.open_descriptors(3, INT32_MAX); });
  for (const int32_t fd : open) bi_fsync(fd);
  set_errno(saved);
}
int AA_SYSV bi_sync_file_range(int fd, int64_t offset, int64_t length, unsigned flags) {
  if (offset < 0 || length < 0 || length > INT64_MAX - offset || (flags & ~7u)) return fail(kEINVAL);
  LinuxStat s;
  if (stat_at(fd, "", &s, kAtEmptyPath)) return -1;
  const uint32_t type = s.st_mode & 0170000;
  return type == 0100000 || type == 0040000 ? bi_fsync(fd) : fail(kESPIPE);
}
int64_t AA_SYSV bi_readahead(int fd, int64_t, size_t) {  // advice: nothing to read ahead
  if (is_std(fd)) return fail(kEINVAL);
  return done([&](vfs::Vfs& v) {
    if (v.fstat(fd).type != vfs::NodeType::kFile) throw vfs::VfsError{kEINVAL, "readahead"};
    if ((v.open_flags(fd) & vfs::kO_ACCMODE) == vfs::kO_WRONLY) throw vfs::VfsError{kEBADF, "readahead"};
  });
}

// flock: a lock of the open file (a descriptor dup makes shares it), against the other processes and
// the other openings of the file. Windows keeps it on one byte of the handle, far past any data: its
// locks forbid reads and writes. Files without a handle (of the image, in memory) lock nobody out.
int AA_SYSV bi_flock(int fd, int operation) {
  constexpr int kShared = 1, kExclusive = 2, kNoWait = 4, kUnlock = 8, kENOLCK = 37;
  const int kind = operation & ~kNoWait;
  if (kind != kShared && kind != kExclusive && kind != kUnlock) return fail(kEINVAL);
  if (is_std(fd)) return 0;
  std::shared_ptr<vfs::OpenFile> file;  // kept open while this waits, without the VFS's lock
  if (done([&](vfs::Vfs& v) { file = v.open_file(fd); })) return -1;
  const HANDLE handle = file->host_handle();
  if (!handle) return 0;
  const int wanted = kind == kUnlock ? 0 : kind;
  const int held = file->flock_kind.exchange(0);
  if (held == wanted) return file->flock_kind = held, 0;
  constexpr DWORD kFar = 0x40000000;  // offset 2^62
  if (held) {  // changing its kind lets the lock go first, as on Linux
    OVERLAPPED at{};
    at.OffsetHigh = kFar;
    UnlockFileEx(handle, 0, 1, 0, &at);
  }
  if (!wanted) return 0;
  const uint64_t handlers = handled_signals();
  for (;;) {
    OVERLAPPED at{};
    at.OffsetHigh = kFar;
    if (LockFileEx(handle, LOCKFILE_FAIL_IMMEDIATELY | (wanted == kExclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0), 0, 1, 0, &at)) {
      file->flock_kind = wanted;
      return 0;
    }
    if (GetLastError() != ERROR_LOCK_VIOLATION) return fail(kENOLCK);
    if (operation & kNoWait) return fail(kEAGAIN);
    if (handled_signals() != handlers) return fail(kEINTR);
    Sleep(2);
  }
}

// lockf: fcntl's locks, from the descriptor's place on.
int AA_SYSV bi_lockf(int fd, int command, int64_t length) {
  struct Flock {  // struct flock, LP64
    int16_t type, whence;
    int64_t start, length;
    int32_t pid;
  } lock{};
  constexpr int kGetLk = 5, kSetLk = 6, kSetLkw = 7;
  constexpr int16_t kRead = 0, kWrite = 1, kNone = 2, kFromHere = 1;
  lock.whence = kFromHere;
  lock.length = length;
  const uint64_t argument = reinterpret_cast<uint64_t>(&lock);
  switch (command) {
    case 0: lock.type = kNone; return bi_fcntl(fd, kSetLk, argument);    // F_ULOCK
    case 1: lock.type = kWrite; return bi_fcntl(fd, kSetLkw, argument);  // F_LOCK
    case 2: lock.type = kWrite; return bi_fcntl(fd, kSetLk, argument);   // F_TLOCK
    case 3:                                                              // F_TEST
      lock.type = kRead;
      if (bi_fcntl(fd, kGetLk, argument) == -1) return -1;
      return lock.type == kNone || lock.pid == int(GetCurrentProcessId()) ? 0 : fail(kEACCES);
    default: return fail(kEINVAL);
  }
}

// fallocate (mode 0 only): the file grows to offset + len if shorter.
int AA_SYSV bi_fallocate(int fd, int mode, int64_t offset, int64_t len) {
  if (mode != 0) return fail(95);  // EOPNOTSUPP
  if (offset < 0 || len <= 0) return fail(kEINVAL);
  LinuxStat st;
  if (stat_at(fd, "", &st, kAtEmptyPath)) return -1;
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

char* AA_SYSV bi_mkdtemp(char* path) { return make_temporary(path, 0, Temporary::kDirectory, 0) == -1 ? nullptr : path; }

// splice, vmsplice, tee: pipes of the kernel's page cache, none here (ENOSYS: libfuse then copies).
int64_t AA_SYSV bi_splice(int, int64_t*, int, int64_t*, size_t, unsigned) { return fail(kENOSYS); }
int64_t AA_SYSV bi_vmsplice(int, const void*, size_t, unsigned) { return fail(kENOSYS); }
int64_t AA_SYSV bi_tee(int, int, size_t, unsigned) { return fail(kENOSYS); }

}  // namespace

void add_files(Table& t) {
  t["readv"] = addr(&bi_readv);
  t["writev"] = addr(&bi_writev);
  t["preadv"] = t["preadv64"] = addr(&bi_preadv);
  t["pwritev"] = t["pwritev64"] = addr(&bi_pwritev);
  t["preadv2"] = t["preadv64v2"] = addr(&bi_preadv2);
  t["pwritev2"] = t["pwritev64v2"] = addr(&bi_pwritev2);
  t["copy_file_range"] = addr(&bi_copy_file_range);
  t["sync"] = addr(&bi_sync);
  t["syncfs"] = addr(&bi_fsync);
  t["sync_file_range"] = addr(&bi_sync_file_range);
  t["readahead"] = addr(&bi_readahead);
  t["flock"] = addr(&bi_flock);
  t["lockf"] = t["lockf64"] = addr(&bi_lockf);
  t["__pwrite_chk"] = addr(&bi_pwrite_chk);
  t["__pwrite64_chk"] = addr(&bi_pwrite64_chk);
  t["fallocate"] = addr(&bi_fallocate);
  t["fallocate64"] = addr(&bi_fallocate);
  t["posix_fallocate"] = addr(&bi_posix_fallocate);
  t["posix_fallocate64"] = addr(&bi_posix_fallocate);
  t["posix_fadvise"] = addr(&bi_posix_fadvise);
  t["posix_fadvise64"] = addr(&bi_posix_fadvise);
  t["mkdtemp"] = addr(&bi_mkdtemp);
  t["splice"] = addr(&bi_splice);
  t["vmsplice"] = addr(&bi_vmsplice);
  t["tee"] = addr(&bi_tee);
  t["open"] = addr(&bi_open);
  t["open64"] = addr(&bi_open);
  t["__open_2"] = addr(&bi_open_2);
  t["__openat_2"] = addr(&bi_openat_2);
  t["android_fdsan_exchange_owner_tag"] = addr(&bi_fdsan_exchange_owner_tag);
  t["android_fdsan_close_with_tag"] = addr(&bi_fdsan_close_with_tag);
  t["android_fdsan_get_owner_tag"] = addr(&bi_fdsan_get_owner_tag);
  t["android_fdsan_create_owner_tag"] = addr(&bi_fdsan_create_owner_tag);
  t["android_fdsan_get_tag_type"] = addr(&bi_fdsan_get_tag_type);
  t["android_fdsan_get_tag_value"] = addr(&bi_fdsan_get_tag_value);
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
  t["umask"] = addr(&bi_umask);
  t["__umask_chk"] = addr(&bi_umask_chk);
  t["execve"] = addr(&bi_execve);
  t["execv"] = addr(&bi_execv);
  t["execvpe"] = addr(&bi_execvpe);
  t["execvp"] = addr(&bi_execvp);
  t["execl"] = addr(&bi_execl);
  t["execle"] = addr(&bi_execle);
  t["execlp"] = addr(&bi_execlp);
  t["fexecve"] = addr(&bi_fexecve);
  t["fsync"] = addr(&bi_fsync);
  t["fdatasync"] = addr(&bi_fsync);
  t["ftruncate"] = addr(&bi_ftruncate);
  t["ftruncate64"] = addr(&bi_ftruncate);
  t["dup"] = addr(&bi_dup);
  t["dup2"] = addr(&bi_dup2);
  t["dup3"] = addr(&bi_dup3);
  t["close_range"] = addr(&bi_close_range);
  t["isatty"] = addr(&bi_isatty);
  t["__read_chk"] = addr(&bi_read_chk);
  t["__pread_chk"] = addr(&bi_pread_chk);
  t["__pread64_chk"] = addr(&bi_pread64_chk);
  t["__write_chk"] = addr(&bi_write_chk);
  t["mkstemp"] = addr(&bi_mkstemp);
  t["mkstemp64"] = addr(&bi_mkstemp);
  t["mkostemp"] = addr(&bi_mkostemp);
  t["mkostemp64"] = addr(&bi_mkostemp);
  t["mkstemps"] = t["mkstemps64"] = addr(&bi_mkstemps);
  t["mkostemps"] = t["mkostemps64"] = addr(&bi_mkostemps);
  t["sendfile"] = addr(&bi_sendfile);
  t["sendfile64"] = addr(&bi_sendfile);
  t["ioctl"] = addr(&bi_ioctl);
  t["fcntl"] = addr(&bi_fcntl);
}

}  // namespace aa::bionic
