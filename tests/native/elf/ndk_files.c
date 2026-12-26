// Files and directories (test_bionic.cpp, test_arm64.cpp), called as a library of the NDK calls them,
// on x86_64 and on arm64: the functions relative to a directory, attributes, descriptors, positioned
// vectors, locks, directory streams, fts, ftw, glob, waits with a signal mask, terminals. Expected
// results are Linux's and bionic's (android-17.0.0_r1). Each function returns 0, or the line of the
// first check that failed. /data is empty and writable, nothing else but /dev is there.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define FAILS(c, e) do { errno = 0; if ((c) != -1 || errno != (e)) return __LINE__; } while (0)
enum {
  EPERM = 1, ENOENT = 2, EINTR = 4, ENXIO = 6, E2BIG = 7, EBADF = 9, EAGAIN = 11, EACCES = 13, EFAULT = 14, EEXIST = 17,
  ENOTDIR = 20, EISDIR = 21, EINVAL = 22, ENOTTY = 25, ESPIPE = 29, ERANGE = 34, ENOSYS = 38, ENOTEMPTY = 39, ENODATA = 61,
  EOPNOTSUPP = 95
};
enum { O_RDONLY = 0, O_WRONLY = 1, O_RDWR = 2, O_CREAT = 0100, O_EXCL = 0200, O_TRUNC = 01000, O_APPEND = 02000, O_NONBLOCK = 04000, O_CLOEXEC = 02000000 };
#ifdef __aarch64__
enum { O_DIRECTORY = 040000, O_NOFOLLOW = 0100000 };
struct stat {
  uint64_t st_dev, st_ino;
  uint32_t st_mode, st_nlink, st_uid, st_gid;
  uint64_t st_rdev, pad1;
  int64_t st_size;
  int32_t st_blksize, pad2;
  int64_t st_blocks, st_atime, st_atime_nsec, st_mtime, st_mtime_nsec, st_ctime, st_ctime_nsec;
  uint32_t unused[2];
};
struct epoll_event { uint32_t events; uint64_t data; };
#else
enum { O_DIRECTORY = 0200000, O_NOFOLLOW = 0400000 };
struct stat {
  uint64_t st_dev, st_ino, st_nlink;
  uint32_t st_mode, st_uid, st_gid, pad0;
  uint64_t st_rdev;
  int64_t st_size, st_blksize, st_blocks, st_atime, st_atime_nsec, st_mtime, st_mtime_nsec, st_ctime, st_ctime_nsec, pad3[3];
};
struct epoll_event { uint32_t events; uint64_t data; } __attribute__((packed));
#endif
enum { AT_FDCWD = -100, AT_SYMLINK_NOFOLLOW = 0x100, AT_REMOVEDIR = 0x200, AT_SYMLINK_FOLLOW = 0x400, AT_EMPTY_PATH = 0x1000 };
enum { S_IFMT = 0170000, S_IFIFO = 0010000, S_IFCHR = 0020000, S_IFDIR = 0040000, S_IFREG = 0100000, S_IFLNK = 0120000 };
struct timespec { int64_t tv_sec, tv_nsec; };
struct iovec { void* base; size_t len; };

extern int* __errno(void);
#define errno (*__errno())
extern int strcmp(const char*, const char*), strncmp(const char*, const char*, size_t), memcmp(const void*, const void*, size_t);
extern size_t strlen(const char*);
extern void *memset(void*, int, size_t), free(void*);
extern int open(const char*, int, ...), openat(int, const char*, int, ...), close(int), dup(int), dup2(int, int), dup3(int, int, int);
extern int fcntl(int, int, ...), ioctl(int, int, ...), close_range(unsigned, unsigned, int);
extern int64_t read(int, void*, size_t), write(int, const void*, size_t), lseek(int, int64_t, int);
extern int stat(const char*, struct stat*), lstat(const char*, struct stat*), fstat(int, struct stat*), fstatat(int, const char*, struct stat*, int);
extern int access(const char*, int), faccessat(int, const char*, int, int), chdir(const char*), fchdir(int);
extern char *getcwd(char*, size_t), *__getcwd_chk(char*, size_t, size_t);
extern int mkdir(const char*, unsigned), mkdirat(int, const char*, unsigned), unlink(const char*), unlinkat(int, const char*, int), rmdir(const char*);
extern int symlink(const char*, const char*), symlinkat(const char*, int, const char*), linkat(int, const char*, int, const char*, int);
extern int64_t readlink(const char*, char*, size_t), readlinkat(int, const char*, char*, size_t);
extern int rename(const char*, const char*), renameat(int, const char*, int, const char*), renameat2(int, const char*, int, const char*, unsigned);
extern int chmod(const char*, unsigned), lchmod(const char*, unsigned), fchmodat(int, const char*, unsigned, int);
extern int chown(const char*, unsigned, unsigned), lchown(const char*, unsigned, unsigned), fchown(int, unsigned, unsigned), fchownat(int, const char*, unsigned, unsigned, int);
extern int utimensat(int, const char*, const struct timespec*, int), futimens(int, const struct timespec*), utimes(const char*, const struct timespec*);
extern int lutimes(const char*, const struct timespec*), futimesat(int, const char*, const struct timespec*), utime(const char*, const int64_t*);
extern int mknod(const char*, unsigned, uint64_t), mkfifo(const char*, unsigned), mkfifoat(int, const char*, unsigned), mknodat(int, const char*, unsigned, uint64_t);
extern unsigned getuid(void);
extern int64_t time(int64_t*);

static int same(const char* a, const char* b) { return a && b && !strcmp(a, b); }
static int make(const char* path, const char* text) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return -1;
  const int64_t n = (int64_t)strlen(text);
  const int ok = write(fd, text, (size_t)n) == n;
  return close(fd) == 0 && ok ? 0 : -1;
}
static int holds(const char* path, const char* text) {
  char buf[64];
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return 0;
  const int64_t n = read(fd, buf, sizeof buf);
  close(fd);
  return n == (int64_t)strlen(text) && !memcmp(buf, text, (size_t)n);
}

// --- Paths from a directory ----------------------------------------------------------------------------

int from_a_directory(void) {
  struct stat s;
  char buf[128];
  CHECK(mkdir("/data/at", 0700) == 0);
  const int dir = open("/data/at", O_RDONLY | O_DIRECTORY);
  CHECK(dir > 2);
  CHECK(mkdirat(dir, "sub", 0700) == 0);
  int fd = openat(dir, "sub/file", O_RDWR | O_CREAT, 0600);
  CHECK(fd > 2 && write(fd, "12345", 5) == 5 && close(fd) == 0);
  CHECK(fstatat(dir, "sub/file", &s, 0) == 0 && (s.st_mode & S_IFMT) == S_IFREG && s.st_size == 5);
  CHECK(fstatat(dir, "sub", &s, 0) == 0 && (s.st_mode & S_IFMT) == S_IFDIR);
  CHECK(fstatat(dir, "", &s, AT_EMPTY_PATH) == 0 && (s.st_mode & S_IFMT) == S_IFDIR);
  CHECK(fstatat(dir, "/data/at/sub/file", &s, 0) == 0 && s.st_size == 5);  // absolute: `dir` does not count
  CHECK(fstatat(-1, "/data/at/sub/file", &s, 0) == 0);
  CHECK(faccessat(dir, "sub/file", 4 | 2, 0) == 0);
  FAILS(faccessat(dir, "sub/none", 0, 0), ENOENT);
  FAILS(faccessat(dir, "sub/file", 0, AT_SYMLINK_NOFOLLOW), EINVAL);
  FAILS(faccessat(dir, "sub/file", 8, 0), EINVAL);
  // Links.
  CHECK(symlinkat("sub/file", dir, "link") == 0);
  memset(buf, '?', sizeof buf);
  CHECK(readlinkat(dir, "link", buf, sizeof buf) == 8 && !memcmp(buf, "sub/file?", 9));
  CHECK(readlinkat(dir, "link", buf, 3) == 3);
  FAILS(readlinkat(dir, "link", buf, 0), EINVAL);
  FAILS(readlinkat(dir, "sub", buf, 8), EINVAL);
  CHECK(fstatat(dir, "link", &s, 0) == 0 && s.st_size == 5);
  CHECK(fstatat(dir, "link", &s, AT_SYMLINK_NOFOLLOW) == 0 && (s.st_mode & S_IFMT) == S_IFLNK);
  FAILS(symlinkat(NULL, dir, "null"), EFAULT);
  FAILS(symlinkat("x", dir, "link"), EEXIST);
  FAILS(linkat(dir, "sub/file", dir, "hard", 0), EACCES);  // SELinux: an application links nothing
  FAILS(linkat(dir, "sub/file", dir, "hard", 1), EINVAL);
  // The current directory.
  CHECK(fchdir(dir) == 0 && same(getcwd(buf, sizeof buf), "/data/at"));
  CHECK(__getcwd_chk(buf, 9, sizeof buf) == buf);
  CHECK(!getcwd(buf, 8) && errno == ERANGE);
  CHECK(stat("sub/file", &s) == 0 && openat(AT_FDCWD, "nothing", O_RDONLY) == -1 && errno == ENOENT);
  CHECK(fstatat(AT_FDCWD, "", &s, AT_EMPTY_PATH) == 0 && (s.st_mode & S_IFMT) == S_IFDIR);
  CHECK(chdir("sub") == 0 && same(getcwd(buf, sizeof buf), "/data/at/sub") && stat("../link", &s) == 0);
  CHECK(chdir("/") == 0);
  // What is no path, no directory, no descriptor.
  FAILS(stat("", &s), ENOENT);
  FAILS(stat(NULL, &s), EFAULT);
  FAILS(open("", O_RDONLY), ENOENT);
  FAILS(mkdir("", 0700), ENOENT);
  FAILS(chdir(""), ENOENT);
  FAILS(fstatat(dir, "", &s, 0), ENOENT);
  FAILS(fstatat(dir, "sub", &s, 0x10), EINVAL);
  fd = open("/data/at/sub/file", O_RDONLY);
  FAILS(fstatat(fd, "x", &s, 0), ENOTDIR);
  FAILS(fchdir(fd), ENOTDIR);
  CHECK(fstatat(fd, "", &s, AT_EMPTY_PATH) == 0 && s.st_size == 5);
  CHECK(close(fd) == 0);
  FAILS(fstatat(fd, "x", &s, 0), EBADF);
  FAILS(fchdir(fd), EBADF);
  FAILS(mkdirat(fd, "x", 0700), EBADF);
  FAILS(openat(fd, "x", O_RDONLY), EBADF);
  FAILS(fstat(fd, &s), EBADF);
  // Renamed, removed.
  CHECK(mkdir("/data/other", 0700) == 0);
  const int other = open("/data/other", O_RDONLY | O_DIRECTORY);
  CHECK(renameat(dir, "sub/file", other, "moved") == 0 && holds("/data/other/moved", "12345"));
  FAILS(unlinkat(other, "moved", 1), EINVAL);
  FAILS(unlinkat(dir, "sub", 0), EISDIR);
  FAILS(unlinkat(other, "moved", AT_REMOVEDIR), ENOTDIR);
  CHECK(unlinkat(other, "moved", 0) == 0 && unlinkat(dir, "sub", AT_REMOVEDIR) == 0 && unlinkat(dir, "link", 0) == 0);
  CHECK(close(dir) == 0 && close(other) == 0 && rmdir("/data/at") == 0 && rmdir("/data/other") == 0);
  return 0;
}

