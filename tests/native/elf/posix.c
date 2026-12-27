// Library of the bionic tests (test_bionic.cpp, bionic_posix_*): what libc++_shared.so and other
// NDK libraries need of libc beyond the basics: locales, multibyte and wide characters, sscanf,
// directories and paths, read-write locks, timed waits, sysconf, strftime, dl_iterate_phdr,
// syscall and the pre-API 23 __sF array. Declarations are bionic's (android-17.0.0_r1), LP64.
// Each function returns 0, or the number of the first check that failed.
#include <stddef.h>
#include <stdint.h>

typedef struct __sFILE FILE;
extern FILE* stdout;
extern char __sF[];
extern int* __errno(void);
#define errno (*__errno())
typedef struct __locale_t* locale_t;
#define LC_GLOBAL_LOCALE ((locale_t)-1L)
#define LC_ALL 6
#define LC_ALL_MASK 0x1fbf
struct lconv { char* decimal_point; char* thousands_sep; };
typedef struct { uint8_t seq[4]; char reserved[4]; } mbstate_t;
typedef int wint_t;

extern size_t strlen(const char*);
extern int strcmp(const char*, const char*);
extern int snprintf(char*, size_t, const char*, ...);
extern locale_t newlocale(int, const char*, locale_t);
extern locale_t uselocale(locale_t);
extern void freelocale(locale_t);
extern char* setlocale(int, const char*);
extern struct lconv* localeconv(void);
extern size_t __ctype_get_mb_cur_max(void);
extern int isdigit_l(int, locale_t);
extern int toupper_l(int, locale_t);
extern size_t mbrtowc(wchar_t*, const char*, size_t, mbstate_t*);
extern size_t wcrtomb(char*, wchar_t, mbstate_t*);
extern size_t mbsrtowcs(wchar_t*, const char**, size_t, mbstate_t*);
extern size_t wcslen(const wchar_t*);
extern long wcstol(const wchar_t*, wchar_t**, int);
extern wint_t towupper(wint_t);
extern int iswalpha(wint_t);
extern int iswspace(wint_t);
extern int sscanf(const char*, const char*, ...);
extern int swprintf(wchar_t*, size_t, const wchar_t*, ...);

struct dirent { uint64_t d_ino; int64_t d_off; unsigned short d_reclen; unsigned char d_type; char d_name[256]; };
typedef struct DIR DIR;
extern DIR* opendir(const char*);
extern struct dirent* readdir(DIR*);
extern int closedir(DIR*);
extern int mkdir(const char*, unsigned);
extern int open(const char*, int, ...);
extern long write(int, const void*, size_t);
extern int close(int);
extern char* realpath(const char*, char*);
extern int truncate(const char*, long);
struct stat { uint64_t st_dev, st_ino, st_nlink; unsigned st_mode, st_uid, st_gid, pad; uint64_t st_rdev; long st_size, st_blksize, st_blocks; long t[6]; long pad3[3]; };
extern int stat(const char*, struct stat*);
struct statvfs { unsigned long f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail, f_fsid, f_flag, f_namemax; uint32_t r[6]; };
extern int statvfs(const char*, struct statvfs*);
extern long pathconf(const char*, int);

typedef struct { int32_t state[14]; } pthread_rwlock_t;
typedef struct { int32_t state[12]; } pthread_cond_t;
typedef struct { int32_t state[10]; } pthread_mutex_t;
struct timespec { long tv_sec, tv_nsec; };
extern int pthread_rwlock_rdlock(pthread_rwlock_t*);
extern int pthread_rwlock_wrlock(pthread_rwlock_t*);
extern int pthread_rwlock_tryrdlock(pthread_rwlock_t*);
extern int pthread_rwlock_trywrlock(pthread_rwlock_t*);
extern int pthread_rwlock_unlock(pthread_rwlock_t*);
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_cond_timedwait(pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
extern int pthread_join(long, void**);
extern long pthread_self(void);

extern long sysconf(int);
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; long tm_gmtoff; const char* tm_zone; };
extern size_t strftime(char*, size_t, const char*, const struct tm*);
extern struct tm* gmtime_r(const long*, struct tm*);
extern long timegm(struct tm*);
struct dl_phdr_info { uint64_t addr; const char* name; const void* phdr; uint16_t phnum; };
extern int dl_iterate_phdr(int (*)(struct dl_phdr_info*, size_t, void*), void*);
extern long syscall(long, ...);
extern int clock_gettime(int, struct timespec*);
extern int gettid(void);

int locales(void) {
  if (uselocale(0) != LC_GLOBAL_LOCALE) return 1;
  if (__ctype_get_mb_cur_max() != 4) return 2;
  locale_t c = newlocale(LC_ALL_MASK, "C", 0);
  if (!c) return 3;
  uselocale(c);
  if (__ctype_get_mb_cur_max() != 1) return 4;
  if (!isdigit_l('7', c) || toupper_l('q', c) != 'Q') return 5;
  uselocale(LC_GLOBAL_LOCALE);
  freelocale(c);
  errno = 0;
  if (newlocale(LC_ALL_MASK, "fr_FR.UTF-8", 0) || errno != 2) return 6;  // ENOENT
  if (strcmp(setlocale(LC_ALL, "C"), "C") != 0 || __ctype_get_mb_cur_max() != 1) return 7;
  if (strcmp(setlocale(LC_ALL, ""), "C.UTF-8") != 0 || __ctype_get_mb_cur_max() != 4) return 8;
  if (strcmp(localeconv()->decimal_point, ".") != 0) return 9;
  return 0;
}

