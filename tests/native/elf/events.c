// Library of the bionic tests (test_bionic.cpp, bionic_events_*): what Chromium's Cronet (libcronet
// of microG's GmsCore and of Google's CronetDynamite module) needs of libc beyond posix.c: eventfd,
// epoll and timerfd (its message pumps), condition variables on CLOCK_MONOTONIC, fnmatch, _ctype_,
// mkstemp, statfs, uname, sigaction, CMSG_NXTHDR, getifaddrs, wide characters on a FILE and the
// API 28-29 functions it calls once __builtin_available sees Android 17. Declarations are bionic's
// (android-17.0.0_r1), LP64. Each function returns 0, or the number of the first check that failed.
#include <stddef.h>
#include <stdint.h>

extern int* __errno(void);
#define errno (*__errno())
extern size_t strlen(const char*);
extern int strcmp(const char*, const char*);
extern int memcmp(const void*, const void*, size_t);
extern long read(int, void*, size_t);
extern long write(int, const void*, size_t);
extern int close(int);
extern int pipe(int[2]);
extern int fcntl(int, int, ...);
struct pollfd { int fd; short events, revents; };
extern int poll(struct pollfd*, unsigned long, int);
struct timespec { long tv_sec, tv_nsec; };
extern int clock_gettime(int, struct timespec*);
extern int usleep(unsigned);

// sys/eventfd.h
extern int eventfd(unsigned, int);
extern int eventfd_read(int, uint64_t*);
extern int eventfd_write(int, uint64_t);
// sys/epoll.h: struct epoll_event is packed on x86_64.
struct __attribute__((packed)) epoll_event { uint32_t events; uint64_t data; };
extern int epoll_create(int);
extern int epoll_create1(int);
extern int epoll_ctl(int, int, int, struct epoll_event*);
extern int epoll_wait(int, struct epoll_event*, int, int);
// sys/timerfd.h
struct itimerspec { struct timespec it_interval, it_value; };
extern int timerfd_create(int, int);
extern int timerfd_settime(int, int, const struct itimerspec*, struct itimerspec*);
extern int timerfd_gettime(int, struct itimerspec*);