int renames(void) {
  enum { NOREPLACE = 1, EXCHANGE = 2, WHITEOUT = 4 };
  CHECK(make("/data/a", "a") == 0 && make("/data/b", "b") == 0);
  FAILS(renameat2(AT_FDCWD, "/data/a", AT_FDCWD, "/data/b", NOREPLACE), EEXIST);
  FAILS(renameat2(AT_FDCWD, "/data/a", AT_FDCWD, "/data/b", NOREPLACE | EXCHANGE), EINVAL);
  FAILS(renameat2(AT_FDCWD, "/data/a", AT_FDCWD, "/data/b", 8), EINVAL);
  FAILS(renameat2(AT_FDCWD, "/data/a", AT_FDCWD, "/data/b", WHITEOUT), EPERM);
  CHECK(renameat2(AT_FDCWD, "/data/a", AT_FDCWD, "/data/b", EXCHANGE) == 0 && holds("/data/a", "b") && holds("/data/b", "a"));
  FAILS(renameat2(AT_FDCWD, "/data/a", AT_FDCWD, "/data/c", EXCHANGE), ENOENT);
  CHECK(holds("/data/a", "b"));
  CHECK(renameat2(AT_FDCWD, "/data/a", AT_FDCWD, "/data/c", NOREPLACE) == 0 && holds("/data/c", "b"));
  FAILS(renameat2(AT_FDCWD, "/data/a", AT_FDCWD, "/data/d", NOREPLACE), ENOENT);
  // A file and a directory with what it holds.
  CHECK(mkdir("/data/dir", 0700) == 0 && make("/data/dir/in", "in") == 0);
  CHECK(renameat2(AT_FDCWD, "/data/c", AT_FDCWD, "/data/dir", EXCHANGE) == 0 && holds("/data/dir", "b") && holds("/data/c/in", "in"));
  FAILS(renameat2(AT_FDCWD, "/data/c", AT_FDCWD, "/data/c/in", EXCHANGE), EINVAL);
  CHECK(unlink("/data/c/in") == 0 && rmdir("/data/c") == 0 && unlink("/data/dir") == 0 && unlink("/data/b") == 0);
  return 0;
}

// --- Attributes ------------------------------------------------------------------------------------------

struct statx_time { int64_t sec; uint32_t nsec; int32_t reserved; };
struct statx {
  uint32_t mask, blksize;
  uint64_t attributes;
  uint32_t nlink, uid, gid;
  uint16_t mode, spare;
  uint64_t ino, size, blocks, attributes_mask;
  struct statx_time atime, btime, ctime, mtime;
  uint32_t rdev_major, rdev_minor, dev_major, dev_minor;
  uint64_t rest[14];
};
extern int statx(int, const char*, int, unsigned, struct statx*);

int attributes(void) {
  enum { NOW = 0x3fffffff, OMIT = 0x3ffffffe };
  struct stat s;
  CHECK(make("/data/f", "123") == 0);
  const struct timespec when[2] = {{100, 0}, {1234567, 0}}, omit[2] = {{0, OMIT}, {0, OMIT}}, now[2] = {{0, OMIT}, {0, NOW}},
                        bad[2] = {{0, 0}, {0, 1000000000}};
  CHECK(utimensat(AT_FDCWD, "/data/f", when, 0) == 0 && stat("/data/f", &s) == 0 && s.st_mtime == 1234567);
  CHECK(utimensat(AT_FDCWD, "/data/none", omit, 0) == 0);  // nothing to do: the path is not looked at
  CHECK(utimensat(AT_FDCWD, "/data/f", now, 0) == 0 && stat("/data/f", &s) == 0 && s.st_mtime >= time(NULL) - 60);
  FAILS(utimensat(AT_FDCWD, "/data/f", bad, 0), EINVAL);
  FAILS(utimensat(AT_FDCWD, "/data/f", when, 1), EINVAL);
  FAILS(utimensat(AT_FDCWD, NULL, when, 0), EFAULT);
  FAILS(utimensat(AT_FDCWD, "/data/none", when, 0), ENOENT);
  int fd = open("/data/f", O_RDONLY);
  CHECK(futimens(fd, when) == 0 && fstat(fd, &s) == 0 && s.st_mtime == 1234567);
  FAILS(utimensat(fd, NULL, when, AT_SYMLINK_NOFOLLOW), EINVAL);
  const struct timespec micro[2] = {{1, 5}, {7654321, 999999}}, too_much[2] = {{1, 0}, {1, 1000000}};
  CHECK(utimes("/data/f", micro) == 0 && stat("/data/f", &s) == 0 && s.st_mtime == 7654321);
  FAILS(utimes("/data/f", too_much), EINVAL);
  CHECK(futimesat(AT_FDCWD, "/data/f", when) == 0 && stat("/data/f", &s) == 0 && s.st_mtime == 1234567);
  const int64_t old[2] = {5, 42};
  CHECK(utime("/data/f", old) == 0 && stat("/data/f", &s) == 0 && s.st_mtime == 42);
  CHECK(symlink("f", "/data/l") == 0 && lutimes("/data/l", when) == 0 && stat("/data/f", &s) == 0 && s.st_mtime == 42);
  // Owners: the application's, and nobody else's.
  CHECK(stat("/data/f", &s) == 0);
  CHECK(chown("/data/f", (unsigned)-1, (unsigned)-1) == 0 && chown("/data/f", s.st_uid, s.st_gid) == 0);
  CHECK(lchown("/data/l", s.st_uid, (unsigned)-1) == 0 && fchown(fd, s.st_uid, s.st_gid) == 0);
  FAILS(chown("/data/f", s.st_uid + 1, (unsigned)-1), EPERM);
  FAILS(fchown(fd, (unsigned)-1, s.st_gid + 1), EPERM);
  CHECK(fchownat(fd, "", (unsigned)-1, (unsigned)-1, AT_EMPTY_PATH) == 0);
  FAILS(fchownat(AT_FDCWD, "/data/f", 0, 0, 1), EINVAL);
  FAILS(chown("/data/none", (unsigned)-1, (unsigned)-1), ENOENT);
  // Modes: a link has none to change.
  CHECK(fchmodat(AT_FDCWD, "/data/f", 0600, AT_SYMLINK_NOFOLLOW) == 0 && lchmod("/data/f", 0600) == 0);
  FAILS(lchmod("/data/l", 0600), EOPNOTSUPP);
  FAILS(fchmodat(AT_FDCWD, "/data/f", 0600, 1), EINVAL);
  // statx.
  struct statx x;
  CHECK(stat("/data/f", &s) == 0 && statx(AT_FDCWD, "/data/f", 0, 0x7ff, &x) == 0);
  CHECK(x.size == 3 && x.mode == s.st_mode && x.ino == s.st_ino && x.mtime.sec == 42 && x.uid == s.st_uid && (x.mask & 0x7ff) == 0x7ff);
  CHECK(statx(fd, "", AT_EMPTY_PATH, 0x7ff, &x) == 0 && x.ino == s.st_ino);
  CHECK(statx(AT_FDCWD, "/data/l", AT_SYMLINK_NOFOLLOW, 0x7ff, &x) == 0 && (x.mode & S_IFMT) == S_IFLNK);
  FAILS(statx(AT_FDCWD, "/data/f", 0, 0x80000000u, &x), EINVAL);
  FAILS(statx(AT_FDCWD, "/data/f", 0x6000, 1, &x), EINVAL);
  CHECK(close(fd) == 0 && unlink("/data/l") == 0 && unlink("/data/f") == 0);
  return 0;
}