int wide(void) {
  mbstate_t st = {{0}};
  wchar_t wc = 0;
  if (mbrtowc(&wc, "\xc3\xa9", 2, &st) != 2 || wc != 0xe9) return 1;
  if (mbrtowc(&wc, "\xe2\x82", 2, &st) != (size_t)-2) return 2;  // incomplete: kept in the state
  if (mbrtowc(&wc, "\xac", 1, &st) != 1 || wc != 0x20ac) return 3;
  if (mbrtowc(&wc, "\xff", 1, &st) != (size_t)-1 || errno != 84) return 4;  // EILSEQ
  char buf[8];
  if (wcrtomb(buf, 0x1f600, 0) != 4 || (unsigned char)buf[0] != 0xf0 || (unsigned char)buf[3] != 0x80) return 5;
  const char* src = "a\xc3\xa9\xe2\x82\xac";
  wchar_t out[8];
  if (mbsrtowcs(out, &src, 8, 0) != 3 || src || out[2] != 0x20ac || wcslen(out) != 3) return 6;
  wchar_t* end;
  if (wcstol(L"  -42x", &end, 10) != -42 || *end != L'x') return 7;
  if (towupper(0xe9) != 0xc9 || !iswalpha(0x3b1) || iswalpha(L'1') || !iswspace(0x2003)) return 8;
  wchar_t w[16];
  if (swprintf(w, 16, L"%d-%s", 42, "ok") != 5 || w[2] != L'-' || w[4] != L'k') return 9;
  if (swprintf(w, 3, L"%d", 12345) != -1) return 10;
  return 0;
}

int scanning(void) {
  int i = 0, n = 0, h = 0;
  char word[8], set[8];
  double d = 0;
  if (sscanf("12 abcdef 3.5 0x1f [xy]", "%d %3s%*s %lf %i [%[^]]]%n", &i, word, &d, &h, set, &n) != 5) return 1;
  if (i != 12 || strcmp(word, "abc") != 0 || d != 3.5 || h != 31 || strcmp(set, "xy") != 0 || n != 23) return 2;
  if (sscanf("", "%d", &i) != -1) return 3;
  if (sscanf("abc", "%d", &i) != 0) return 4;
  char c[3] = {0};
  if (sscanf("  xyz", "%2c", c) != 1 || c[0] != ' ' || c[1] != ' ') return 5;
  return 0;
}

int directories(const char* base) {
  char dir[256], file[256], path[512], resolved[512];
  snprintf(dir, sizeof dir, "%s/dir", base);
  snprintf(file, sizeof file, "%s/dir/f", base);
  if (mkdir(dir, 0700) != 0) return 1;
  int fd = open(file, 0101 /* O_WRONLY|O_CREAT */, 0600);
  if (fd < 0 || write(fd, "abcdef", 6) != 6 || close(fd) != 0) return 2;
  DIR* d = opendir(dir);
  if (!d) return 3;
  int dot = 0, dotdot = 0, f = 0;
  struct dirent* e;
  while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".")) dot = e->d_type == 4;
    else if (!strcmp(e->d_name, "..")) dotdot = 1;
    else if (!strcmp(e->d_name, "f")) f = e->d_type == 8;
  }
  if (closedir(d) != 0 || !dot || !dotdot || !f) return 4;
  errno = 0;
  if (opendir(file) || errno != 20) return 5;  // ENOTDIR
  snprintf(path, sizeof path, "%s/dir/../dir/./f", base);
  if (!realpath(path, resolved) || strcmp(resolved, file) != 0) return 6;
  if (truncate(file, 2) != 0) return 7;
  struct stat st;
  if (stat(file, &st) != 0 || st.st_size != 2) return 8;
  struct statvfs vfs;
  if (statvfs(dir, &vfs) != 0 || vfs.f_bsize != 4096 || vfs.f_namemax != 255) return 9;
  if (pathconf(dir, 4 /* _PC_NAME_MAX */) != 255) return 10;
  return 0;
}

int locks(void) {
  pthread_rwlock_t rw = {{0}};
  if (pthread_rwlock_rdlock(&rw) || pthread_rwlock_rdlock(&rw)) return 1;
  if (pthread_rwlock_trywrlock(&rw) != 16) return 2;  // EBUSY
  if (pthread_rwlock_unlock(&rw) || pthread_rwlock_unlock(&rw)) return 3;
  if (pthread_rwlock_wrlock(&rw)) return 4;
  if (pthread_rwlock_tryrdlock(&rw) != 16) return 5;
  if (pthread_rwlock_unlock(&rw)) return 6;
  pthread_mutex_t m = {{0}};
  pthread_cond_t c = {{0}};
  struct timespec past = {1, 0};
  if (pthread_mutex_lock(&m) || pthread_cond_timedwait(&c, &m, &past) != 110 || pthread_mutex_unlock(&m)) return 7;
  if (pthread_join(pthread_self(), 0) != 35) return 8;  // EDEADLK
  return 0;
}

