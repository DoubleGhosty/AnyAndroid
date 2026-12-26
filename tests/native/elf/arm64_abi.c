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

// The floating-point environment (AArch64 code of the translator on the guest's FPCR and FPSR,
// bionic's values: bits/fenv_arm.h). Each step returns its own failure code.
typedef struct {
  unsigned control, status;
} fenv_t;
typedef unsigned fexcept_t;
int fegetround(void);
int fesetround(int round);
int feclearexcept(int excepts);
int fetestexcept(int excepts);
int feraiseexcept(int excepts);
int fegetenv(fenv_t* env);
int fesetenv(const fenv_t* env);
int feholdexcept(fenv_t* env);
int feupdateenv(const fenv_t* env);
int fegetexceptflag(fexcept_t* flags, int excepts);
int fesetexceptflag(const fexcept_t* flags, int excepts);
extern const fenv_t __fe_dfl_env;
#define FE_TONEAREST 0
#define FE_UPWARD 1
#define FE_DOWNWARD 2
#define FE_TOWARDZERO 3
#define FE_INVALID 0x01
#define FE_DIVBYZERO 0x02
#define FE_OVERFLOW 0x04
#define FE_UNDERFLOW 0x08
#define FE_INEXACT 0x10
#define FE_ALL_EXCEPT 0x9f

__attribute__((noinline)) static double quotient(double a, double b) {
  volatile double x = a, y = b;
  return x / y;
}
static unsigned long bits(double d) {
  union {
    double d;
    unsigned long u;
  } v = {d};
  return v.u;
}

long floating_environment(void) {
  fesetenv(&__fe_dfl_env);
  if (fegetround() != FE_TONEAREST) return -1;
  // 1/3 rounds down to nearest: upward is one unit in the last place above, downward and toward
  // zero the same as nearest.
  unsigned long nearest = bits(quotient(1.0, 3.0));
  if (fesetround(FE_UPWARD) != 0 || fegetround() != FE_UPWARD) return -2;
  unsigned long up = bits(quotient(1.0, 3.0));
  if (fesetround(FE_DOWNWARD) != 0 || fegetround() != FE_DOWNWARD) return -3;
  unsigned long down = bits(quotient(1.0, 3.0));
  unsigned long negative_down = bits(quotient(-1.0, 3.0));
  if (fesetround(FE_TOWARDZERO) != 0 || fegetround() != FE_TOWARDZERO) return -4;
  unsigned long zero = bits(quotient(-1.0, 3.0));
  if (nearest != 0x3FD5555555555555ul || up != nearest + 1 || down != nearest) return -5;
  if (negative_down != (0xBFD5555555555555ul + 1) || zero != 0xBFD5555555555555ul) return -6;
  if (fesetround(4) != -1 || fesetround(-1) != -1 || fegetround() != FE_TOWARDZERO) return -7;
  fesetround(FE_TONEAREST);

  // Exceptions: FPSR's cumulative flags.
  feclearexcept(FE_ALL_EXCEPT);
  if (fetestexcept(FE_ALL_EXCEPT) != 0) return -8;
  quotient(1.0, 0.0);
  if (fetestexcept(FE_ALL_EXCEPT) != FE_DIVBYZERO) return -9;
  feclearexcept(FE_DIVBYZERO);
  quotient(0.0, 0.0);
  if (fetestexcept(FE_ALL_EXCEPT) != FE_INVALID) return -10;
  feclearexcept(FE_ALL_EXCEPT);
  quotient(1.0, 3.0);
  if (fetestexcept(FE_ALL_EXCEPT) != FE_INEXACT) return -11;
  feclearexcept(FE_ALL_EXCEPT);
  quotient(1e308, 1e-10);
  if (fetestexcept(FE_OVERFLOW | FE_INEXACT) != (FE_OVERFLOW | FE_INEXACT)) return -12;
  feclearexcept(FE_ALL_EXCEPT);
  if (feraiseexcept(FE_UNDERFLOW | FE_INVALID) != 0 || fetestexcept(FE_ALL_EXCEPT) != (FE_UNDERFLOW | FE_INVALID))
    return -13;

  // Saved and restored flags.
  fexcept_t saved = 0;
  fegetexceptflag(&saved, FE_UNDERFLOW | FE_DIVBYZERO);
  if (saved != FE_UNDERFLOW) return -14;
  feclearexcept(FE_ALL_EXCEPT);
  fesetexceptflag(&saved, FE_ALL_EXCEPT);
  if (fetestexcept(FE_ALL_EXCEPT) != FE_UNDERFLOW) return -15;

  // Whole environments: fegetenv/fesetenv, feholdexcept/feupdateenv.
  fesetround(FE_UPWARD);
  fenv_t env;
  fegetenv(&env);
  if (env.control != (1u << 22) || env.status != FE_UNDERFLOW) return -16;
  fesetenv(&__fe_dfl_env);
  if (fegetround() != FE_TONEAREST || fetestexcept(FE_ALL_EXCEPT) != 0) return -17;
  fesetenv(&env);
  if (fegetround() != FE_UPWARD || fetestexcept(FE_ALL_EXCEPT) != FE_UNDERFLOW) return -18;
  fenv_t held;
  if (feholdexcept(&held) != 0 || fetestexcept(FE_ALL_EXCEPT) != 0) return -19;
  fesetround(FE_DOWNWARD);
  quotient(1.0, 0.0);
  feupdateenv(&held);  // back to upward, underflow kept, divide-by-zero raised again
  if (fegetround() != FE_UPWARD || fetestexcept(FE_ALL_EXCEPT) != (FE_UNDERFLOW | FE_DIVBYZERO)) return -20;
  fesetenv(&__fe_dfl_env);
  return 1;
}