extern int64_t getxattr(const char*, const char*, void*, size_t), lgetxattr(const char*, const char*, void*, size_t), fgetxattr(int, const char*, void*, size_t);
extern int64_t listxattr(const char*, char*, size_t), llistxattr(const char*, char*, size_t), flistxattr(int, char*, size_t);
extern int setxattr(const char*, const char*, const void*, size_t, int), lsetxattr(const char*, const char*, const void*, size_t, int), fsetxattr(int, const char*, const void*, size_t, int);
extern int removexattr(const char*, const char*), lremovexattr(const char*, const char*), fremovexattr(int, const char*);

int extended_attributes(void) {
  char buf[64];
  CHECK(make("/data/x", "x") == 0 && symlink("x", "/data/xl") == 0);
  const int fd = open("/data/x", O_RDWR);
  CHECK(setxattr("/data/x", "user.one", "1234", 4, 1) == 0);
  FAILS(setxattr("/data/x", "user.one", "5", 1, 1), EEXIST);   // XATTR_CREATE
  FAILS(setxattr("/data/x", "user.two", "5", 1, 2), ENODATA);  // XATTR_REPLACE
  FAILS(setxattr("/data/x", "user.two", "5", 1, 4), EINVAL);
  FAILS(setxattr("/data/x", "user.two", "5", 65537, 0), E2BIG);
  FAILS(setxattr("/data/x", "", "5", 1, 0), ERANGE);
  CHECK(getxattr("/data/x", "user.one", NULL, 0) == 4);
  CHECK(getxattr("/data/xl", "user.one", buf, sizeof buf) == 4 && !memcmp(buf, "1234", 4));
  FAILS(getxattr("/data/x", "user.one", buf, 3), ERANGE);
  FAILS(getxattr("/data/x", "user.none", buf, 3), ENODATA);
  CHECK(fsetxattr(fd, "user.two", "2", 1, 0) == 0 && fgetxattr(fd, "user.two", buf, sizeof buf) == 1 && buf[0] == '2');
  CHECK(listxattr("/data/x", NULL, 0) == 18 && flistxattr(fd, buf, sizeof buf) == 18);
  CHECK((same(buf, "user.one") && same(buf + 9, "user.two")) || (same(buf, "user.two") && same(buf + 9, "user.one")));
  FAILS(listxattr("/data/x", buf, 17), ERANGE);
  // The link itself has none.
  FAILS(lgetxattr("/data/xl", "user.one", buf, sizeof buf), ENODATA);
  FAILS(lsetxattr("/data/xl", "user.one", "1", 1, 0), EPERM);
  CHECK(llistxattr("/data/xl", buf, sizeof buf) == 0);
  CHECK(removexattr("/data/x", "user.one") == 0 && lremovexattr("/data/x", "user.two") == 0);
  FAILS(fremovexattr(fd, "user.two"), ENODATA);
  CHECK(close(fd) == 0);
  FAILS(fgetxattr(fd, "user.one", buf, 1), EBADF);
  CHECK(unlink("/data/xl") == 0 && unlink("/data/x") == 0);
  return 0;
}

// A FIFO without anyone to open it for the process (no libcore here).
int fifo_nodes(void) {
  struct stat s;
  CHECK(mkfifo("/data/fifo", 0600) == 0 && lstat("/data/fifo", &s) == 0 && (s.st_mode & S_IFMT) == S_IFIFO);
  FAILS(mkfifo("/data/fifo", 0600), EEXIST);
  CHECK(mknod("/data/fifo2", S_IFIFO | 0600, 0) == 0 && stat("/data/fifo2", &s) == 0 && (s.st_mode & S_IFMT) == S_IFIFO);
  FAILS(mkfifoat(AT_FDCWD, "", 0600), ENOENT);
  CHECK(mknodat(AT_FDCWD, "/data/plain", 0600, 0) == 0 && stat("/data/plain", &s) == 0 && (s.st_mode & S_IFMT) == S_IFREG && s.st_size == 0);
  FAILS(mknodat(AT_FDCWD, "/data/plain", S_IFREG | 0600, 0), EEXIST);
  FAILS(mknod("/data/device", S_IFCHR | 0600, 0x105), EPERM);
  CHECK(unlink("/data/plain") == 0 && unlink("/data/fifo2") == 0);
  return 0;  // /data/fifo stays: opened with a stand-in (test_bionic.cpp)
}
int open_fifo(void) { return open("/data/fifo", O_RDONLY | O_NONBLOCK); }

// --- Descriptors ------------------------------------------------------------------------------------------

enum { F_DUPFD = 0, F_GETFD = 1, F_SETFD = 2, F_GETFL = 3, F_SETFL = 4, F_DUPFD_CLOEXEC = 1030, FIONCLEX = 0x5450, FIOCLEX = 0x5451 };
extern int pipe2(int*, int), eventfd(unsigned, int), epoll_create1(int), memfd_create(const char*, unsigned);