static int count_self(struct dl_phdr_info* info, size_t size, void* data) {
  if (size >= sizeof(struct dl_phdr_info) && info->phnum > 0 && info->name && strlen(info->name) > 0) ++*(int*)data;
  return 0;
}

int misc(void) {
  if (sysconf(0x27) != 4096 || sysconf(0x61) < 1) return 1;
  errno = 0;
  if (sysconf(9999) != -1 || errno != 22) return 2;
  struct tm t = {0, 30, 10, 4, 2, 126, 3, 62, 0, 0, "UTC"};
  char buf[64];
  if (strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S %a %b %j %u %Z", &t) != 37 ||
      strcmp(buf, "2026-03-04 10:30:00 Wed Mar 063 3 UTC") != 0)
    return 3;
  if (strftime(buf, 4, "%Y-%m", &t) != 0) return 4;
  int libraries = 0;
  if (dl_iterate_phdr(count_self, &libraries) != 0 || libraries < 1) return 5;
  if (syscall(186 /* gettid */) != gettid()) return 6;
  if ((char*)stdout != __sF + 152) return 7;
  long when = 1772620200;  // 2026-03-04 10:30:00 UTC
  struct tm g;
  if (!gmtime_r(&when, &g) || g.tm_year != 126 || g.tm_mon != 2 || g.tm_mday != 4 || g.tm_hour != 10 || g.tm_min != 30 ||
      g.tm_wday != 3 || g.tm_yday != 62 || strcmp(g.tm_zone, "UTC") != 0)
    return 8;
  struct tm n = {0, 0, 0, 32, 11, 125, 0, 0, 0, 0, 0};  // 32 December 2025: 1 January 2026
  if (timegm(&n) != 1767225600 || n.tm_year != 126 || n.tm_mon != 0 || n.tm_mday != 1 || n.tm_wday != 4) return 9;
  long before = -1;
  if (!gmtime_r(&before, &g) || g.tm_year != 69 || g.tm_hour != 23 || g.tm_sec != 59) return 10;
  // futex(FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG) with an absolute deadline, as abseil's
  // FutexWaiter calls it: another value is EAGAIN, a deadline (CLOCK_MONOTONIC, or CLOCK_REALTIME
  // with FUTEX_CLOCK_REALTIME) ends the wait with ETIMEDOUT; FUTEX_WAKE_BITSET succeeds.
  unsigned word = 5;
  struct timespec at;
  errno = 0;
  if (syscall(202, &word, 9 | 128, 4, (void*)0, (void*)0, 0xffffffffL) != -1 || errno != 11) return 11;
  if (clock_gettime(1 /* CLOCK_MONOTONIC */, &at) != 0) return 12;
  at.tv_nsec += 20000000;
  if (at.tv_nsec >= 1000000000) { at.tv_sec++; at.tv_nsec -= 1000000000; }
  errno = 0;
  if (syscall(202, &word, 9 | 128, 5, &at, (void*)0, 0xffffffffL) != -1 || errno != 110) return 13;
  if (clock_gettime(0 /* CLOCK_REALTIME */, &at) != 0) return 14;
  at.tv_sec -= 1;
  errno = 0;
  if (syscall(202, &word, 9 | 128 | 256, 5, &at, (void*)0, 0xffffffffL) != -1 || errno != 110) return 15;
  if (syscall(202, &word, 10 | 128, 1, (void*)0, (void*)0, 0xffffffffL) < 0) return 16;
  return 0;
}

// --- Threads --------------------------------------------------------------------------------------

typedef long pthread_t;
typedef struct { uint32_t flags; void* base; size_t size, guard; int32_t policy, priority; char r[16]; } pthread_attr_t;
extern int pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
extern int pthread_detach(pthread_t);
extern void pthread_exit(void*);
extern int pthread_equal(pthread_t, pthread_t);
extern int pthread_attr_init(pthread_attr_t*);
extern int pthread_attr_setdetachstate(pthread_attr_t*, int);
extern int pthread_attr_setstacksize(pthread_attr_t*, size_t);
extern int pthread_attr_destroy(pthread_attr_t*);
extern int pthread_getattr_np(pthread_t, pthread_attr_t*);
extern int pthread_attr_getstacksize(const pthread_attr_t*, size_t*);
extern int pthread_setname_np(pthread_t, const char*);
extern int pthread_getname_np(pthread_t, char*, size_t);
typedef int pthread_key_t;
extern int pthread_key_create(pthread_key_t*, void (*)(void*));
extern int pthread_setspecific(pthread_key_t, const void*);
extern void* pthread_getspecific(pthread_key_t);
extern int pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
extern int pthread_cond_signal(pthread_cond_t*);
extern int usleep(unsigned);

static pthread_key_t key;
static int destructed;
static pthread_mutex_t lock = {{0}};
static pthread_cond_t done_cond = {{0}};
static int detached_done;
static void on_destruct(void* v) { destructed += (int)(long)v; }