// The rounding mode a host callback leaves holds in its caller (one environment per thread).
typedef int (*compare_fn)(const void*, const void*);
void qsort(void* base, size_t n, size_t size, compare_fn compare);
static int compare_and_round(const void* a, const void* b) {
  fesetround(FE_UPWARD);
  return *(const int*)a - *(const int*)b;
}
long rounding_through_callback(void) {
  fesetenv(&__fe_dfl_env);
  int v[2] = {2, 1};
  qsort(v, 2, sizeof v[0], compare_and_round);
  int mode = fegetround();
  fesetenv(&__fe_dfl_env);
  return v[0] == 1 && mode == FE_UPWARD ? 1 : -1;
}

// System calls made directly (SVC #0): the number in X8, the result or -errno in X0.
static long raw(long n, long a, long b, long c, long d) {
  register long x8 __asm__("x8") = n;
  register long x0 __asm__("x0") = a;
  register long x1 __asm__("x1") = b;
  register long x2 __asm__("x2") = c;
  register long x3 __asm__("x3") = d;
  __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
  return x0;
}
int getpid(void);
int read(int fd, void* p, size_t n);
int* __errno(void);
struct timespec {
  long tv_sec, tv_nsec;
};

long raw_syscalls(void) {
  *__errno() = 1234;
  if (raw(178, 0, 0, 0, 0) != gettid()) return -1;  // gettid
  if (raw(172, 0, 0, 0, 0) != getpid()) return -2;  // getpid
  unsigned char random[32] = {0};
  if (raw(278, (long)random, sizeof random, 0, 0) != (long)sizeof random) return -3;  // getrandom
  int nonzero = 0;
  for (int i = 0; i < 32; ++i) nonzero |= random[i];
  if (!nonzero) return -4;
  struct timespec ts = {0, 0};
  if (raw(113, 1 /* CLOCK_MONOTONIC */, (long)&ts, 0, 0) != 0 || (ts.tv_sec == 0 && ts.tv_nsec == 0)) return -5;
  int p[2];
  if (pipe(p) != 0) return -6;
  if (raw(64, p[1], (long)"hey", 3, 0) != 3) return -7;  // write
  char got[4] = {0};
  if (raw(63, p[0], (long)got, 3, 0) != 3 || got[0] != 'h' || got[2] != 'y') return -8;  // read
  if (raw(57, p[1], 0, 0, 0) != 0 || raw(57, p[0], 0, 0, 0) != 0) return -9;  // close
  if (raw(57, p[0], 0, 0, 0) != -9) return -10;  // EBADF, as the kernel returns it
  if (raw(63, 4000, (long)got, 1, 0) != -9) return -11;
  if (*__errno() != 1234) return -12;  // errno untouched
  if (raw(999, 0, 0, 0, 0) != -38) return -13;  // ENOSYS
  // futex: a wake, a wait on a changed word (EAGAIN), a wait that times out (ETIMEDOUT).
  int word = 5;
  if (raw(98, (long)&word, 1 | 128 /* FUTEX_WAKE_PRIVATE */, 1, 0) != 0) return -14;
  if (raw(98, (long)&word, 0 | 128 /* FUTEX_WAIT_PRIVATE */, 4, 0) != -11) return -15;
  struct timespec ms = {0, 1000000};
  if (raw(98, (long)&word, 0 | 128, 5, (long)&ms) != -110) return -16;
  if (raw(101, (long)&ms, 0, 0, 0) != 0) return -17;  // nanosleep
  if (raw(124, 0, 0, 0, 0) != 0) return -18;          // sched_yield
  // openat (56) with arm64's O_DIRECTORY: a file is refused (ENOTDIR).
  if (raw(56, -100 /* AT_FDCWD */, (long)"/data/ten.txt", O_RDONLY | O_DIRECTORY, 0) != -20) return -19;
  long fd = raw(56, -100, (long)"/data/ten.txt", O_RDONLY, 0);
  if (fd < 0 || raw(57, fd, 0, 0, 0) != 0) return -20;
  if (*__errno() != 1234) return -21;
  // bionic's syscall(): -1 and errno.
  if (syscall(63, 4000, got, 1) != -1 || *__errno() != 9) return -22;
  return 1;
}

