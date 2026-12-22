// The imports whose arm64 ABI differs from x86_64's (runtime/arm64/guest_abi.cpp, ADR-013, A4):
// struct stat (128 bytes on arm64), open flags (O_DIRECTORY, O_NOFOLLOW at arm64's values),
// fcntl(F_GETFL), epoll_event (16 bytes), syscall numbers (arm64's gettid) and getauxval.
typedef unsigned long size_t;
struct stat {  // bionic's arm64 struct stat
  unsigned long st_dev, st_ino;
  unsigned st_mode, st_nlink, st_uid, st_gid;
  unsigned long st_rdev, pad1;
  long st_size;
  int st_blksize, pad2;
  long st_blocks;
  long times[6];
  unsigned unused[2];
};
struct epoll_event {
  unsigned events;
  unsigned long data;
};
int stat(const char* path, struct stat* st);
int fstat(int fd, struct stat* st);
int open(const char* path, int flags, ...);
int close(int fd);
long write(int fd, const void* p, size_t n);
int fcntl(int fd, int cmd, ...);
int pipe(int fds[2]);
int epoll_create1(int flags);
int epoll_ctl(int epfd, int op, int fd, struct epoll_event* ev);
int epoll_wait(int epfd, struct epoll_event* evs, int max, int timeout);
long syscall(long n, ...);
int gettid(void);
unsigned long getauxval(unsigned long type);

#define O_RDONLY 0
#define O_WRONLY 1
#define O_CREAT 0100
#define O_TRUNC 01000
#define O_NONBLOCK 04000
#define O_DIRECTORY 040000  // arm64
#define O_NOFOLLOW 0100000  // arm64

// Writes 10 bytes to `path`, then checks stat and fstat: the size, a regular file, sentinels after
// the 128 bytes untouched.
long stat_size(const char* path) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return -1;
  write(fd, "0123456789", 10);
  close(fd);
  struct {
    struct stat st;
    long guard;
  } s = {.guard = 0x5A5A};
  if (stat(path, &s.st) != 0) return -2;
  if (s.guard != 0x5A5A || (s.st.st_mode & 0170000) != 0100000 || s.st.st_blksize != 4096) return -3;
  fd = open(path, O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return -4;
  struct stat f;
  int r = fstat(fd, &f);
  close(fd);
  if (r != 0) return -5;
  if (f.st_size != s.st.st_size) return -6;
  if ((f.st_mode & 0170000) != 0100000) return -7;
  if (f.st_ino != s.st.st_ino) return -8;
  return s.st.st_size;
}

// O_DIRECTORY at arm64's value: a directory opens, a file is refused (ENOTDIR).
long directory_flags(const char* dir, const char* file) {
  int d = open(dir, O_RDONLY | O_DIRECTORY);
  if (d < 0) return -1;
  close(d);
  int f = open(file, O_RDONLY | O_DIRECTORY);
  if (f >= 0) return -2;
  return 1;
}

// F_GETFL gives back arm64's O_NONBLOCK; epoll reports a readable pipe with its 64-bit data.
long flags_and_epoll(void) {
  int p[2];
  if (pipe(p) != 0) return -1;
  fcntl(p[0], 4 /* F_SETFL */, O_NONBLOCK);
  if (!(fcntl(p[0], 3 /* F_GETFL */) & O_NONBLOCK)) return -2;
  int ep = epoll_create1(0);
  struct epoll_event ev = {1 /* EPOLLIN */, 0x123456789ABCDEFul};
  if (epoll_ctl(ep, 1 /* ADD */, p[0], &ev) != 0) return -3;
  write(p[1], "x", 1);
  struct epoll_event out[2] = {{0, 0}, {0, 0}};
  int n = epoll_wait(ep, out, 2, 1000);
  close(ep);
  close(p[0]);
  close(p[1]);
  if (n != 1 || out[0].data != 0x123456789ABCDEFul || !(out[0].events & 1)) return -4;
  return 1;
}

// syscall(__NR_gettid), arm64's 178, and getauxval(AT_HWCAP): FP and ASIMD, no ATOMICS.
long ids_and_hwcap(void) {
  if (syscall(178) != gettid()) return -1;
  unsigned long hw = getauxval(16);
  if ((hw & 3) != 3 || (hw & (1ul << 8))) return -2;
  return 1;
}

// setjmp and longjmp (AArch64 code of the translator): a jump from five frames down, the value
// returned by setjmp the second time, 0 turned into 1, callee-saved registers restored.
typedef long jmp_buf[32];
int setjmp(jmp_buf env);
void longjmp(jmp_buf env, int value);
static jmp_buf jump_buffer;
__attribute__((noinline)) static void deep(int n, int value) {
  if (n == 0) longjmp(jump_buffer, value);
  deep(n - 1, value);
}
long jumps(int value) {
  volatile long count = 0;
  int r = setjmp(jump_buffer);
  ++count;
  if (count == 1) deep(5, value);
  return r * 100 + count;
}