static void* worker(void* arg) {
  pthread_setspecific(key, (void*)5L);       // run by the destructor at the thread's end
  char buf[32];
  snprintf(buf, sizeof buf, "%d", *(int*)arg);  // a stack-protected frame on a new thread
  return (void*)(long)(*(int*)arg * 2 + (pthread_getspecific(key) == (void*)5L));
}
static void* exiting(void* arg) {
  pthread_setspecific(key, (void*)7L);
  pthread_exit((void*)99L);
  return 0;
}
static void* detached(void* arg) {
  pthread_mutex_lock(&lock);
  detached_done = 1;
  pthread_cond_signal(&done_cond);
  pthread_mutex_unlock(&lock);
  return 0;
}

int threads(void) {
  if (pthread_key_create(&key, on_destruct)) return 1;
  pthread_t t;
  int arg = 20;
  void* result = 0;
  if (pthread_create(&t, 0, worker, &arg) || pthread_join(t, &result) || (long)result != 41) return 2;
  if (destructed != 5) return 3;
  if (pthread_create(&t, 0, exiting, 0) || pthread_join(t, &result) || (long)result != 99 || destructed != 12) return 4;
  if (pthread_join(t, 0) == 0) return 5;  // joined already: its record is gone (ESRCH or EINVAL)
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  if (pthread_attr_setdetachstate(&attr, 1) || pthread_attr_setstacksize(&attr, 256 * 1024)) return 6;
  pthread_mutex_lock(&lock);
  if (pthread_create(&t, &attr, detached, 0)) return 7;
  while (!detached_done) pthread_cond_wait(&done_cond, &lock);
  pthread_mutex_unlock(&lock);
  pthread_attr_destroy(&attr);
  if (pthread_join(t, 0) != 22) return 8;  // EINVAL: detached
  pthread_t self = pthread_self();
  if (!pthread_equal(self, pthread_self())) return 9;
  pthread_attr_t mine;
  size_t size = 0;
  if (pthread_getattr_np(self, &mine) || pthread_attr_getstacksize(&mine, &size) || size < 16384) return 10;
  char name[16];
  if (pthread_setname_np(self, "aa-test") || pthread_getname_np(self, name, sizeof name) || strcmp(name, "aa-test") != 0) return 11;
  if (pthread_setname_np(self, "a-name-much-too-long") != 34) return 12;  // ERANGE
  return 0;
}

// --- Memory mappings ------------------------------------------------------------------------------

extern void* mmap(void*, size_t, int, int, int, long);
extern int munmap(void*, size_t);
extern int mprotect(void*, size_t, int);
extern int madvise(void*, size_t, int);
extern int msync(void*, size_t, int);
extern void* mremap(void*, size_t, size_t, int, ...);
extern long pread(int, void*, size_t, long);
#define MAP_FAILED ((void*)-1)

int mappings(const char* base) {
  char* p = mmap(0, 3 * 4096, 3, 0x22 /* MAP_PRIVATE|MAP_ANONYMOUS */, -1, 0);
  if (p == MAP_FAILED || p[0] != 0 || p[3 * 4096 - 1] != 0) return 1;
  p[0] = 'a';
  p[4096] = 'b';
  p[2 * 4096] = 'c';
  if (munmap(p + 4096, 4096)) return 2;  // the middle page only
  if (p[0] != 'a' || p[2 * 4096] != 'c') return 3;
  if (mprotect(p, 4096, 1 /* PROT_READ */)) return 4;
  if (madvise(p + 2 * 4096, 4096, 4 /* MADV_DONTNEED */) || p[2 * 4096] != 0) return 5;
  if (munmap(p, 3 * 4096)) return 6;
  char* q = mmap(0, 4096, 3, 0x22, -1, 0);
  q[10] = 'q';
  q = mremap(q, 4096, 5 * 4096, 1 /* MREMAP_MAYMOVE */);
  if (q == MAP_FAILED || q[10] != 'q' || q[5 * 4096 - 1] != 0) return 7;
  munmap(q, 5 * 4096);
  // A file: private (a copy) and shared (written back).
  char path[256];
  snprintf(path, sizeof path, "%s/mapped", base);
  int fd = open(path, 0102 /* O_RDWR|O_CREAT */, 0600);
  if (fd < 0 || write(fd, "0123456789", 10) != 10) return 8;
  char* priv = mmap(0, 10, 3, 0x02 /* MAP_PRIVATE */, fd, 0);
  if (priv == MAP_FAILED || priv[3] != '3' || priv[10] != 0) return 9;
  priv[0] = 'X';
  char* shared = mmap(0, 10, 3, 0x01 /* MAP_SHARED */, fd, 0);
  if (shared == MAP_FAILED || shared[0] != '0') return 10;
  shared[1] = 'Y';
  if (msync(shared, 10, 4 /* MS_SYNC */)) return 11;
  char back[10];
  if (pread(fd, back, 10, 0) != 10 || back[0] != '0' || back[1] != 'Y') return 12;
  shared[2] = 'Z';
  munmap(shared, 10);
  munmap(priv, 10);
  if (pread(fd, back, 10, 0) != 10 || back[2] != 'Z') return 13;
  close(fd);
  errno = 0;
  if (mmap(0, 10, 1, 0x02, 12345, 0) != MAP_FAILED || errno != 9) return 14;  // EBADF
  return 0;
}