// mallinfo: a structure of ten words returned in memory (X8), the bytes in use grown by a large
// block while it is held (a block of its own for the system: hblkhd too). The words after the
// structure are left alone.
struct mallinfo {
  size_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost;
};
struct mallinfo mallinfo(void);
void* malloc(size_t n);
void free(void* p);
long mallinfo_counts(void) {
  struct {
    struct mallinfo m;
    long guard;
  } before = {.guard = 0x5A5A};
  before.m = mallinfo();
  if (*(volatile long*)&before.guard != 0x5A5A) return -1;
  if (before.m.uordblks == 0 || before.m.arena == 0) return -2;
  enum { kBig = 8 << 20 };
  char* p = malloc(kBig);
  if (!p) return -3;
  p[0] = 1;
  p[kBig - 1] = 1;
  struct mallinfo during = mallinfo();
  free(p);
  struct mallinfo after = mallinfo();
  // (The host allocates a little between the calls: the block's size with some slack.)
  if (during.uordblks < before.m.uordblks + kBig || during.hblkhd < kBig) return -4;
  if (after.uordblks + kBig / 2 > during.uordblks) return -5;
  return 1;
}

// The C library's own functions given back to it as callbacks: an array of strings sorted by
// strcmp, found by it, a thread's value freed by free.
int strcmp(const char* a, const char* b);
void qsort(void* base, size_t n, size_t size, int (*compare)(const void*, const void*));
void* bsearch(const void* key, const void* base, size_t n, size_t size, int (*compare)(const void*, const void*));
int pthread_key_create(int* key, void (*destructor)(void*));
int pthread_key_delete(int key);
int pthread_setspecific(int key, const void* value);
int pthread_create(long* thread, const void* attr, void* (*start)(void*), void* arg);
int pthread_join(long thread, void** result);
static int g_free_key;
static void* leave_a_block(void* arg) {
  void* p = malloc(100);
  return p && !pthread_setspecific(g_free_key, p) ? arg : 0;
}
long library_functions_as_callbacks(void) {
  char words[5][8] = {"pomme", "banane", "kiwi", "cerise", "abricot"};
  qsort(words, 5, 8, (int (*)(const void*, const void*))strcmp);
  for (int i = 1; i < 5; ++i) {
    if (strcmp(words[i - 1], words[i]) >= 0) return -i;
  }
  if (bsearch("kiwi", words, 5, 8, (int (*)(const void*, const void*))strcmp) != words[3]) return -10;
  long thread;
  void* result = 0;
  if (pthread_key_create(&g_free_key, free)) return -11;
  if (pthread_create(&thread, 0, leave_a_block, words) || pthread_join(thread, &result) || result != words) return -12;
  return pthread_key_delete(g_free_key) ? -13 : 1;
}