static long now_ms(void) {
  struct timespec t;
  clock_gettime(1 /* CLOCK_MONOTONIC */, &t);
  return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int eventfds(void) {
  int e = eventfd(3, 04000 /* EFD_NONBLOCK */);
  if (e < 0) return 1;
  struct pollfd p = {e, 1 /* POLLIN */, 0};
  if (poll(&p, 1, 1000) != 1 || !(p.revents & 1)) return 2;
  uint64_t v = 0;
  if (read(e, &v, 8) != 8 || v != 3) return 3;  // the counter, then reset
  errno = 0;
  if (read(e, &v, 8) != -1 || errno != 11) return 4;  // EAGAIN
  p.revents = 0;
  if (poll(&p, 1, 0) != 0) return 5;
  if (eventfd_write(e, 2) || eventfd_write(e, 5)) return 6;
  if (eventfd_read(e, &v) || v != 7) return 7;
  char small[4];
  errno = 0;
  if (read(e, small, 4) != -1 || errno != 22) return 8;  // EINVAL: less than 8 bytes
  v = ~(uint64_t)0;
  errno = 0;
  if (write(e, &v, 8) != -1 || errno != 22) return 9;  // 0xffffffffffffffff is refused
  close(e);
  // EFD_SEMAPHORE: one at a time.
  int s = eventfd(2, 1 /* EFD_SEMAPHORE */ | 04000);
  if (read(s, &v, 8) != 8 || v != 1 || read(s, &v, 8) != 8 || v != 1) return 10;
  errno = 0;
  if (read(s, &v, 8) != -1 || errno != 11) return 11;
  close(s);
  errno = 0;
  if (eventfd(0, 0x40) != -1 || errno != 22) return 12;  // an unknown flag
  return 0;
}

int epolls(void) {
  errno = 0;
  if (epoll_create(0) != -1 || errno != 22) return 1;
  int ep = epoll_create1(02000000 /* EPOLL_CLOEXEC */);
  if (ep < 0) return 2;
  int e = eventfd(0, 04000);
  int p[2];
  if (pipe(p)) return 3;
  struct epoll_event ev = {1 /* EPOLLIN */, 0x1111};
  if (epoll_ctl(ep, 1 /* ADD */, e, &ev)) return 4;
  errno = 0;
  if (epoll_ctl(ep, 1, e, &ev) != -1 || errno != 17) return 5;  // EEXIST
  ev.data = 0x2222;
  if (epoll_ctl(ep, 1, p[0], &ev)) return 6;
  errno = 0;
  if (epoll_ctl(ep, 3 /* MOD */, 999, &ev) != -1 || errno != 9) return 7;  // EBADF
  errno = 0;
  if (epoll_ctl(ep, 1, ep, &ev) != -1 || errno != 22) return 8;  // itself
  struct epoll_event out[4];
  if (epoll_wait(ep, out, 4, 0) != 0) return 9;  // nothing ready
  long start = now_ms();
  if (epoll_wait(ep, out, 4, 150) != 0 || now_ms() - start < 140) return 10;  // the timeout
  eventfd_write(e, 1);
  if (epoll_wait(ep, out, 4, 1000) != 1 || out[0].data != 0x1111 || !(out[0].events & 1)) return 11;
  if (write(p[1], "x", 1) != 1) return 12;
  int n = epoll_wait(ep, out, 4, 1000);
  if (n != 2 || out[0].data + out[1].data != 0x3333) return 13;  // level-triggered: both
  uint64_t v;
  eventfd_read(e, &v);
  // EPOLLONESHOT: reported once, until EPOLL_CTL_MOD.
  ev.events = 1 | (1u << 30);
  ev.data = 0x2222;
  if (epoll_ctl(ep, 3, p[0], &ev)) return 14;
  if (epoll_wait(ep, out, 4, 1000) != 1 || epoll_wait(ep, out, 4, 0) != 0) return 15;
  if (epoll_ctl(ep, 3, p[0], &ev) || epoll_wait(ep, out, 4, 1000) != 1) return 16;
  if (epoll_ctl(ep, 2 /* DEL */, p[0], 0)) return 17;
  errno = 0;
  if (epoll_ctl(ep, 2, p[0], 0) != -1 || errno != 2) return 18;  // ENOENT
  // A descriptor closed leaves the set.
  eventfd_write(e, 1);
  close(e);
  if (epoll_wait(ep, out, 4, 0) != 0) return 19;
  // Readiness from another thread while epoll_wait waits.
  int q[2];
  pipe(q);
  ev.events = 1;
  ev.data = 0x4444;
  epoll_ctl(ep, 1, q[0], &ev);
  extern int pthread_create(long*, const void*, void* (*)(void*), void*);
  extern int pthread_join(long, void**);
  long t;
  extern void* late_write(void*);
  pthread_create(&t, 0, late_write, (void*)(long)q[1]);
  if (epoll_wait(ep, out, 4, 5000) != 1 || out[0].data != 0x4444) return 20;
  pthread_join(t, 0);
  close(p[0]);
  close(p[1]);
  close(q[0]);
  close(q[1]);
  close(ep);
  return 0;
}

void* late_write(void* fd) {
  usleep(100000);
  write((int)(long)fd, "y", 1);
  return 0;
}

int timerfds(void) {
  errno = 0;
  if (timerfd_create(8 /* CLOCK_REALTIME_ALARM */, 0) != -1 || errno != 1) return 1;  // EPERM
  errno = 0;
  if (timerfd_create(5, 0) != -1 || errno != 22) return 2;
  int t = timerfd_create(1 /* CLOCK_MONOTONIC */, 04000);
  if (t < 0) return 3;
  uint64_t v;
  errno = 0;
  if (read(t, &v, 8) != -1 || errno != 11) return 4;  // never armed
  struct itimerspec in = {{0, 0}, {0, 50000000}}, old;
  long start = now_ms();
  if (timerfd_settime(t, 0, &in, 0)) return 5;
  struct itimerspec cur;
  if (timerfd_gettime(t, &cur) || cur.it_value.tv_sec != 0 || cur.it_value.tv_nsec <= 0) return 6;
  struct pollfd p = {t, 1, 0};
  if (poll(&p, 1, 2000) != 1) return 7;
  if (now_ms() - start < 45) return 8;  // not before its time
  if (read(t, &v, 8) != 8 || v != 1) return 9;
  if (timerfd_gettime(t, &cur) || cur.it_value.tv_sec || cur.it_value.tv_nsec) return 10;  // one-shot: disarmed
  // Periodic, every 20 ms: several expirations counted at once.
  struct itimerspec every = {{0, 20000000}, {0, 20000000}};
  if (timerfd_settime(t, 0, &every, &old) || old.it_value.tv_nsec) return 11;
  usleep(130000);
  if (read(t, &v, 8) != 8 || v < 3) return 12;
  // Reset by timerfd_settime; a zero value disarms.
  struct itimerspec off = {{0, 0}, {0, 0}};
  if (timerfd_settime(t, 0, &off, &old) || old.it_interval.tv_nsec != 20000000) return 13;
  errno = 0;
  if (read(t, &v, 8) != -1 || errno != 11) return 14;
  // TFD_TIMER_ABSTIME on CLOCK_MONOTONIC, in the past: expires at once.
  struct timespec now;
  clock_gettime(1, &now);
  struct itimerspec abs = {{0, 0}, {now.tv_sec, now.tv_nsec}};
  if (timerfd_settime(t, 1, &abs, 0)) return 15;
  p.revents = 0;
  if (poll(&p, 1, 2000) != 1 || read(t, &v, 8) != 8 || v != 1) return 16;
  struct itimerspec bad = {{0, 0}, {0, 1000000000}};
  errno = 0;
  if (timerfd_settime(t, 0, &bad, 0) != -1 || errno != 22) return 17;
  // An epoll set wakes for it, as Chromium's message pump waits.
  int ep = epoll_create1(0);
  struct epoll_event ev = {1, 7}, out;
  epoll_ctl(ep, 1, t, &ev);
  in.it_value.tv_nsec = 30000000;
  timerfd_settime(t, 0, &in, 0);
  if (epoll_wait(ep, &out, 1, 2000) != 1 || out.data != 7) return 18;
  close(ep);
  close(t);
  return 0;
}

// --- The rest of Cronet's imports ---------------------------------------------------------------
typedef struct { int32_t state[10]; } pthread_mutex_t;
typedef struct { int32_t state[12]; } pthread_cond_t;
typedef long pthread_condattr_t;
typedef long pthread_mutexattr_t;
extern int pthread_condattr_init(pthread_condattr_t*);
extern int pthread_condattr_setclock(pthread_condattr_t*, int);
extern int pthread_condattr_getclock(const pthread_condattr_t*, int*);
extern int pthread_condattr_destroy(pthread_condattr_t*);
extern int pthread_cond_init(pthread_cond_t*, const pthread_condattr_t*);
extern int pthread_cond_timedwait(pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_mutexattr_init(pthread_mutexattr_t*);
extern int pthread_mutexattr_setprotocol(pthread_mutexattr_t*, int);
extern int pthread_mutexattr_getprotocol(const pthread_mutexattr_t*, int*);
extern int fnmatch(const char*, const char*, int);
extern const char* _ctype_;
extern int mkstemp(char*);
struct statfs { uint64_t f_type, f_bsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree; int f_fsid[2];
                uint64_t f_namelen, f_frsize, f_flags, f_spare[4]; };
extern int statfs(const char*, struct statfs*);
struct utsname { char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65]; };
extern int uname(struct utsname*);
struct sigaction { int sa_flags; void (*sa_handler)(int); unsigned long sa_mask; void (*sa_restorer)(void); };
extern int sigaction(int, const struct sigaction*, struct sigaction*);
struct iovec { void* base; size_t len; };
struct msghdr { void* name; unsigned namelen; struct iovec* iov; size_t iovlen; void* control; size_t controllen; int flags; };
struct cmsghdr { size_t cmsg_len; int cmsg_level, cmsg_type; };
extern struct cmsghdr* __cmsg_nxthdr(struct msghdr*, struct cmsghdr*);
struct sockaddr { unsigned short family; char data[14]; };
struct ifaddrs { struct ifaddrs* next; char* name; unsigned flags; struct sockaddr* addr; struct sockaddr* netmask;
                 struct sockaddr* broadaddr; void* data; };
extern int getifaddrs(struct ifaddrs**);
extern void freeifaddrs(struct ifaddrs*);
extern unsigned if_nametoindex(const char*);
extern char* if_indextoname(unsigned, char*);
typedef struct __sFILE FILE;
extern FILE* fopen(const char*, const char*);
extern int fclose(FILE*);
extern void rewind(FILE*);
extern unsigned fputwc(unsigned, FILE*);
extern unsigned getwc(FILE*);
extern unsigned ungetwc(unsigned, FILE*);
extern long random(void);
extern double nan(const char*);
extern void android_fdsan_exchange_owner_tag(int, uint64_t, uint64_t);
extern int android_res_nquery(uint64_t, const char*, int, int, uint32_t);
extern int sched_setaffinity(int, size_t, const void*);
extern int fork(void);
extern int waitpid(int, int*, int);
extern int setpriority(int, unsigned, int);
extern int socket(int, int, int);
extern int setsockopt(int, int, int, const void*, unsigned);
extern int getsockopt(int, int, int, void*, unsigned*);
extern int getpriority(int, unsigned);

static void on_signal(int s) { (void)s; }

int cronet_imports(const char* base) {
  // pthread_cond_timedwait on CLOCK_MONOTONIC: a deadline 100 ms ahead of the monotonic clock.
  pthread_condattr_t ca;
  int clock = -1;
  if (pthread_condattr_init(&ca) || pthread_condattr_setclock(&ca, 1) || pthread_condattr_getclock(&ca, &clock) ||
      clock != 1) {
    return 1;
  }
  if (pthread_condattr_setclock(&ca, 4 /* CLOCK_MONOTONIC_RAW */) != 22) return 2;
  pthread_cond_t c;
  pthread_mutex_t m = {{0}};
  pthread_cond_init(&c, &ca);
  pthread_condattr_destroy(&ca);
  struct timespec at;
  clock_gettime(1, &at);
  at.tv_nsec += 100000000;
  if (at.tv_nsec >= 1000000000) at.tv_sec++, at.tv_nsec -= 1000000000;
  long start = now_ms();
  pthread_mutex_lock(&m);
  int r = pthread_cond_timedwait(&c, &m, &at);
  pthread_mutex_unlock(&m);
  long waited = now_ms() - start;
  if (r != 110 /* ETIMEDOUT */ || waited < 90 || waited > 3000) return 3;
  pthread_mutexattr_t ma;
  int protocol = -1;
  pthread_mutexattr_init(&ma);
  if (pthread_mutexattr_setprotocol(&ma, 1) || pthread_mutexattr_getprotocol(&ma, &protocol) || protocol != 1) return 4;
  if (pthread_mutexattr_setprotocol(&ma, 2) != 22) return 5;
  // fnmatch.
  if (fnmatch("*.so", "libcronet.so", 0) || fnmatch("lib?ronet.[st]o", "libcronet.so", 0) != 0) return 6;
  if (fnmatch("*.so", "dir/x.so", 2 /* FNM_PATHNAME */) != 1 || fnmatch("*/x.so", "dir/x.so", 2) != 0) return 7;
  if (fnmatch("*", ".hidden", 4 /* FNM_PERIOD */) != 1 || fnmatch(".*", ".hidden", 4) != 0) return 8;
  if (fnmatch("[!a-c]x", "dx", 0) || fnmatch("[!a-c]x", "bx", 0) != 1 || fnmatch("[[:digit:]]?", "7z", 0)) return 9;
  if (fnmatch("A*Z", "abcz", 0x10 /* FNM_CASEFOLD */) || fnmatch("a\\*", "a*", 0) || fnmatch("a\\*", "ab", 0) != 1) return 10;
  if (fnmatch("dir", "dir/sub", 8 /* FNM_LEADING_DIR */) != 0 || fnmatch("[", "[", 0) != 0) return 11;
  // _ctype_: the class bytes of the C locale, after one for EOF.
  if (_ctype_[1 + 'A'] != (0x01 | 0x40) || _ctype_[1 + 'z'] != 0x02 || _ctype_[1 + '7'] != 0x04) return 12;
  if (_ctype_[1 + ' '] != (char)(0x08 | 0x80) || _ctype_[1 + '\n'] != (0x20 | 0x08) || _ctype_[1 + 0xe9] != 0) return 13;
  // mkstemp, statfs, uname.
  char name[64];
  size_t bl = strlen(base);
  for (size_t i = 0; i < bl; ++i) name[i] = base[i];
  const char* rest = "/tmp-XXXXXX";
  for (size_t i = 0; i <= strlen(rest); ++i) name[bl + i] = rest[i];
  int fd = mkstemp(name);
  if (fd < 0 || memcmp(name + bl, "/tmp-", 5) != 0 || strcmp(name + bl + 5, "XXXXXX") == 0) return 14;
  if (write(fd, "x", 1) != 1) return 15;
  close(fd);
  char bad[] = "/data/nothing";
  errno = 0;
  if (mkstemp(bad) != -1 || errno != 22) return 16;
  struct statfs sf;
  if (statfs(base, &sf) || sf.f_type != 0xEF53 || sf.f_bsize != 4096 || sf.f_namelen != 255) return 17;
  struct utsname u;
  if (uname(&u) || strcmp(u.sysname, "Linux") || strcmp(u.machine, "x86_64") || strcmp(u.nodename, "localhost")) return 18;
  // sigaction: kept and read back, never delivered; SIGKILL refused.
  struct sigaction sa = {0x10000000 /* SA_RESTART */, on_signal, 0, 0}, old;
  if (sigaction(10 /* SIGUSR1 */, &sa, 0) || sigaction(10, 0, &old) || old.sa_handler != on_signal ||
      old.sa_flags != 0x10000000) {
    return 19;
  }
  errno = 0;
  if (sigaction(9, &sa, 0) != -1 || errno != 22) return 20;
  // CMSG_NXTHDR: the next aligned header, null past the buffer.
  uint64_t control[8] = {0};
  struct msghdr msg = {0, 0, 0, 0, control, 48, 0};
  struct cmsghdr* first = (struct cmsghdr*)control;
  first->cmsg_len = 20;  // 16 + 4 bytes of data: the next one starts at 24
  struct cmsghdr* next = __cmsg_nxthdr(&msg, first);
  if ((char*)next != (char*)control + 24) return 21;
  next->cmsg_len = 24;
  if (__cmsg_nxthdr(&msg, next) != 0) return 22;
  // getifaddrs: lo (127.0.0.1 and ::1), index 1.
  struct ifaddrs* list = 0;
  if (getifaddrs(&list) || !list || strcmp(list->name, "lo") || list->addr->family != 2 || !(list->flags & 8)) return 23;
  int v6 = 0;
  for (struct ifaddrs* i = list; i; i = i->next) v6 |= i->addr->family == 10;
  freeifaddrs(list);
  if (!v6) return 24;
  char ifname[16];
  if (if_nametoindex("lo") != 1 || !if_indextoname(1, ifname) || strcmp(ifname, "lo")) return 25;
  errno = 0;
  if (if_nametoindex("wlan9") != 0 || errno != 19 || if_indextoname(99, ifname) || errno != 6) return 26;
  // Wide characters on a FILE, in UTF-8.
  for (size_t i = 0; i <= strlen("/wide"); ++i) name[bl + i] = "/wide"[i];
  FILE* f = fopen(name, "w+");
  if (!f || fputwc(0xe9, f) != 0xe9 || fputwc(0x20ac, f) != 0x20ac) return 27;
  rewind(f);
  if (getwc(f) != 0xe9) return 28;
  unsigned euro = getwc(f);
  if (euro != 0x20ac || ungetwc(euro, f) != euro || getwc(f) != 0x20ac || getwc(f) != 0xffffffffu) return 29;
  fclose(f);
  // The rest.
  long a = random(), b = random();
  if (a < 0 || b < 0 || a > 0x7fffffff || a == b) return 30;
  double x = nan("");
  if (x == x) return 31;
  android_fdsan_exchange_owner_tag(3, 0, 1);  // no effect: fdsan is off
  if (android_res_nquery(1, "example.com", 1, 1, 0) != -64) return 32;  // -ENONET: no network handle
  uint8_t cpus = 1;
  if (sched_setaffinity(0, 1, &cpus)) return 33;
  cpus = 0;
  errno = 0;
  if (sched_setaffinity(0, 1, &cpus) != -1 || errno != 22) return 34;
  errno = 0;
  if (fork() != -1 || errno != 38 || waitpid(-1, 0, 0) != -1 || errno != 10) return 35;
  if (setpriority(0, 0, -4) || getpriority(0, 0) != -4) return 36;
  // The options QUIC sets on its UDP socket (Chromium's QuicSessionPool): path MTU discovery
  // (IP_PMTUDISC_DO, read back as Linux's value) and the received TOS; an unknown mode is refused.
  int udp = socket(2 /* AF_INET */, 2 /* SOCK_DGRAM */, 0);
  int value = 2;
  unsigned vlen = 4;
  if (udp < 0 || setsockopt(udp, 0 /* IPPROTO_IP */, 10 /* IP_MTU_DISCOVER */, &value, 4)) return 37;
  value = -1;
  if (getsockopt(udp, 0, 10, &value, &vlen) || value != 2) return 38;
  value = 0;  // IP_PMTUDISC_DONT
  if (setsockopt(udp, 0, 10, &value, 4) || getsockopt(udp, 0, 10, &value, &vlen) || value != 0) return 39;
  value = 9;
  errno = 0;
  if (setsockopt(udp, 0, 10, &value, 4) != -1 || errno != 22) return 40;
  value = 1;
  if (setsockopt(udp, 0, 13 /* IP_RECVTOS */, &value, 4) || getsockopt(udp, 0, 13, &value, &vlen) || value != 1) return 41;
  close(udp);
  return 0;
}