// --- Sockets --------------------------------------------------------------------------------------

struct sockaddr { unsigned short family; char data[14]; };
struct sockaddr_in { unsigned short family; unsigned short port; uint32_t addr; char zero[8]; };
struct sockaddr_in6 { unsigned short family; unsigned short port; uint32_t flowinfo; unsigned char addr[16]; uint32_t scope; };
struct pollfd { int fd; short events, revents; };
struct addrinfo { int flags, family, socktype, protocol; unsigned addrlen; char* canonname; struct sockaddr* addr; struct addrinfo* next; };
extern int socket(int, int, int);
extern int bind(int, const struct sockaddr*, unsigned);
extern int listen(int, int);
extern int accept(int, struct sockaddr*, unsigned*);
extern int connect(int, const struct sockaddr*, unsigned);
extern int getsockname(int, struct sockaddr*, unsigned*);
extern int getpeername(int, struct sockaddr*, unsigned*);
extern long send(int, const void*, size_t, int);
extern long recv(int, void*, size_t, int);
extern long sendto(int, const void*, size_t, int, const struct sockaddr*, unsigned);
extern long recvfrom(int, void*, size_t, int, struct sockaddr*, unsigned*);
extern long read(int, void*, size_t);
extern int shutdown(int, int);
extern int setsockopt(int, int, int, const void*, unsigned);
extern int getsockopt(int, int, int, void*, unsigned*);
extern int poll(struct pollfd*, unsigned long, int);
extern int pipe(int[2]);
extern int socketpair(int, int, int, int[2]);
extern int getaddrinfo(const char*, const char*, const struct addrinfo*, struct addrinfo**);
extern void freeaddrinfo(struct addrinfo*);
extern const char* gai_strerror(int);
extern const char* inet_ntop(int, const void*, char*, unsigned);
extern int inet_pton(int, const char*, void*);
extern int fcntl(int, int, ...);
extern unsigned short htons(unsigned short);

static int server_fd;
static void* serve(void* arg) {
  int c = accept(server_fd, 0, 0);
  char buf[16] = {0};
  long n = recv(c, buf, sizeof buf, 0);
  send(c, buf, (size_t)n, 0);  // echo
  close(c);
  return (void*)n;
}

int sockets(void) {
  server_fd = socket(2 /* AF_INET */, 1 /* SOCK_STREAM */, 0);
  if (server_fd < 0) return 1;
  int one = 1;
  if (setsockopt(server_fd, 1 /* SOL_SOCKET */, 2 /* SO_REUSEADDR */, &one, 4)) return 2;
  struct sockaddr_in sa = {2, 0, 0, {0}};
  if (inet_pton(2, "127.0.0.1", &sa.addr) != 1) return 3;
  if (bind(server_fd, (struct sockaddr*)&sa, sizeof sa) || listen(server_fd, 1)) return 4;
  unsigned len = sizeof sa;
  if (getsockname(server_fd, (struct sockaddr*)&sa, &len) || sa.family != 2 || sa.port == 0) return 5;
  int type = 0;
  unsigned tlen = 4;
  if (getsockopt(server_fd, 1, 3 /* SO_TYPE */, &type, &tlen) || type != 1) return 6;
  pthread_t t;
  if (pthread_create(&t, 0, serve, 0)) return 7;
  int c = socket(2, 1, 0);
  if (connect(c, (struct sockaddr*)&sa, sizeof sa)) return 8;
  struct sockaddr_in peer;
  len = sizeof peer;
  if (getpeername(c, (struct sockaddr*)&peer, &len) || peer.port != sa.port) return 9;
  if (send(c, "ping", 4, 0) != 4) return 10;
  struct pollfd pf = {c, 1 /* POLLIN */, 0};
  if (poll(&pf, 1, 5000) != 1 || !(pf.revents & 1)) return 11;
  char buf[8] = {0};
  if (read(c, buf, sizeof buf) != 4 || strcmp(buf, "ping") != 0) return 12;  // read(2) on a socket
  void* served = 0;
  pthread_join(t, &served);
  if ((long)served != 4) return 13;
  close(c);
  close(server_fd);
  // UDP on loopback.
  int u = socket(2, 2 /* SOCK_DGRAM */, 0), v = socket(2, 2, 0);
  struct sockaddr_in ua = {2, 0, 0, {0}};
  inet_pton(2, "127.0.0.1", &ua.addr);
  if (bind(u, (struct sockaddr*)&ua, sizeof ua)) return 14;
  len = sizeof ua;
  getsockname(u, (struct sockaddr*)&ua, &len);
  if (sendto(v, "datagram", 8, 0, (struct sockaddr*)&ua, sizeof ua) != 8) return 15;
  struct sockaddr_in from;
  len = sizeof from;
  if (recvfrom(u, buf, sizeof buf, 0, (struct sockaddr*)&from, &len) != 8 || from.family != 2) return 16;
  close(u);
  close(v);
  // Non-blocking: nothing to read yet.
  int p[2];
  if (pipe(p)) return 17;
  if (fcntl(p[0], 4 /* F_SETFL */, 04000 /* O_NONBLOCK */)) return 18;
  errno = 0;
  if (read(p[0], buf, 1) != -1 || errno != 11) return 19;  // EAGAIN
  if (write(p[1], "x", 1) != 1) return 20;
  struct pollfd pp = {p[0], 1, 0};
  if (poll(&pp, 1, 5000) != 1 || read(p[0], buf, 1) != 1 || buf[0] != 'x') return 21;
  close(p[0]);
  close(p[1]);
  int s[2];
  if (socketpair(1 /* AF_UNIX */, 1, 0, s) || write(s[0], "pair", 4) != 4 || read(s[1], buf, 4) != 4) return 22;
  close(s[0]);
  close(s[1]);
  // Names.
  struct addrinfo hints = {0, 2, 1, 0, 0, 0, 0, 0}, *res = 0;
  int rc = getaddrinfo("localhost", "8080", &hints, &res);
  if (rc != 0 || !res || res->family != 2 || res->addrlen != 16) return 23;
  struct sockaddr_in* ra = (struct sockaddr_in*)res->addr;
  char text[64];
  if (ra->port != htons(8080) || !inet_ntop(2, &ra->addr, text, sizeof text) || strcmp(text, "127.0.0.1") != 0) return 24;
  freeaddrinfo(res);
  unsigned char a6[16];
  if (inet_pton(10 /* AF_INET6 */, "::1", a6) != 1 || !inet_ntop(10, a6, text, sizeof text) || strcmp(text, "::1") != 0) return 25;
  if (strcmp(gai_strerror(8), "hostname nor servname provided, or not known") != 0) return 26;
  errno = 0;
  if (socket(1 /* AF_UNIX */, 1, 0) != -1 || errno != 97) return 27;  // EAFNOSUPPORT: no runtime's AF_UNIX hooks here
  return 0;
}