int descriptors(void) {
  CHECK(make("/data/d", "0123456789") == 0);
  const int fd = open("/data/d", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  CHECK(fcntl(fd, F_GETFD) == 1 && fcntl(fd, F_GETFL) == O_RDWR);  // the flags of the opening are not kept
  int copy = dup(fd);
  CHECK(copy > 2 && fcntl(copy, F_GETFD) == 0);
  CHECK(fcntl(copy, F_SETFD, 1) == 0 && fcntl(copy, F_GETFD) == 1 && fcntl(copy, F_SETFD, 0) == 0 && fcntl(copy, F_GETFD) == 0);
  CHECK(ioctl(copy, FIOCLEX) == 0 && fcntl(copy, F_GETFD) == 1 && ioctl(copy, FIONCLEX) == 0 && fcntl(copy, F_GETFD) == 0);
  CHECK(dup2(fd, copy) == copy && fcntl(copy, F_GETFD) == 0);
  CHECK(dup3(fd, copy, O_CLOEXEC) == copy && fcntl(copy, F_GETFD) == 1);
  FAILS(dup3(fd, fd, 0), EINVAL);
  FAILS(dup3(fd, copy, O_NONBLOCK), EINVAL);
  CHECK(close(copy) == 0);
  FAILS(dup3(copy, 100, 0), EBADF);
  FAILS(fcntl(copy, F_GETFD), EBADF);
  FAILS(fcntl(copy, F_SETFD, 1), EBADF);
  FAILS(fcntl(copy, F_GETFL), EBADF);
  FAILS(ioctl(copy, FIOCLEX), EBADF);
  FAILS(ioctl(copy, 0x5401), EBADF);
  FAILS(ioctl(fd, 0x5401), ENOTTY);
  copy = open("/data/d", O_RDONLY);  // the number again, not its old mark
  CHECK(fcntl(copy, F_GETFD) == 0 && close(copy) == 0);
  const int high = fcntl(fd, F_DUPFD, 200), higher = fcntl(fd, F_DUPFD_CLOEXEC, 200);
  CHECK(high == 200 && higher == 201 && fcntl(high, F_GETFD) == 0 && fcntl(higher, F_GETFD) == 1);
  FAILS(fcntl(fd, F_DUPFD, -1), EINVAL);
  FAILS(fcntl(fd, F_DUPFD, 1 << 30), EINVAL);
  // close_range.
  CHECK(dup2(fd, 203) == 203 && close_range(200, 203, 4) == 0 && fcntl(high, F_GETFD) == 1 && fcntl(203, F_GETFD) == 1);
  CHECK(close_range(201, 0xffffffffu, 0) == 0 && fcntl(200, F_GETFD) == 1);
  FAILS(fcntl(201, F_GETFD), EBADF);
  FAILS(fcntl(203, F_GETFD), EBADF);
  FAILS(close_range(5, 4, 0), EINVAL);
  FAILS(close_range(200, 201, 1), EINVAL);
  CHECK(close(200) == 0);
  // Made close-on-exec.
  int ends[2];
  CHECK(pipe2(ends, O_CLOEXEC | O_NONBLOCK) == 0 && fcntl(ends[0], F_GETFD) == 1 && fcntl(ends[1], F_GETFD) == 1);
  CHECK(close(ends[0]) == 0 && close(ends[1]) == 0 && pipe2(ends, 0) == 0 && fcntl(ends[0], F_GETFD) == 0);
  CHECK(close(ends[0]) == 0 && close(ends[1]) == 0);
  static int (*const kMakers[])(int) = {epoll_create1};
  for (unsigned i = 0; i < 1; ++i) {
    const int plain = kMakers[i](0), marked = kMakers[i](O_CLOEXEC);
    CHECK(fcntl(plain, F_GETFD) == 0 && fcntl(marked, F_GETFD) == 1 && close(plain) == 0 && close(marked) == 0);
  }
  const int event = eventfd(0, O_CLOEXEC), memory = memfd_create("m", 1);
  CHECK(fcntl(event, F_GETFD) == 1 && fcntl(memory, F_GETFD) == 1 && close(event) == 0 && close(memory) == 0);
  CHECK(close(fd) == 0 && unlink("/data/d") == 0);
  return 0;
}

extern int64_t preadv(int, const struct iovec*, int, int64_t), pwritev(int, const struct iovec*, int, int64_t);
extern int64_t preadv2(int, const struct iovec*, int, int64_t, int), pwritev2(int, const struct iovec*, int, int64_t, int);
extern int64_t copy_file_range(int, int64_t*, int, int64_t*, size_t, unsigned), readahead(int, int64_t, size_t), tee(int, int, size_t, unsigned);
extern void sync(void);
extern int syncfs(int), sync_file_range(int, int64_t, int64_t, unsigned);
extern int64_t __pwrite64_chk(int, const void*, size_t, int64_t, size_t);

int vectors(void) {
  char a[4], b[8];
  CHECK(make("/data/v", "0123456789") == 0);
  const int fd = open("/data/v", O_RDWR);
  const struct iovec in[2] = {{a, 4}, {b, 8}};
  CHECK(lseek(fd, 1, 0) == 1);
  CHECK(preadv(fd, in, 2, 2) == 8 && !memcmp(a, "2345", 4) && !memcmp(b, "6789", 4) && lseek(fd, 0, 1) == 1);
  const struct iovec out[2] = {{"AB", 2}, {"CDE", 3}};
  CHECK(pwritev(fd, out, 2, 4) == 5 && lseek(fd, 0, 1) == 1 && holds("/data/v", "0123ABCDE9"));
  FAILS(preadv(fd, in, 2, -1), EINVAL);
  FAILS(pwritev(fd, out, -1, 0), EINVAL);
  // -1: the descriptor's own place.
  CHECK(preadv2(fd, in, 1, -1, 0) == 4 && !memcmp(a, "123A", 4) && lseek(fd, 0, 1) == 5);
  CHECK(pwritev2(fd, out, 1, 0, 0x10) == 2 && holds("/data/v", "0123ABCDE9AB"));  // RWF_APPEND
  CHECK(lseek(fd, 0, 1) == 5);
  CHECK(pwritev2(fd, out, 1, -1, 2) == 2 && lseek(fd, 0, 1) == 7 && holds("/data/v", "0123AABDE9AB"));
  FAILS(preadv2(fd, in, 1, 0, 0x100), EOPNOTSUPP);
  // copy_file_range.
  const int to = open("/data/w", O_RDWR | O_CREAT, 0600);
  int64_t from_at = 4, to_at = 1;
  CHECK(copy_file_range(fd, &from_at, to, &to_at, 3, 0) == 3 && from_at == 7 && to_at == 4 && lseek(fd, 0, 1) == 7 && lseek(to, 0, 1) == 0);
  CHECK(lseek(fd, 10, 0) == 10 && copy_file_range(fd, NULL, to, NULL, 100, 0) == 2 && lseek(fd, 0, 1) == 12 && lseek(to, 0, 1) == 2);
  CHECK(copy_file_range(fd, NULL, to, NULL, 100, 0) == 0 && lseek(to, 0, 0) == 0 && read(to, b, 8) == 4 && !memcmp(b, "ABAB", 4));
  from_at = 0, to_at = 2;
  FAILS(copy_file_range(fd, &from_at, fd, &to_at, 4, 0), EINVAL);  // overlapping
  FAILS(copy_file_range(fd, &from_at, to, &to_at, 4, 1), EINVAL);
  to_at = 12;
  CHECK(copy_file_range(fd, &from_at, fd, &to_at, 4, 0) == 4 && to_at == 16);
  const int reader = open("/data/v", O_RDONLY), directory = open("/data", O_RDONLY);
  FAILS(copy_file_range(to, NULL, reader, NULL, 1, 0), EBADF);
  FAILS(copy_file_range(directory, NULL, to, NULL, 1, 0), EISDIR);
  // Synchronised.
  sync();
  CHECK(syncfs(fd) == 0 && sync_file_range(fd, 0, 0, 7) == 0 && readahead(fd, 0, 10) == 0);
  FAILS(sync_file_range(fd, 0, 0, 8), EINVAL);
  FAILS(sync_file_range(fd, -1, 0, 0), EINVAL);
  FAILS(readahead(directory, 0, 1), EINVAL);
  FAILS(tee(3, 4, 1, 0), ENOSYS);
  CHECK(__pwrite64_chk(fd, "zz", 2, 0, 2) == 2);
  CHECK(close(reader) == 0 && close(directory) == 0 && close(fd) == 0 && close(to) == 0);
  FAILS(syncfs(fd), EBADF);
  FAILS(preadv(fd, in, 1, 0), EBADF);
  CHECK(unlink("/data/v") == 0 && unlink("/data/w") == 0);
  return 0;
}

extern int flock(int, int), lockf(int, int, int64_t);
typedef int64_t pthread_t;
extern int pthread_create(pthread_t*, const void*, void* (*)(void*), void*), pthread_join(pthread_t, void**), pthread_kill(pthread_t, int);
extern pthread_t pthread_self(void);
extern int usleep(unsigned);
enum { LOCK_SH = 1, LOCK_EX = 2, LOCK_NB = 4, LOCK_UN = 8 };

static volatile int g_locked;
static void* wait_for_lock(void* argument) {
  const int fd = *(int*)argument;
  if (flock(fd, LOCK_EX)) return (void*)1;
  g_locked = 1;
  return flock(fd, LOCK_UN) ? (void*)2 : NULL;
}
int locks(void) {
  CHECK(make("/data/lock", "x") == 0);
  int one = open("/data/lock", O_RDWR), two = open("/data/lock", O_RDWR);
  const int same_file = dup(one);
  CHECK(flock(one, LOCK_SH) == 0 && flock(two, LOCK_SH | LOCK_NB) == 0);
  FAILS(flock(one, LOCK_EX | LOCK_NB), EAGAIN);  // and it let its own go
  CHECK(flock(two, LOCK_EX | LOCK_NB) == 0);
  FAILS(flock(one, LOCK_SH | LOCK_NB), EAGAIN);
  char c;
  CHECK(read(one, &c, 1) == 1 && c == 'x' && write(one, "y", 1) == 1);  // advisory
  CHECK(flock(two, LOCK_UN) == 0 && flock(one, LOCK_EX | LOCK_NB) == 0 && flock(same_file, LOCK_EX | LOCK_NB) == 0);
  // Waited for, then given up by the last descriptor's closing.
  pthread_t thread;
  g_locked = 0;
  CHECK(pthread_create(&thread, NULL, wait_for_lock, &two) == 0);
  usleep(50000);
  CHECK(!g_locked && close(one) == 0);
  usleep(50000);
  CHECK(!g_locked && close(same_file) == 0);
  void* result = (void*)3;
  CHECK(pthread_join(thread, &result) == 0 && !result && g_locked);
  FAILS(flock(two, 0), EINVAL);
  FAILS(flock(two, LOCK_SH | LOCK_EX), EINVAL);
  CHECK(lockf(two, 1, 0) == 0 && lockf(two, 3, 0) == 0 && lockf(two, 2, 0) == 0 && lockf(two, 0, 0) == 0);
  FAILS(lockf(two, 4, 0), EINVAL);
  CHECK(close(two) == 0);
  FAILS(flock(two, LOCK_SH), EBADF);
  CHECK(unlink("/data/lock") == 0);
  return 0;
}

// --- Directories ------------------------------------------------------------------------------------------

typedef struct DIR DIR;
struct dirent { uint64_t d_ino; int64_t d_off; unsigned short d_reclen; unsigned char d_type; char d_name[256]; };
extern DIR *opendir(const char*), *fdopendir(int);
extern struct dirent* readdir(DIR*);
extern int readdir_r(DIR*, struct dirent*, struct dirent**), closedir(DIR*), dirfd(DIR*);
extern void rewinddir(DIR*), seekdir(DIR*, int64_t);
extern int64_t telldir(DIR*);
extern int scandir(const char*, struct dirent***, int (*)(const struct dirent*), int (*)(const struct dirent**, const struct dirent**));
extern int scandirat(int, const char*, struct dirent***, int (*)(const struct dirent*), int (*)(const struct dirent**, const struct dirent**));
extern int alphasort(const struct dirent**, const struct dirent**);

static int not_dots(const struct dirent* e) { return e->d_name[0] != '.'; }
static int backwards(const struct dirent** a, const struct dirent** b) { return alphasort(b, a); }
static int count_entries(DIR* d) {
  int n = 0;
  while (readdir(d)) ++n;
  return n;
}
int streams(void) {
  struct stat s;
  CHECK(mkdir("/data/s", 0700) == 0 && mkdir("/data/s/dir", 0700) == 0 && make("/data/s/b", "") == 0 && make("/data/s/a", "") == 0);
  CHECK(symlink("a", "/data/s/link") == 0 && mkfifo("/data/s/pipe", 0600) == 0);
  DIR* d = opendir("/data/s");
  CHECK(d && dirfd(d) > 2 && *(int*)d == dirfd(d) && fcntl(dirfd(d), F_GETFD) == 1);
  CHECK(fstatat(dirfd(d), "b", &s, 0) == 0);
  CHECK(telldir(d) == 0);
  struct dirent* e = readdir(d);
  CHECK(e && same(e->d_name, ".") && e->d_type == 4 && stat("/data/s", &s) == 0 && e->d_ino == s.st_ino);
  e = readdir(d);
  CHECK(e && same(e->d_name, "..") && e->d_type == 4);
  const int64_t after_dots = telldir(d);
  int types = 0, count = 0;
  errno = 1234;
  while ((e = readdir(d))) {
    ++count;
    types |= (e->d_type == 4 && same(e->d_name, "dir")) | (e->d_type == 8 && same(e->d_name, "a")) << 1 | (e->d_type == 8 && same(e->d_name, "b")) << 2 |
             (e->d_type == 10 && same(e->d_name, "link")) << 3 | (e->d_type == 1 && same(e->d_name, "pipe")) << 4;
  }
  CHECK(count == 5 && types == 31 && errno == 1234);
  // Back to a place, then to the start, where a new entry shows.
  seekdir(d, after_dots);
  CHECK(count_entries(d) == 5 && make("/data/s/new", "") == 0);
  rewinddir(d);
  CHECK(telldir(d) == 0 && count_entries(d) == 8);
  struct dirent entry, *result = &entry;
  rewinddir(d);
  CHECK(readdir_r(d, &entry, &result) == 0 && result == &entry && same(entry.d_name, "."));
  CHECK(count_entries(d) == 7 && readdir_r(d, &entry, &result) == 0 && !result);
  const int fd = dirfd(d);
  CHECK(closedir(d) == 0);
  FAILS(fcntl(fd, F_GETFD), EBADF);
  FAILS(closedir(NULL), EINVAL);
  CHECK(!opendir("/data/s/none") && errno == ENOENT);
  CHECK(!opendir("/data/s/a") && errno == ENOTDIR);
  CHECK(!opendir("") && errno == ENOENT);
  // From a descriptor.
  int from = open("/data/s/a", O_RDONLY);
  CHECK(!fdopendir(from) && errno == ENOTDIR && close(from) == 0);
  CHECK(!fdopendir(from) && errno == EBADF);
  from = open("/data/s", O_RDONLY);
  CHECK((d = fdopendir(from)) && dirfd(d) == from && count_entries(d) == 8 && closedir(d) == 0);
  // A directory removed while open has no entries left.
  CHECK((d = opendir("/data/s/dir")) != NULL && rmdir("/data/s/dir") == 0 && count_entries(d) == 0 && closedir(d) == 0);
  // scandir.
  struct dirent** list;
  CHECK(scandir("/data/s", &list, not_dots, alphasort) == 5);
  static const char* const kNames[] = {"a", "b", "link", "new", "pipe"};
  for (int i = 0; i < 5; ++i) {
    CHECK(same(list[i]->d_name, kNames[i]));
    free(list[i]);
  }
  free(list);
  from = open("/data", O_RDONLY);
  CHECK(scandirat(from, "s", &list, NULL, backwards) == 7 && same(list[0]->d_name, "pipe") && same(list[6]->d_name, "."));
  for (int i = 0; i < 7; ++i) free(list[i]);
  free(list);
  FAILS(scandirat(from, "none", &list, NULL, NULL), ENOENT);
  CHECK(close(from) == 0);
  CHECK(unlink("/data/s/a") == 0 && unlink("/data/s/b") == 0 && unlink("/data/s/link") == 0 && unlink("/data/s/pipe") == 0);
  CHECK(unlink("/data/s/new") == 0 && rmdir("/data/s") == 0);
  return 0;
}

// --- Trees --------------------------------------------------------------------------------------------------

typedef struct _ftsent {
  struct _ftsent *fts_cycle, *fts_parent, *fts_link;
  long fts_number;
  void* fts_pointer;
  char *fts_accpath, *fts_path;
  int fts_errno, fts_symfd;
  size_t fts_pathlen, fts_namelen;
  uint64_t fts_ino, fts_dev;
  uint32_t fts_nlink;
  short fts_level;
  unsigned short fts_info, fts_flags, fts_instr;
  struct stat* fts_statp;
  char fts_name[1];
} FTSENT;
typedef struct FTS FTS;
enum { FTS_COMFOLLOW = 1, FTS_LOGICAL = 2, FTS_NOCHDIR = 4, FTS_NOSTAT = 8, FTS_PHYSICAL = 0x10, FTS_SEEDOT = 0x20, FTS_XDEV = 0x40, FTS_NAMEONLY = 0x1000 };
enum { FTS_D = 1, FTS_DC, FTS_DEFAULT, FTS_DNR, FTS_DOT, FTS_DP, FTS_ERR, FTS_F, FTS_INIT, FTS_NS, FTS_NSOK, FTS_SL, FTS_SLNONE };
enum { FTS_AGAIN = 1, FTS_FOLLOW, FTS_NOINSTR, FTS_SKIP };
extern FTS* fts_open(char* const*, int, int (*)(const FTSENT**, const FTSENT**));
extern FTSENT *fts_read(FTS*), *fts_children(FTS*, int);
extern int fts_set(FTS*, FTSENT*, int), fts_close(FTS*);

static int by_name(const FTSENT** a, const FTSENT** b) { return strcmp((*a)->fts_name, (*b)->fts_name); }

// Walks `root` and writes what it meets as "D:path F:path=size ...", in `out`.
static int trace(const char* root, int options, int follow, char* out, size_t size) {
  static const char kLetters[] = "?DCXU.PEFINnLB";  // by fts_info
  char* const roots[2] = {(char*)root, NULL};
  FTS* t = fts_open(roots, options, by_name);
  if (!t) return -1;
  size_t n = 0;
  FTSENT* e;
  while ((e = fts_read(t))) {
    if (n + e->fts_pathlen + 8 > size || strlen(e->fts_path) != e->fts_pathlen) return -2;
    out[n++] = kLetters[e->fts_info];
    out[n++] = ':';
    for (const char* p = e->fts_path; *p; ++p) out[n++] = *p;
    // The access path leads there from the current directory, which moves without FTS_NOCHDIR.
    struct stat s;
    if (e->fts_info == FTS_F) {
      if (stat(e->fts_accpath, &s) || s.st_ino == 0) return -3;
      if (!(options & FTS_NOSTAT)) {
        if (e->fts_statp->st_ino != s.st_ino || e->fts_statp->st_size > 9) return -4;
        out[n++] = '=';
        out[n++] = (char)('0' + e->fts_statp->st_size);
      }
    }
    if (follow && e->fts_info == FTS_SL && fts_set(t, e, FTS_FOLLOW)) return -5;
    out[n++] = ' ';
  }
  out[n] = 0;
  if (errno) return -6;
  return fts_close(t);
}

int trees(void) {
  char out[1024], here[64];
  CHECK(mkdir("/data/t", 0700) == 0 && mkdir("/data/t/d", 0700) == 0 && mkdir("/data/t/e", 0700) == 0 && mkdir("/data/t/d/dd", 0700) == 0);
  CHECK(make("/data/t/a", "1") == 0 && make("/data/t/d/b", "22") == 0 && make("/data/t/d/dd/c", "333") == 0 && make("/data/t/z", "") == 0);
  static const char kPlain[] = "D:/data/t F:/data/t/a=1 D:/data/t/d F:/data/t/d/b=2 D:/data/t/d/dd F:/data/t/d/dd/c=3 "
                               "P:/data/t/d/dd P:/data/t/d D:/data/t/e P:/data/t/e F:/data/t/z=0 P:/data/t ";
  CHECK(trace("/data/t", FTS_PHYSICAL | FTS_NOCHDIR, 0, out, sizeof out) == 0 && same(out, kPlain));
  CHECK(trace("/data/t", FTS_LOGICAL, 0, out, sizeof out) == 0 && same(out, kPlain));
  // Changing directories, from a relative root, and back.
  CHECK(chdir("/data") == 0 && trace("/data/t", FTS_PHYSICAL, 0, out, sizeof out) == 0 && same(out, kPlain));
  CHECK(trace("t", FTS_PHYSICAL, 0, out, sizeof out) == 0);
  CHECK(same(out, "D:t F:t/a=1 D:t/d F:t/d/b=2 D:t/d/dd F:t/d/dd/c=3 P:t/d/dd P:t/d D:t/e P:t/e F:t/z=0 P:t "));
  CHECK(same(getcwd(here, sizeof here), "/data"));
  // Without stat: files are only known not to be directories.
  CHECK(trace("t", FTS_PHYSICAL | FTS_NOSTAT, 0, out, sizeof out) == 0);
  CHECK(same(out, "D:t n:t/a D:t/d n:t/d/b D:t/d/dd n:t/d/dd/c P:t/d/dd P:t/d D:t/e P:t/e n:t/z P:t "));
  CHECK(trace("t/e", FTS_PHYSICAL | FTS_SEEDOT, 0, out, sizeof out) == 0 && same(out, "D:t/e .:t/e/. .:t/e/.. P:t/e "));
  CHECK(trace("t/a", FTS_PHYSICAL, 0, out, sizeof out) == 0 && same(out, "F:t/a=1 "));
  CHECK(trace("t/none", FTS_PHYSICAL, 0, out, sizeof out) == 0 && same(out, "N:t/none "));
  // Links: as they are, followed on demand or always; cycles end there.
  CHECK(symlink("d", "/data/t/k") == 0 && symlink("nowhere", "/data/t/n") == 0 && symlink("..", "/data/t/e/up") == 0);
  CHECK(trace("t", FTS_PHYSICAL, 0, out, sizeof out) == 0);
  CHECK(same(out, "D:t F:t/a=1 D:t/d F:t/d/b=2 D:t/d/dd F:t/d/dd/c=3 P:t/d/dd P:t/d D:t/e L:t/e/up P:t/e L:t/k L:t/n F:t/z=0 P:t "));
  CHECK(trace("t", FTS_LOGICAL, 0, out, sizeof out) == 0);
  CHECK(same(out, "D:t F:t/a=1 D:t/d F:t/d/b=2 D:t/d/dd F:t/d/dd/c=3 P:t/d/dd P:t/d D:t/e C:t/e/up P:t/e "
                  "D:t/k F:t/k/b=2 D:t/k/dd F:t/k/dd/c=3 P:t/k/dd P:t/k B:t/n F:t/z=0 P:t "));
  CHECK(trace("t", FTS_PHYSICAL, 1, out, sizeof out) == 0);
  CHECK(same(out, "D:t F:t/a=1 D:t/d F:t/d/b=2 D:t/d/dd F:t/d/dd/c=3 P:t/d/dd P:t/d D:t/e L:t/e/up C:t/e/up P:t/e "
                  "L:t/k D:t/k F:t/k/b=2 D:t/k/dd F:t/k/dd/c=3 P:t/k/dd P:t/k L:t/n B:t/n F:t/z=0 P:t "));
  CHECK(same(getcwd(here, sizeof here), "/data"));
  CHECK(trace("t/k", FTS_PHYSICAL | FTS_COMFOLLOW, 0, out, sizeof out) == 0 && !strncmp(out, "D:t/k F:t/k/b=2 ", 16));
  // Children, instructions, the caller's own fields, several roots.
  char* const roots[] = {"t/e", "t", NULL};
  FTS* t = fts_open(roots, FTS_PHYSICAL, by_name);
  CHECK(t);
  FTSENT* e = fts_children(t, 0);
  CHECK(e && same(e->fts_name, "t") && e->fts_link && same(e->fts_link->fts_name, "t/e") && !e->fts_link->fts_link);
  e = fts_read(t);
  CHECK(e && same(e->fts_path, "t") && e->fts_level == 0 && e->fts_parent->fts_level == -1 && e->fts_number == 0 && !e->fts_pointer);
  e->fts_number = 77;
  FTSENT* child = fts_children(t, 0);
  CHECK(child && same(child->fts_name, "a") && child->fts_info == FTS_F && child->fts_statp->st_size == 1 && child->fts_level == 1);
  CHECK(same(getcwd(here, sizeof here), "/data"));
  CHECK(!fts_children(t, 5) && errno == EINVAL);
  CHECK(fts_set(t, child->fts_link, FTS_SKIP) == 0);  // d, before it is met
  CHECK(fts_set(t, child, 5) == 1 && errno == EINVAL);
  e = fts_read(t);
  CHECK(e && same(e->fts_path, "t/a") && e->fts_parent->fts_number == 77);
  CHECK(fts_set(t, e, FTS_AGAIN) == 0 && fts_read(t) == e && e->fts_info == FTS_F);
  e = fts_read(t);
  CHECK(e && same(e->fts_path, "t/e") && e->fts_info == FTS_D && fts_set(t, e, FTS_SKIP) == 0);
  CHECK(fts_read(t) == e && e->fts_info == FTS_DP);
  int left = 0;
  while ((e = fts_read(t))) ++left;
  CHECK(left == 4 + 3 && errno == 0 && !fts_read(t));  // k, n, z, t; then t/e, up, t/e
  CHECK(fts_close(t) == 0 && (t = fts_open(roots, FTS_PHYSICAL, by_name)) && fts_read(t));
  child = fts_children(t, FTS_NAMEONLY);
  CHECK(child && same(child->fts_name, "a") && child->fts_info == FTS_NSOK && child->fts_namelen == 1);
  e = fts_read(t);  // read again with their attributes
  CHECK(e && same(e->fts_path, "t/a") && e->fts_info == FTS_F && e->fts_statp->st_size == 1);
  CHECK(fts_close(t) == 0 && same(getcwd(here, sizeof here), "/data"));
  t = fts_open(roots, FTS_PHYSICAL, NULL);  // closed before its end
  CHECK(t && fts_read(t) && fts_read(t) && fts_close(t) == 0 && same(getcwd(here, sizeof here), "/data"));
  char* const none[] = {NULL};
  CHECK(!fts_open(none, FTS_PHYSICAL, NULL) && errno == EINVAL);
  CHECK(!fts_open(roots, 0x4000, NULL) && errno == EINVAL);
  CHECK(chdir("/") == 0);
  return 0;  // /data/t stays for walks()
}

struct FTW { int base, level; };
enum { FTW_F, FTW_D, FTW_DNR, FTW_DP, FTW_NS, FTW_SL, FTW_SLN };
enum { FTW_PHYS = 1, FTW_MOUNT = 2, FTW_DEPTH = 4, FTW_CHDIR = 8 };
extern int ftw(const char*, int (*)(const char*, const struct stat*, int), int);
extern int nftw(const char*, int (*)(const char*, const struct stat*, int, struct FTW*), int, int);
static int g_types[7], g_wrong, g_stop;
static int visit(const char* path, const struct stat* s, int type) {
  ++g_types[type];
  if (type == FTW_F && !strcmp(path + strlen(path) - 2, "/c") && s->st_size != 3) g_wrong = 1;
  return 0;
}
static int visit_at(const char* path, const struct stat* s, int type, struct FTW* at) {
  int level = 0;
  for (const char* p = path + strlen("/data/t"); *p; ++p) level += *p == '/';
  if (level != at->level || (at->level && path[at->base - 1] != '/') || strlen(path + at->base) == 0) g_wrong = 1;
  if (type == FTW_D || type == FTW_DP) g_wrong |= (s->st_mode & S_IFMT) != S_IFDIR;
  if (type == FTW_SL) g_wrong |= (s->st_mode & S_IFMT) != S_IFLNK;
  visit(path, s, type);
  return g_stop && same(path + at->base, "dd") ? g_stop : 0;
}
static int types(int f, int d, int dp, int ns, int sl, int sln) {
  const int ok = !g_wrong && g_types[FTW_F] == f && g_types[FTW_D] == d && g_types[FTW_DP] == dp && g_types[FTW_NS] == ns &&
                 g_types[FTW_SL] == sl && g_types[FTW_SLN] == sln && g_types[FTW_DNR] == 0;
  memset(g_types, 0, sizeof g_types);
  return ok;
}
int walks(void) {
  g_wrong = g_stop = 0;
  memset(g_types, 0, sizeof g_types);
  CHECK(nftw("/data/t", visit_at, 8, FTW_PHYS) == 0 && types(4, 4, 0, 0, 3, 0));
  CHECK(nftw("/data/t", visit_at, 8, FTW_PHYS | FTW_DEPTH) == 0 && types(4, 0, 4, 0, 3, 0));
  CHECK(nftw("/data/t", visit_at, 1, 0) == 0 && types(6, 6, 0, 0, 0, 1));  // links followed, the cycle not told
  CHECK(nftw("/data/t", visit_at, 1, FTW_PHYS | FTW_CHDIR | FTW_MOUNT) == 0 && types(4, 4, 0, 0, 3, 0));
  CHECK(ftw("/data/t", visit, 8) == 0 && types(6, 6, 0, 1, 0, 0));
  g_stop = 42;
  CHECK(nftw("/data/t", visit_at, 8, FTW_PHYS | FTW_DEPTH) == 42);
  g_stop = 0;
  FAILS(nftw("/data/t", visit_at, 0, 0), EINVAL);
  FAILS(nftw("/data/none", visit_at, 8, 0), ENOENT);
  FAILS(ftw("/data/none", visit, 8), ENOENT);
  static const char* const kFiles[] = {"a", "z", "k", "n", "e/up", "d/b", "d/dd/c"};
  const int t = open("/data/t", O_RDONLY);
  for (int i = 0; i < 7; ++i) CHECK(unlinkat(t, kFiles[i], 0) == 0);
  CHECK(close(t) == 0 && rmdir("/data/t/d/dd") == 0 && rmdir("/data/t/d") == 0 && rmdir("/data/t/e") == 0 && rmdir("/data/t") == 0);
  return 0;
}

// --- Patterns -------------------------------------------------------------------------------------------------

typedef struct {
  size_t gl_pathc, gl_matchc, gl_offs;
  int gl_flags;
  char** gl_pathv;
  int (*gl_errfunc)(const char*, int);
  void (*gl_closedir)(void*);
  struct dirent* (*gl_readdir)(void*);
  void* (*gl_opendir)(const char*);
  int (*gl_lstat)(const char*, struct stat*), (*gl_stat)(const char*, struct stat*);
} glob_t;
enum {
  GLOB_APPEND = 1, GLOB_DOOFFS = 2, GLOB_ERR = 4, GLOB_MARK = 8, GLOB_NOCHECK = 0x10, GLOB_NOSORT = 0x20, GLOB_ALTDIRFUNC = 0x40,
  GLOB_BRACE = 0x80, GLOB_MAGCHAR = 0x100, GLOB_NOMAGIC = 0x200, GLOB_TILDE = 0x800, GLOB_LIMIT = 0x1000, GLOB_NOESCAPE = 0x2000,
  GLOB_NOSPACE = -1, GLOB_ABORTED = -2, GLOB_NOMATCH = -3
};
extern int glob(const char*, int, int (*)(const char*, int), glob_t*);
extern void globfree(glob_t*);
extern int setenv(const char*, const char*, int), unsetenv(const char*);

// The paths of a pattern, joined by spaces, or "!" and the error.
static const char* found(const char* pattern, int flags) {
  static char out[512];
  glob_t g;
  memset(&g, 0, sizeof g);
  const int error = glob(pattern, flags, NULL, &g);
  size_t n = 0;
  if (error) {
    out[n++] = '!';
    out[n++] = (char)('0' - error);
  } else {
    for (size_t i = 0; i < g.gl_pathc; ++i) {
      if (i) out[n++] = ' ';
      for (const char* p = g.gl_pathv[i]; *p; ++p) out[n++] = *p;
    }
    if (g.gl_pathv[g.gl_pathc]) return "not ended";
  }
  out[n] = 0;
  globfree(&g);
  return g.gl_pathv ? "not freed" : out;
}
static int g_opened, g_closed, g_failures;
static void* theirs_open(const char* path) { return ++g_opened, opendir(path); }
static struct dirent* theirs_read(void* d) { return readdir(d); }
static void theirs_close(void* d) { ++g_closed, closedir(d); }
static int on_failure(const char* path, int error) {
  if (error != ENOTTY || !same(path, "/data/g/")) return 1;
  return ++g_failures > 1;
}
static void* refuses(const char* path) { return (void)path, errno = ENOTTY, NULL; }

int patterns(void) {
  static const char* const kFiles[] = {"/data/g/a.c", "/data/g/b.c", "/data/g/b.h", "/data/g/.hidden", "/data/g/x*y", "/data/g/\xc3\xa9t\xc3\xa9", "/data/g/sub/a.c", "/data/g/sub/[1]"};
  CHECK(mkdir("/data/g", 0700) == 0 && mkdir("/data/g/sub", 0700) == 0);
  int n = 0;
  for (unsigned i = 0; i < 8; ++i) n += make(kFiles[i], "") == 0;
  CHECK(n >= 7);  // * is no name for Windows: escaped by the VFS, or refused
  CHECK(chdir("/data/g") == 0);
  CHECK(same(found("*.c", 0), "a.c b.c") && same(found("/data/g/*.c", 0), "/data/g/a.c /data/g/b.c"));
  CHECK(same(found("*/*.c", 0), "sub/a.c") && same(found("/data/*/sub//a.?", 0), "/data/g/sub//a.c"));
  CHECK(same(found("b.[ch]", 0), "b.c b.h") && same(found("b.[!c]", 0), "b.h") && same(found("[a-b].c", 0), "a.c b.c"));
  CHECK(same(found("[]a].c", 0), "a.c") && same(found("[b.c", 0), "!3"));
  CHECK(same(found("?t?", 0), "\xc3\xa9t\xc3\xa9") && same(found("[\xc3\xa8-\xc3\xaa]*", 0), "\xc3\xa9t\xc3\xa9"));
  CHECK(same(found(".h*", 0), ".hidden") && same(found("*hidden", 0), "!3"));
  CHECK(same(found("sub/\\[1\\]", 0), "sub/[1]") && same(found("sub/[[]1]", 0), "sub/[1]") && same(found("sub/\\[1]", GLOB_NOESCAPE), "!3"));
  CHECK(same(found("[x/]", 0), "!3") && same(found("s[u/]b", 0), "!3") && same(found("*[a/b]*", 0), "!3"));  // no name holds a slash
  CHECK(same(found("s*", GLOB_MARK), "sub/") && same(found("sub", 0), "sub") && same(found("none", 0), "!3"));
  CHECK(same(found("no*ne", GLOB_NOCHECK), "no*ne") && same(found("no*ne", GLOB_NOMAGIC), "!3") && same(found("none", GLOB_NOMAGIC), "none"));
  CHECK(same(found("{b,a}.c", GLOB_BRACE), "a.c b.c") && same(found("{b,a}.c", GLOB_BRACE | GLOB_NOSORT), "b.c a.c"));
  CHECK(same(found("{a.{c,h},b.{h,c}}", GLOB_BRACE | GLOB_NOSORT), "a.c b.h b.c") && same(found("{b,a}.c", 0), "!3"));
  CHECK(same(found("{}", GLOB_BRACE | GLOB_NOCHECK), "{}") && same(found("", 0), "!3"));
  CHECK(setenv("HOME", "/data/g", 1) == 0 && same(found("~/*.h", GLOB_TILDE), "/data/g/b.h") && same(found("~/*.h", 0), "!3"));
  CHECK(same(found("~root/dat[a]", GLOB_TILDE), "//data") && same(found("~nobody here", GLOB_TILDE | GLOB_NOCHECK), "~nobody here"));
  CHECK(unsetenv("HOME") == 0);
  // Added to, with room at the start.
  glob_t g;
  memset(&g, 0, sizeof g);
  g.gl_offs = 2;
  CHECK(glob("a.c", GLOB_DOOFFS, NULL, &g) == 0 && glob("*.h", GLOB_DOOFFS | GLOB_APPEND, NULL, &g) == 0);
  CHECK(g.gl_pathc == 2 && g.gl_matchc == 1 && !g.gl_pathv[0] && !g.gl_pathv[1] && same(g.gl_pathv[2], "a.c") && same(g.gl_pathv[3], "b.h") && !g.gl_pathv[4]);
  CHECK(g.gl_flags & GLOB_MAGCHAR);
  globfree(&g);
  // Read through the caller's functions, whose errors it judges.
  memset(&g, 0, sizeof g);
  g.gl_opendir = theirs_open, g.gl_readdir = theirs_read, g.gl_closedir = theirs_close, g.gl_lstat = lstat, g.gl_stat = stat;
  g_opened = g_closed = g_failures = 0;
  CHECK(glob("/data/g/s*/a*", GLOB_ALTDIRFUNC | GLOB_MARK, NULL, &g) == 0 && g.gl_pathc == 1 && same(g.gl_pathv[0], "/data/g/sub/a.c") && g_opened == 2 && g_closed == 2);
  globfree(&g);
  CHECK(glob("/data/g/s*", GLOB_ALTDIRFUNC | GLOB_MARK, NULL, &g) == 0 && g.gl_pathc == 1 && same(g.gl_pathv[0], "/data/g/sub/"));
  globfree(&g);
  g.gl_opendir = refuses;
  CHECK(glob("/data/g/*", GLOB_ALTDIRFUNC, on_failure, &g) == GLOB_NOMATCH && g_failures == 1);
  CHECK(glob("/data/g/*", GLOB_ALTDIRFUNC, on_failure, &g) == GLOB_ABORTED && glob("/data/g/*", GLOB_ALTDIRFUNC | GLOB_ERR, NULL, &g) == GLOB_ABORTED);
  // Limits.
  memset(&g, 0, sizeof g);
  g.gl_matchc = 1;
  CHECK(glob("*", GLOB_LIMIT, NULL, &g) == GLOB_NOSPACE && errno == E2BIG);
  globfree(&g);
  CHECK(chdir("/") == 0);
  for (unsigned i = 0; i < 8; ++i) unlink(kFiles[i]);
  CHECK(rmdir("/data/g/sub") == 0 && rmdir("/data/g") == 0);
  return 0;
}

// --- Waits with a mask ----------------------------------------------------------------------------------------

struct pollfd { int fd; short events, revents; };
struct sigaction { int sa_flags; void (*sa_handler)(int); uint64_t sa_mask; void (*sa_restorer)(void); };
extern int poll(struct pollfd*, uint64_t, int), ppoll(struct pollfd*, uint64_t, const struct timespec*, const uint64_t*);
extern int select(int, uint64_t*, uint64_t*, uint64_t*, struct timespec*), pselect(int, uint64_t*, uint64_t*, uint64_t*, const struct timespec*, const uint64_t*);
extern int epoll_ctl(int, int, int, struct epoll_event*), epoll_wait(int, struct epoll_event*, int, int), epoll_pwait(int, struct epoll_event*, int, int, const uint64_t*);
extern int epoll_pwait2(int, struct epoll_event*, int, const struct timespec*, const uint64_t*);
extern int sigaction(int, const struct sigaction*, struct sigaction*), pthread_sigmask(int, const uint64_t*, uint64_t*), raise(int);
extern int __ppoll_chk(struct pollfd*, uint64_t, const struct timespec*, const uint64_t*, size_t);
enum { SIGUSR1 = 10 };

static volatile int g_signals, g_waiting;
static int g_pipe[2], g_epoll;
static void count_signal(int sig) { (void)sig; g_signals = g_signals + 1; }

// Each kind of wait, without end, on a pipe that stays empty: the line of an unexpected result.
static int wait_forever(long kind) {
  struct pollfd p = {g_pipe[0], 1, 0};
  struct epoll_event event;
  uint64_t set[16] = {0};
  const uint64_t nothing = 0;
  set[g_pipe[0] / 64] = 1ull << (g_pipe[0] % 64);
  const uint64_t bits = set[g_pipe[0] / 64];
  g_waiting = 1;
  errno = 0;
  switch (kind) {
    case 0: CHECK(poll(&p, 1, -1) == -1); break;
    case 1: CHECK(ppoll(&p, 1, NULL, &nothing) == -1); break;
    case 2: CHECK(select(g_pipe[0] + 1, set, NULL, NULL, NULL) == -1 && set[g_pipe[0] / 64] == bits); break;
    case 3: CHECK(pselect(g_pipe[0] + 1, set, NULL, NULL, NULL, &nothing) == -1 && set[g_pipe[0] / 64] == bits); break;
    case 4: CHECK(epoll_wait(g_epoll, &event, 1, -1) == -1); break;
    case 5: CHECK(epoll_pwait(g_epoll, &event, 1, -1, &nothing) == -1); break;
    default: CHECK(epoll_pwait2(g_epoll, &event, 1, NULL, &nothing) == -1); break;
  }
  CHECK(errno == EINTR && g_signals == 1);
  return 0;
}
static void* waiter(void* argument) {
  const long kind = (long)argument;
  const uint64_t usr1 = 1ull << (SIGUSR1 - 1);
  uint64_t after = 0;
  // Blocked but for the wait itself, where it has a mask.
  if (kind & 1 || kind > 5) pthread_sigmask(0, &usr1, NULL);
  const int line = wait_forever(kind);
  pthread_sigmask(0, NULL, &after);
  if (!line && (after & usr1) != (kind & 1 || kind > 5 ? usr1 : 0)) return (void*)(long)__LINE__;
  return (void*)(long)line;
}
int waits(void) {
  const uint64_t usr1 = 1ull << (SIGUSR1 - 1), nothing = 0;
  struct sigaction action = {0, count_signal, 0, NULL}, before;
  struct epoll_event event = {1, 5};
  CHECK(sigaction(SIGUSR1, &action, &before) == 0 && pipe2(g_pipe, 0) == 0);
  g_epoll = epoll_create1(0);
  CHECK(epoll_ctl(g_epoll, 1, g_pipe[0], &event) == 0);
  for (long kind = 0; kind < 7; ++kind) {
    pthread_t thread;
    void* line = NULL;
    g_signals = g_waiting = 0;
    CHECK(pthread_create(&thread, NULL, waiter, (void*)kind) == 0);
    while (!g_waiting) usleep(1000);
    usleep(20000);
    CHECK(!g_signals && pthread_kill(thread, SIGUSR1) == 0 && pthread_join(thread, &line) == 0);
    if (line) return (int)(long)line * 10 + (int)kind;
  }
  // A signal pending before the wait: delivered by it, and only by it.
  struct pollfd p = {g_pipe[0], 1, 0};
  const struct timespec soon = {0, 30000000}, bad = {0, 1000000000};
  g_signals = 0;
  CHECK(pthread_sigmask(0, &usr1, NULL) == 0 && raise(SIGUSR1) == 0 && !g_signals);
  CHECK(ppoll(&p, 1, &soon, &usr1) == 0 && !g_signals);
  FAILS(ppoll(&p, 1, NULL, &nothing), EINTR);
  CHECK(g_signals == 1);
  // Something ready comes first.
  CHECK(write(g_pipe[1], "x", 1) == 1 && raise(SIGUSR1) == 0);
  CHECK(ppoll(&p, 1, NULL, &nothing) == 1 && p.revents == 1 && g_signals == 1);
  CHECK(epoll_pwait2(g_epoll, &event, 1, &soon, &nothing) == 1 && event.events == 1 && event.data == 5 && g_signals == 1);
  CHECK(pthread_sigmask(1, &usr1, NULL) == 0 && g_signals == 2);
  uint64_t in[16] = {0}, out[16] = {0};
  in[g_pipe[0] / 64] |= 1ull << (g_pipe[0] % 64);
  out[g_pipe[1] / 64] |= 1ull << (g_pipe[1] % 64);
  const int highest = g_pipe[0] > g_pipe[1] ? g_pipe[0] : g_pipe[1];
  CHECK(pselect(highest + 1, in, out, NULL, NULL, NULL) == 2 && in[g_pipe[0] / 64] && out[g_pipe[1] / 64]);
  // Times.
  char c;
  CHECK(read(g_pipe[0], &c, 1) == 1);
  CHECK(ppoll(&p, 1, &soon, NULL) == 0 && __ppoll_chk(&p, 1, &soon, NULL, sizeof p) == 0);
  struct timespec micro = {0, 20000};  // struct timeval
  CHECK(select(highest + 1, in, NULL, NULL, &micro) == 0 && !in[g_pipe[0] / 64] && micro.tv_sec == 0 && micro.tv_nsec == 0);
  FAILS(ppoll(&p, 1, &bad, NULL), EINVAL);
  FAILS(pselect(0, NULL, NULL, NULL, &bad, NULL), EINVAL);
  FAILS(pselect(-1, NULL, NULL, NULL, NULL, NULL), EINVAL);
  FAILS(epoll_pwait2(g_epoll, &event, 1, &bad, NULL), EINVAL);
  FAILS(epoll_pwait2(g_epoll, &event, 0, NULL, NULL), EINVAL);
  CHECK(close(g_epoll) == 0 && close(g_pipe[0]) == 0 && close(g_pipe[1]) == 0 && sigaction(SIGUSR1, &before, NULL) == 0);
  return 0;
}

// --- Terminals: none here -------------------------------------------------------------------------------------

struct termios { unsigned c_iflag, c_oflag, c_cflag, c_lflag; unsigned char c_line, c_cc[19]; };
extern unsigned cfgetispeed(const struct termios*), cfgetospeed(const struct termios*);
extern int cfsetspeed(struct termios*, unsigned), cfsetispeed(struct termios*, unsigned), cfsetospeed(struct termios*, unsigned);
extern void cfmakeraw(struct termios*);
extern int tcgetattr(int, struct termios*), tcsetattr(int, int, const struct termios*), tcdrain(int), tcflow(int, int), tcflush(int, int), tcsendbreak(int, int);
extern int tcgetpgrp(int), tcsetpgrp(int, int), tcgetsid(int), tcgetwinsize(int, void*), tcsetwinsize(int, const void*);
extern int posix_openpt(int), getpt(void), grantpt(int), unlockpt(int), ptsname_r(int, char*, size_t), ttyname_r(int, char*, size_t);
extern char *ptsname(int), *ttyname(int);
extern int openpty(int*, int*, char*, const struct termios*, const void*), forkpty(int*, char*, const struct termios*, const void*), login_tty(int);

int terminals(void) {
  struct termios t;
  char buf[32];
  memset(&t, 0xff, sizeof t);
  CHECK(cfsetspeed(&t, 0x1002) == 0 && cfgetispeed(&t) == 0x1002 && cfgetospeed(&t) == 0x1002);  // B115200
  FAILS(cfsetspeed(&t, 0x2000), EINVAL);
  CHECK(cfsetispeed(&t, 13) == 0 && cfsetospeed(&t, 13) == 0 && cfgetospeed(&t) == 13);
  cfmakeraw(&t);
  CHECK(t.c_iflag == ~02753u && t.c_oflag == ~1u && t.c_lflag == ~0100113u && (t.c_cflag & 0460) == 060 && t.c_cc[6] == 1 && t.c_cc[5] == 0 && t.c_cc[4] == 0xff);
  CHECK(make("/data/tty", "") == 0);
  const int fd = open("/data/tty", O_RDWR);
  FAILS(tcgetattr(fd, &t), ENOTTY);
  FAILS(tcsetattr(fd, 0, &t), ENOTTY);
  FAILS(tcsetattr(fd, 3, &t), EINVAL);
  FAILS(tcdrain(fd), ENOTTY);
  FAILS(tcflow(fd, 0), ENOTTY);
  FAILS(tcflush(fd, 0), ENOTTY);
  FAILS(tcsendbreak(fd, 0), ENOTTY);
  FAILS(tcgetpgrp(fd), ENOTTY);
  FAILS(tcsetpgrp(fd, 1), ENOTTY);
  FAILS(tcgetsid(fd), ENOTTY);
  FAILS(tcgetwinsize(fd, buf), ENOTTY);
  FAILS(tcsetwinsize(fd, buf), ENOTTY);
  FAILS(unlockpt(fd), ENOTTY);
  FAILS(login_tty(fd), ENOTTY);
  CHECK(grantpt(fd) == 0 && ptsname_r(fd, buf, sizeof buf) == ENOTTY && ptsname_r(fd, NULL, 0) == EINVAL && !ptsname(fd));
  CHECK(ttyname_r(fd, buf, sizeof buf) == ENOTTY && ttyname_r(fd, NULL, 0) == EINVAL && !ttyname(fd));
  int one, two;
  CHECK(posix_openpt(O_RDWR) == -1 && getpt() == -1 && openpty(&one, &two, NULL, NULL, NULL) == -1 && forkpty(&one, NULL, NULL, NULL) == -1);
  CHECK(close(fd) == 0 && ttyname_r(fd, buf, sizeof buf) == EBADF);
  FAILS(tcgetattr(fd, &t), EBADF);
  CHECK(unlink("/data/tty") == 0);
  return 0;
}