// --- Signals (signals.cpp of the shims) ------------------------------------------------------
typedef unsigned long sigset_t;
struct siginfo_lp64 {
  int si_signo, si_errno, si_code, pad;
  int si_pid;
  unsigned si_uid;
  void* si_value;
  char rest[96];
};
struct sigaction_lp64 {
  int sa_flags;
  void* handler;  // sa_handler or sa_sigaction
  sigset_t sa_mask;
  void (*sa_restorer)(void);
};
struct timespec_lp64 { long tv_sec, tv_nsec; };
extern int sigaction(int, const struct sigaction_lp64*, struct sigaction_lp64*);
extern int sigprocmask(int, const sigset_t*, sigset_t*);
extern int sigpending(sigset_t*);
extern int sigqueue(int, int, void*);
extern int sigtimedwait(const sigset_t*, struct siginfo_lp64*, const struct timespec_lp64*);
extern int raise(int);
extern int pthread_kill(pthread_t, int);
extern int getpid(void);
extern int gettid(void);

static volatile int sig_got, sig_code, sig_count, sig_tid, spin_stop;
static void* volatile sig_value;
static void on_info(int sig, struct siginfo_lp64* info, void* ucontext) {
  (void)ucontext;
  sig_got = sig;
  sig_code = info->si_code;
  sig_value = info->si_value;
  sig_tid = gettid();
  spin_stop = 1;
}
static void on_plain(int sig) { (void)sig; sig_count++; }
static volatile int spinner_tid;
static void* spin(void* arg) {
  (void)arg;
  spinner_tid = gettid();
  for (long i = 0; !spin_stop && i < 4000000000L; ++i) {
  }
  return 0;
}

int signals(void) {
  struct sigaction_lp64 act = {4 /* SA_SIGINFO */, (void*)on_info, 0, 0}, old;
  // A signal raised by the thread itself: handled before raise returns, SI_TKILL.
  if (sigaction(10 /* SIGUSR1 */, &act, &old) != 0) return 1;
  if (raise(10) != 0 || sig_got != 10 || sig_code != -6) return 2;
  // sigqueue: the value travels (SI_QUEUE).
  if (sigqueue(getpid(), 10, (void*)42) != 0 || sig_value != (void*)42 || sig_code != -1) return 3;
  // Blocked, a signal stays pending; unblocked, it is delivered.
  struct sigaction_lp64 plain = {0, (void*)on_plain, 0, 0};
  if (sigaction(12 /* SIGUSR2 */, &plain, 0) != 0) return 4;
  sigset_t usr2 = 1UL << (12 - 1), pending = 0;
  if (sigprocmask(0 /* SIG_BLOCK */, &usr2, 0) != 0 || raise(12) != 0 || sig_count != 0) return 5;
  if (sigpending(&pending) != 0 || !(pending & usr2)) return 6;
  if (sigprocmask(1 /* SIG_UNBLOCK */, &usr2, 0) != 0 || sig_count != 1) return 7;
  // sigtimedwait takes a blocked pending signal without its handler.
  struct siginfo_lp64 info;
  struct timespec_lp64 wait = {1, 0};
  sigprocmask(0, &usr2, 0);
  raise(12);
  if (sigtimedwait(&usr2, &info, &wait) != 12 || info.si_signo != 12 || sig_count != 1) return 8;
  sigprocmask(1, &usr2, 0);
  // Another thread, busy in a loop: the signal interrupts it and its handler runs there.
  pthread_t t;
  spin_stop = 0;
  sig_tid = 0;
  if (pthread_create(&t, 0, spin, 0) != 0) return 9;
  while (!spinner_tid) {
  }
  if (pthread_kill(t, 10) != 0) return 10;
  pthread_join(t, 0);
  if (!spin_stop || sig_tid != spinner_tid) return 11;
  // SA_RESETHAND: the handler once, then the default action again.
  struct sigaction_lp64 once = {(int)0x80000000 /* SA_RESETHAND */, (void*)on_plain, 0, 0}, now;
  sig_count = 0;
  if (sigaction(12, &once, 0) != 0 || raise(12) != 0 || sig_count != 1) return 12;
  if (sigaction(12, 0, &now) != 0 || now.handler != 0) return 13;
  // SIGCHLD's default action ignores it; SIGKILL refuses a handler.
  if (raise(17) != 0) return 14;
  if (sigaction(9, &plain, 0) != -1 || errno != 22) return 15;
  sigaction(10, &old, 0);
  return 0;
}

// Faults of this code as signals (signals.cpp): SIGSEGV with its address, left by siglongjmp
// (the signal mask restored); SIGILL (ud2) whose handler moves RIP past the instruction, the
// registers it leaves resumed; SIGFPE of an integer division by zero; setjmp and longjmp.
typedef long sigjmp_buf_lp64[32];
extern int sigsetjmp(sigjmp_buf_lp64, int);
extern void siglongjmp(sigjmp_buf_lp64, int);
extern int setjmp(sigjmp_buf_lp64);
extern void longjmp(sigjmp_buf_lp64, int);
static sigjmp_buf_lp64 fault_jump;
static void* volatile fault_address;
static volatile int fault_code, fault_signal;
static void on_segv(int sig, struct siginfo_lp64* info, void* ucontext) {
  (void)ucontext;
  fault_signal = sig;
  fault_code = info->si_code;
  fault_address = *(void**)&info->si_pid;  // si_addr
  siglongjmp(fault_jump, 7);
}
static void on_ill(int sig, struct siginfo_lp64* info, void* ucontext) {
  (void)info;
  fault_signal = sig;
  long* gregs = (long*)((char*)ucontext + 40);  // uc_mcontext.gregs
  gregs[16] += 2;                              // REG_RIP: past ud2
  gregs[13] = 1234;                            // REG_RAX: seen after the return
}
static void on_fpe(int sig, struct siginfo_lp64* info, void* ucontext) {
  (void)ucontext;
  fault_signal = sig;
  fault_code = info->si_code;
  siglongjmp(fault_jump, 1);
}
__attribute__((noinline)) static void deep_jump(sigjmp_buf_lp64 env, int n) {
  if (n == 0) longjmp(env, 0);
  deep_jump(env, n - 1);
}

int faults(void) {
  // setjmp and longjmp: from four frames down; longjmp(env, 0) returns 1.
  static sigjmp_buf_lp64 env;
  volatile int jumps = 0;
  int r = setjmp(env);
  ++jumps;
  if (jumps == 1) deep_jump(env, 4);
  if (r != 1 || jumps != 2) return 1;
  // SIGSEGV: an unmapped address (SEGV_MAPERR), the handler leaves by siglongjmp.
  struct sigaction_lp64 segv = {4 /* SA_SIGINFO */, (void*)on_segv, 0, 0}, old_segv;
  if (sigaction(11, &segv, &old_segv) != 0) return 2;
  if (sigsetjmp(fault_jump, 1) == 0) {
    *(volatile int*)0x1230 = 5;
    return 3;
  }
  if (fault_signal != 11 || fault_code != 1 || fault_address != (void*)0x1230) return 4;
  // The mask sigsetjmp saved is back: SIGSEGV can be delivered again.
  fault_signal = 0;
  if (sigsetjmp(fault_jump, 1) == 0) {
    *(volatile int*)0x1240 = 5;
    return 5;
  }
  if (fault_signal != 11 || fault_address != (void*)0x1240) return 6;
  sigaction(11, &old_segv, 0);
  // SIGILL: the handler moves RIP past ud2 and sets RAX, the registers resumed.
  struct sigaction_lp64 ill = {4, (void*)on_ill, 0, 0}, old_ill;
  if (sigaction(4, &ill, &old_ill) != 0) return 7;
  long rax = 0;
  fault_signal = 0;
  __asm__ volatile("xor %%eax, %%eax\n ud2\n mov %%rax, %0" : "=r"(rax) : : "rax", "memory");
  if (fault_signal != 4 || rax != 1234) return 8;
  sigaction(4, &old_ill, 0);
  // SIGFPE: an integer division by zero (FPE_INTDIV).
  struct sigaction_lp64 fpe = {4, (void*)on_fpe, 0, 0}, old_fpe;
  if (sigaction(8, &fpe, &old_fpe) != 0) return 9;
  volatile int zero = 0;
  fault_signal = 0;
  if (sigsetjmp(fault_jump, 1) == 0) {
    volatile int q = 10 / zero;
    (void)q;
    return 10;
  }
  if (fault_signal != 8 || fault_code != 1) return 11;
  sigaction(8, &old_fpe, 0);
  return 0;
}

// Shared memory (mman.cpp): memfd_create and libandroid's ASharedMemory. Two MAP_SHARED mappings of
// one descriptor share their bytes (a view of one Windows section each), read() sees them, the
// protection mask only shrinks, and a write mapping is refused once PROT_WRITE is removed.
extern int memfd_create(const char*, unsigned);
extern long pwrite(int, const void*, unsigned long, long), lseek(int, long, int);
extern int ftruncate(int, long);
extern void* mmap(void*, unsigned long, int, int, int, long);
extern int munmap(void*, unsigned long);
extern long read(int, void*, unsigned long);
extern long pread(int, void*, unsigned long, long);
extern int ASharedMemory_create(const char*, unsigned long);
extern unsigned long ASharedMemory_getSize(int);
extern int ASharedMemory_setProt(int, int);

int shared_memory(void) {
  int fd = memfd_create("aa-test", 1 /* MFD_CLOEXEC */);
  if (fd < 0) return 1;
  if (ftruncate(fd, 8192) != 0) return 2;
  volatile char* a = mmap(0, 8192, 3 /* PROT_READ | PROT_WRITE */, 1 /* MAP_SHARED */, fd, 0);
  volatile char* b = mmap(0, 8192, 3, 1, fd, 0);
  if (a == (void*)-1 || b == (void*)-1 || a == b) return 3;
  a[0] = 'A';
  a[8191] = 'Z';
  if (b[0] != 'A' || b[8191] != 'Z') return 4;   // the same memory
  b[100] = 'B';
  if (a[100] != 'B') return 5;
  char got[2] = {0, 0};
  if (pread(fd, got, 1, 100) != 1 || got[0] != 'B') return 6;  // read() sees the mappings' bytes
  // A mapping at an offset (4096: below Windows' 64 KiB granularity).
  volatile char* c = mmap(0, 4096, 1 /* PROT_READ */, 1, fd, 4096);
  if (c == (void*)-1 || c[4095] != 'Z') return 7;
  munmap((void*)a, 8192);
  munmap((void*)c, 4096);
  if (b[0] != 'A') return 8;  // the other mapping stays
  // It grows with ftruncate, which leaves its mappings, and with write.
  if (ftruncate(fd, 1 << 20) != 0) return 15;
  volatile char* d = mmap(0, 1 << 20, 3, 1, fd, 0);
  if (d == (void*)-1 || d[0] != 'A' || d[8191] != 'Z' || d[8192] != 0 || d[(1 << 20) - 1] != 0) return 16;
  if (pwrite(fd, "end", 3, (1 << 20) + 5000) != 3 || lseek(fd, 0, 2) != (1 << 20) + 5003) return 17;
  d[1] = 'D';
  if (b[1] != 'D') return 18;
  // What was cut off reads as zeros.
  if (ftruncate(fd, 1) != 0 || pread(fd, got, 2, 0) != 1 || got[0] != 'A') return 19;
  if (ftruncate(fd, 8192) != 0 || pread(fd, got, 1, 8191) != 1 || got[0] != 0 || d[0] != 'A' || d[1] != 0) return 20;
  munmap((void*)b, 8192);
  munmap((void*)d, 1 << 20);
  close(fd);
  // Written without a size first.
  fd = memfd_create("written", 0);
  if (pread(fd, got, 1, 0) != 0 || write(fd, "ab", 2) != 2 || write(fd, "cd", 2) != 2 || pread(fd, got, 2, 1) != 2) return 21;
  if (got[0] != 'b' || got[1] != 'c' || lseek(fd, 0, 1) != 4) return 22;
  volatile char* e = mmap(0, 4, 1, 1, fd, 0);
  if (e == (void*)-1 || e[3] != 'd') return 23;
  munmap((void*)e, 4);
  close(fd);
  // ASharedMemory: its size, the protection mask reduced, then a write mapping refused.
  int s = ASharedMemory_create("aa-ashmem", 4096);
  if (s < 0 || ASharedMemory_getSize(s) != 4096) return 9;
  volatile char* w = mmap(0, 4096, 3, 1, s, 0);
  if (w == (void*)-1) return 10;
  w[1] = 'w';
  if (ASharedMemory_setProt(s, 1 /* PROT_READ */) != 0) return 11;
  if (ASharedMemory_setProt(s, 3) != -1) return 12;               // protections only removed
  if (mmap(0, 4096, 3, 1, s, 0) != (void*)-1 || errno != 1) return 13;  // EPERM
  volatile char* r = mmap(0, 4096, 1, 1, s, 0);
  if (r == (void*)-1 || r[1] != 'w') return 14;
  munmap((void*)w, 4096);
  munmap((void*)r, 4096);
  close(s);
  return 0;
}
