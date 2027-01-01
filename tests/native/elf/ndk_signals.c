// The timers, waits and signals of libc (timers.cpp, signals.cpp, signalfd in net.cpp) and the system calls
// of kernel.cpp (test_bionic.cpp, test_arm64.cpp), called as a library of the NDK calls them, on x86_64 and
// on arm64. Expected results are those of bionic (android-17.0.0_r1) and of Linux for an application. Each
// function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EPERM = 1, ESRCH = 3, EINTR = 4, EAGAIN = 11, ENOMEM = 12, EACCES = 13, EFAULT = 14, EINVAL = 22, ENOSYS = 38, E2BIG = 7 };
enum { REALTIME = 0, MONOTONIC = 1, PROCESS_CPU = 2, THREAD_CPU = 3 };
enum { SIGUSR1 = 10, SIGUSR2 = 12, SIGALRM = 14, SIGVTALRM = 26, SIGPROF = 27, SIGRTMIN = 40 };
enum { SI_USER = 0, SI_KERNEL = 0x80, SI_QUEUE = -1, SI_TIMER = -2, SI_TKILL = -6 };
enum { SIGEV_SIGNAL = 0, SIGEV_NONE = 1, SIGEV_THREAD = 2, SIGEV_THREAD_ID = 4 };
enum { SIG_BLOCK = 0, SIG_UNBLOCK = 1, SIG_SETMASK = 2 };

struct timespec { long tv_sec, tv_nsec; };
struct timeval { long tv_sec, tv_usec; };
struct itimerspec { struct timespec interval, value; };
struct itimerval { struct timeval interval, value; };
struct siginfo { int signo, error, code, pad, first; unsigned second; void* value; char rest[96]; };  // pid, uid or id, overrun
struct sigaction { int flags; void (*handler)(int, struct siginfo*, void*); unsigned long mask; void (*restorer)(void); };
struct sigevent { void* value; int signo, notify; void (*function)(void*); void* attributes; int rest[8]; };
struct signalfd_siginfo { uint32_t signo; int32_t error, code; uint32_t pid, uid; int32_t fd; uint32_t tid, band, overrun, trapno; int32_t status, value_int; uint64_t ptr; char rest[72]; };
struct pollfd { int fd; short events, revents; };
struct iovec { void* base; size_t length; };
struct sched_attr { uint32_t size, policy; uint64_t flags; int32_t nice; uint32_t priority; uint64_t runtime, deadline, period; uint32_t util_min, util_max; };
_Static_assert(sizeof(struct siginfo) == 128 && sizeof(struct signalfd_siginfo) == 128 && sizeof(struct sigevent) == 64, "layouts");

extern int* __errno(void);
#define errno (*__errno())
extern int timer_create(int, struct sigevent*, void**), timer_delete(void*), timer_settime(void*, int, const struct itimerspec*, struct itimerspec*);
extern int timer_gettime(void*, struct itimerspec*), timer_getoverrun(void*);
extern int setitimer(int, const struct itimerval*, struct itimerval*), getitimer(int, struct itimerval*);
extern unsigned alarm(unsigned), sleep(unsigned);
extern int usleep(unsigned), nanosleep(const struct timespec*, struct timespec*), clock_nanosleep(int, int, const struct timespec*, struct timespec*), clock_gettime(int, struct timespec*);
extern int sigaction(int, const struct sigaction*, struct sigaction*), sigprocmask(int, const unsigned long*, unsigned long*), sigwaitinfo(const unsigned long*, struct siginfo*);
extern int sigtimedwait(const unsigned long*, struct siginfo*, const struct timespec*), sigpending(unsigned long*), sigqueue(int, int, void*), kill(int, int), raise(int);
extern int pthread_sigmask(int, const unsigned long*, unsigned long*), pthread_create(long*, const void*, void* (*)(void*), void*), pthread_join(long, void**);
extern int pthread_kill(long, int), pthread_equal(long, long), sigsuspend(const unsigned long*);
extern long pthread_self(void);
extern int sem_init(unsigned*, int, unsigned), sem_wait(unsigned*), sem_timedwait(unsigned*, const struct timespec*), sem_post(unsigned*);
extern int pthread_mutex_lock(long*), pthread_mutex_unlock(long*);
extern int pthread_cond_wait(long*, long*), pthread_cond_timedwait(long*, long*, const struct timespec*), pthread_cond_signal(long*);
extern int pthread_rwlock_rdlock(long*), pthread_rwlock_wrlock(long*), pthread_rwlock_unlock(long*);
extern int gettid(void), getpid(void);
extern unsigned getuid(void);
extern int signalfd(int, const unsigned long*, int), poll(struct pollfd*, unsigned long, int), close(int), eventfd(unsigned, int);
extern long read(int, void*, size_t), write(int, const void*, size_t);
extern void* mmap(void*, size_t, int, int, int, long);
extern int munmap(void*, size_t), mincore(void*, size_t, unsigned char*), mlock2(const void*, size_t, int), mlockall(int), munlockall(void), mseal(void*, size_t, unsigned long);
extern int posix_madvise(void*, size_t, int), brk(void*);
extern void* sbrk(ptrdiff_t);
extern long process_vm_readv(int, const struct iovec*, unsigned long, const struct iovec*, unsigned long, unsigned long);
extern long process_vm_writev(int, const struct iovec*, unsigned long, const struct iovec*, unsigned long, unsigned long);
extern int clone(int (*)(void*), void*, int, void*, ...), clone3(void*, size_t, int (*)(void*), void*), _Fork(void), daemon(int, int), unshare(int), setns(int, int);
extern int capget(uint32_t*, uint32_t*), capset(uint32_t*, const uint32_t*), getdomainname(char*, size_t), sethostname(const char*, size_t), acct(const char*), chroot(const char*), reboot(int), swapoff(const char*);
extern int semget(int, int, int), shmget(int, size_t, int), msgget(int, int);
extern void* shmat(int, const void*, int);
extern long ptrace(int, ...);
extern int sched_getattr(int, struct sched_attr*, unsigned, unsigned), sched_setattr(int, struct sched_attr*, unsigned), getpriority(int, unsigned), setpriority(int, unsigned, int);
extern int strcmp(const char*, const char*);
extern void* memset(void*, int, size_t);
extern int setjmp(long*) __attribute__((returns_twice)), _setjmp(long*) __attribute__((returns_twice)), sigsetjmp(long*, int) __attribute__((returns_twice));
extern void longjmp(long*, int) __attribute__((noreturn)), siglongjmp(long*, int) __attribute__((noreturn));
extern void qsort(void*, size_t, size_t, int (*)(const void*, const void*));
extern long syscall(long, ...);

static long now(int clock) {
  struct timespec t;
  clock_gettime(clock, &t);
  return t.tv_sec * 1000000000 + t.tv_nsec;
}
static unsigned long bit(int sig) { return 1ul << (sig - 1); }
static struct itimerspec in_ms(long value, long interval) {
  struct itimerspec t = {{interval / 1000, interval % 1000 * 1000000}, {value / 1000, value % 1000 * 1000000}};
  return t;
}

static volatile int g_count, g_sig, g_thread;
static struct siginfo g_info;
static void note(int sig, struct siginfo* info, void* context) {
  (void)context;
  g_sig = sig;
  g_info = *info;
  g_thread = gettid();
  g_count = g_count + 1;
}
static void handle(int sig, struct sigaction* old) {
  struct sigaction act = {4 /* SA_SIGINFO */, note, 0, NULL};
  sigaction(sig, &act, old);
  g_count = 0;
}
// A sleep of at most `ms`, ended by a handler: true when one ran.
static int handled_within(long ms) {
  const long until = now(MONOTONIC) + ms * 1000000;
  while (!g_count && now(MONOTONIC) < until) usleep(1000);
  return g_count != 0;
}

int posix_timers(void) {
  struct sigaction old;
  void* t;
  struct sigevent event = {(void*)&g_count, SIGRTMIN + 2, SIGEV_SIGNAL, NULL, NULL, {0}};
  handle(SIGRTMIN + 2, &old);
  CHECK(timer_create(MONOTONIC, &event, &t) == 0);
  struct itimerspec at = in_ms(30, 0), left;
  CHECK(timer_gettime(t, &left) == 0 && left.value.tv_sec == 0 && left.value.tv_nsec == 0);
  const long start = now(MONOTONIC);
  CHECK(timer_settime(t, 0, &at, &left) == 0 && left.value.tv_nsec == 0);
  CHECK(timer_gettime(t, &left) == 0 && left.value.tv_nsec > 0 && left.value.tv_nsec <= 30000000 && left.interval.tv_nsec == 0);
  CHECK(handled_within(3000));
  CHECK(now(MONOTONIC) - start >= 29000000);
  CHECK(g_sig == SIGRTMIN + 2 && g_info.signo == g_sig && g_info.code == SI_TIMER && g_info.value == &g_count && g_info.second == 0);
  CHECK(timer_gettime(t, &left) == 0 && left.value.tv_nsec == 0 && timer_getoverrun(t) == 0);
  // An absolute time, already gone: at once. Then one that is stopped.
  g_count = 0;
  struct itimerspec gone = {{0, 0}, {0, 1}};
  CHECK(timer_settime(t, 1, &gone, NULL) == 0 && handled_within(3000));
  g_count = 0;
  at = in_ms(40, 40);
  const struct itimerspec stop = in_ms(0, 0);
  CHECK(timer_settime(t, 0, &at, NULL) == 0 && timer_settime(t, 0, &stop, &left) == 0);
  CHECK(left.value.tv_nsec > 0 && left.interval.tv_nsec == 40000000);
  usleep(80000);
  CHECK(g_count == 0);
  // What is wrong.
  struct itimerspec bad = {{0, 0}, {0, 1000000000}};
  errno = 0;
  CHECK(timer_settime(t, 0, &bad, NULL) == -1 && errno == EINVAL);
  CHECK(timer_delete(t) == 0);
  errno = 0;
  CHECK(timer_delete(t) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(timer_gettime(t, &left) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(timer_create(77, &event, &t) == -1 && errno == EINVAL);
  event.signo = 65;
  errno = 0;
  CHECK(timer_create(MONOTONIC, &event, &t) == -1 && errno == EINVAL);
  CHECK(sigaction(SIGRTMIN + 2, &old, NULL) == 0);
  // Without a sigevent: SIGALRM. To one thread. And none at all.
  handle(SIGALRM, &old);
  CHECK(timer_create(REALTIME, NULL, &t) == 0);
  at = in_ms(10, 0);
  CHECK(timer_settime(t, 0, &at, NULL) == 0 && handled_within(3000) && g_sig == SIGALRM && g_info.code == SI_TIMER);
  CHECK(timer_delete(t) == 0);
  struct sigevent mine = {(void*)7, SIGALRM, SIGEV_THREAD_ID, NULL, NULL, {0}};
  *(int*)&mine.function = gettid();
  g_count = 0;
  CHECK(timer_create(MONOTONIC, &mine, &t) == 0 && timer_settime(t, 0, &at, NULL) == 0 && handled_within(3000));
  CHECK(g_thread == gettid() && g_info.value == (void*)7 && timer_delete(t) == 0);
  mine.notify = SIGEV_NONE;
  g_count = 0;
  CHECK(timer_create(MONOTONIC, &mine, &t) == 0 && timer_settime(t, 0, &at, NULL) == 0);
  CHECK(timer_gettime(t, &left) == 0 && left.value.tv_nsec > 0);
  usleep(40000);
  CHECK(timer_gettime(t, &left) == 0 && left.value.tv_nsec == 0 && g_count == 0 && timer_delete(t) == 0);
  CHECK(sigaction(SIGALRM, &old, NULL) == 0);
  return 0;
}

// The expirations of a timer whose signal is blocked: one signal, the others counted.
int timer_overruns(void) {
  const unsigned long set = bit(SIGRTMIN + 3);
  unsigned long before;
  void* t;
  struct sigevent event = {(void*)0x1234567890, SIGRTMIN + 3, SIGEV_SIGNAL, NULL, NULL, {0}};
  CHECK(sigprocmask(SIG_BLOCK, &set, &before) == 0 && timer_create(MONOTONIC, &event, &t) == 0);
  const struct itimerspec at = in_ms(5, 5), stop = in_ms(0, 0);
  CHECK(timer_settime(t, 0, &at, NULL) == 0);
  usleep(150000);
  struct siginfo info;
  CHECK(sigwaitinfo(&set, &info) == SIGRTMIN + 3);
  CHECK(info.code == SI_TIMER && info.value == (void*)0x1234567890 && info.second >= 5 && info.second <= 400);
  CHECK(timer_getoverrun(t) == (int)info.second);
  CHECK(timer_settime(t, 0, &stop, NULL) == 0);
  const struct timespec none = {0, 0};
  while (sigtimedwait(&set, &info, &none) > 0) {
  }
  CHECK(errno == EAGAIN && timer_delete(t) == 0 && sigprocmask(SIG_SETMASK, &before, NULL) == 0);
  // The clocks of processor time only move while something runs.
  struct sigaction old;
  handle(SIGUSR1, &old);
  struct sigevent busy = {NULL, SIGUSR1, SIGEV_SIGNAL, NULL, NULL, {0}};
  CHECK(timer_create(THREAD_CPU, &busy, &t) == 0);
  const struct itimerspec soon = in_ms(60, 0);
  CHECK(timer_settime(t, 0, &soon, NULL) == 0);
  usleep(100000);
  CHECK(g_count == 0);
  const long start = now(THREAD_CPU);
  while (!g_count && now(THREAD_CPU) - start < 3000000000) {
  }
  CHECK(g_count == 1 && now(THREAD_CPU) - start >= 15000000);  // Windows counts by the tick
  CHECK(timer_delete(t) == 0 && sigaction(SIGUSR1, &old, NULL) == 0);
  return 0;
}

static volatile int g_calls, g_caller;
static void* volatile g_value;
static void* volatile g_timer;
static void called(void* value) {
  g_value = value;
  g_caller = gettid();
  g_calls = g_calls + 1;
}
static void called_once(void* value) {
  (void)value;
  g_calls = g_calls + 1;
  timer_delete(g_timer);
}
int timer_threads(void) {
  void* t;
  struct sigevent event = {(void*)&g_calls, 0, SIGEV_THREAD, called, NULL, {0}};
  g_calls = 0;
  CHECK(timer_create(MONOTONIC, &event, &t) == 0);
  const struct itimerspec at = in_ms(10, 10);
  CHECK(timer_settime(t, 0, &at, NULL) == 0);
  for (int i = 0; i < 300 && g_calls < 3; ++i) usleep(10000);
  CHECK(g_calls >= 3 && g_value == &g_calls && g_caller != gettid() && timer_delete(t) == 0);
  usleep(30000);
  const int seen = g_calls;
  usleep(50000);
  CHECK(g_calls == seen);
  // Its function may delete it.
  event.function = called_once;
  g_calls = 0;
  CHECK(timer_create(REALTIME, &event, &t) == 0);
  g_timer = t;
  CHECK(timer_settime(t, 0, &at, NULL) == 0);
  for (int i = 0; i < 300 && g_calls < 1; ++i) usleep(10000);  // a busy PC
  usleep(50000);
  CHECK(g_calls == 1);
  errno = 0;
  CHECK(timer_delete(t) == -1 && errno == EINVAL);
  event.function = NULL;
  errno = 0;
  CHECK(timer_create(MONOTONIC, &event, &t) == -1 && errno == EINVAL);
  return 0;
}

static volatile long g_work;
static int runs_until_signal(int which, int sig) {
  struct sigaction old;
  handle(sig, &old);
  const struct itimerval at = {{0, 0}, {0, 40000}};
  CHECK(setitimer(which, &at, NULL) == 0);
  const long until = now(MONOTONIC) + 5000000000;
  while (!g_count && now(MONOTONIC) < until) {
    for (int i = 0; i < 100000; ++i) g_work = g_work + i;
  }
  CHECK(g_count == 1 && g_sig == sig && g_info.code == SI_KERNEL && g_info.first == 0);
  CHECK(sigaction(sig, &old, NULL) == 0);
  return 0;
}
int interval_timers(void) {
  struct sigaction old;
  struct itimerval left;
  handle(SIGALRM, &old);
  CHECK(alarm(0) == 0 && alarm(100) == 0);
  CHECK(getitimer(0, &left) == 0 && left.value.tv_sec >= 98 && left.value.tv_sec <= 100 && left.interval.tv_sec == 0);
  CHECK(alarm(5) == 100 && alarm(0) == 5 && g_count == 0);
  const struct itimerval at = {{0, 15000}, {0, 15000}}, bad = {{0, 0}, {0, 1000000}};
  CHECK(setitimer(0, &at, &left) == 0 && left.value.tv_sec == 0 && left.value.tv_usec == 0);
  for (int i = 0; i < 300 && g_count < 3; ++i) usleep(10000);
  CHECK(g_count >= 3 && g_sig == SIGALRM && g_info.code == SI_KERNEL);
  CHECK(setitimer(0, NULL, &left) == 0 && left.interval.tv_usec == 15000 && left.value.tv_usec > 0);
  CHECK(getitimer(0, &left) == 0 && left.value.tv_usec == 0 && left.interval.tv_usec == 0);
  errno = 0;
  CHECK(setitimer(0, &bad, NULL) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(setitimer(3, &at, NULL) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(getitimer(-1, &left) == -1 && errno == EINVAL);
  CHECK(sigaction(SIGALRM, &old, NULL) == 0);
  const int line = runs_until_signal(1, SIGVTALRM);
  return line ? line : runs_until_signal(2, SIGPROF);
}

int interrupted_sleeps(void) {
  struct sigaction old;
  struct timespec left = {9, 9};
  const struct timespec asked = {8, 500000000};
  handle(SIGALRM, &old);
  const struct itimerval at = {{0, 0}, {0, 60000}};
  long start = now(MONOTONIC);
  errno = 0;
  CHECK(setitimer(0, &at, NULL) == 0 && nanosleep(&asked, &left) == -1 && errno == EINTR);
  CHECK(left.tv_sec == 8 && left.tv_nsec > 0 && left.tv_nsec < 450000000 && now(MONOTONIC) - start < 3000000000);
  CHECK(setitimer(0, &at, NULL) == 0 && clock_nanosleep(MONOTONIC, 0, &asked, &left) == EINTR && left.tv_sec == 8);
  const long until = now(MONOTONIC) + 9000000000;
  const struct timespec then = {until / 1000000000, until % 1000000000};
  left.tv_sec = 77;
  CHECK(setitimer(0, &at, NULL) == 0 && clock_nanosleep(MONOTONIC, 1, &then, &left) == EINTR && left.tv_sec == 77);
  CHECK(setitimer(0, &at, NULL) == 0 && sleep(9) == 8);
  errno = 0;
  CHECK(setitimer(0, &at, NULL) == 0 && usleep(9000000) == -1 && errno == EINTR && g_count == 5);
  // A blocked signal lets them end.
  const unsigned long set = bit(SIGALRM);
  unsigned long before, waiting;
  const struct itimerval soon = {{0, 0}, {0, 5000}};
  const struct timespec brief = {0, 60000000};
  CHECK(sigprocmask(SIG_BLOCK, &set, &before) == 0 && setitimer(0, &soon, NULL) == 0);
  start = now(MONOTONIC);
  CHECK(nanosleep(&brief, NULL) == 0 && now(MONOTONIC) - start >= 59000000 && g_count == 5);
  CHECK(sigpending(&waiting) == 0 && (waiting & set) && sigprocmask(SIG_SETMASK, &before, NULL) == 0 && g_count == 6);
  CHECK(sigaction(SIGALRM, &old, NULL) == 0);
  return 0;
}

static void* masked(void* out) {
  pthread_sigmask(SIG_BLOCK, NULL, out);
  return NULL;
}
// Real-time signals queue, with their values, lowest first; the others are there once.
int queued_signals(void) {
  const unsigned long set = bit(SIGUSR2) | bit(SIGRTMIN + 4) | bit(SIGRTMIN + 5);
  const struct timespec none = {0, 0};
  unsigned long before;
  struct siginfo info;
  CHECK(sigprocmask(SIG_BLOCK, &set, &before) == 0);
  CHECK(sigqueue(getpid(), SIGRTMIN + 5, (void*)1) == 0);
  for (long i = 0; i < 3; ++i) CHECK(sigqueue(getpid(), SIGRTMIN + 4, (void*)(10 + i)) == 0 && sigqueue(getpid(), SIGUSR2, (void*)(20 + i)) == 0);
  CHECK(sigtimedwait(&set, &info, &none) == SIGUSR2 && info.code == SI_QUEUE && info.value == (void*)20);
  for (long i = 0; i < 3; ++i) {
    CHECK(sigtimedwait(&set, &info, &none) == SIGRTMIN + 4 && info.value == (void*)(10 + i));
    CHECK(info.first == getpid() && info.second == getuid());
  }
  CHECK(sigtimedwait(&set, &info, &none) == SIGRTMIN + 5 && info.value == (void*)1);
  errno = 0;
  CHECK(sigtimedwait(&set, &info, &none) == -1 && errno == EAGAIN);
  // A thread starts with its creator's mask.
  unsigned long theirs = 0;
  long thread;
  CHECK(pthread_create(&thread, NULL, masked, &theirs) == 0 && pthread_join(thread, NULL) == 0 && (theirs & set) == set);
  CHECK(sigprocmask(SIG_SETMASK, &before, NULL) == 0);
  CHECK(pthread_create(&thread, NULL, masked, &theirs) == 0 && pthread_join(thread, NULL) == 0 && (theirs & set) == 0);
  return 0;
}

static void* send_later(void* value) {
  usleep(50000);
  sigqueue(getpid(), SIGRTMIN + 6, value);
  return NULL;
}
int signal_descriptors(void) {
  unsigned long set = bit(SIGUSR1) | bit(SIGRTMIN + 6), before;
  struct signalfd_siginfo got[3];
  CHECK(sigprocmask(SIG_BLOCK, &set, &before) == 0);
  const int fd = signalfd(-1, &set, 04000 | 02000000);  // SFD_NONBLOCK | SFD_CLOEXEC
  CHECK(fd >= 0);
  struct pollfd p = {fd, 1, 0};
  CHECK(poll(&p, 1, 0) == 0);
  errno = 0;
  CHECK(read(fd, got, sizeof got) == -1 && errno == EAGAIN);
  CHECK(kill(getpid(), SIGUSR1) == 0 && sigqueue(getpid(), SIGRTMIN + 6, (void*)0x1122334455) == 0);
  CHECK(poll(&p, 1, 1000) == 1 && p.revents == 1);
  CHECK(read(fd, got, sizeof got) == 2 * (long)sizeof got[0]);
  CHECK(got[0].signo == SIGUSR1 && got[0].code == SI_USER && got[0].pid == (uint32_t)getpid() && got[0].uid == getuid() && got[0].ptr == 0);
  CHECK(got[1].signo == SIGRTMIN + 6 && got[1].code == SI_QUEUE && got[1].ptr == 0x1122334455 && got[1].value_int == 0x22334455);
  CHECK(poll(&p, 1, 0) == 0);
  // Its mask replaced: what it no longer names stays pending.
  const unsigned long other = bit(SIGRTMIN + 6);
  CHECK(signalfd(fd, &other, 0) == fd && raise(SIGUSR1) == 0 && poll(&p, 1, 20) == 0);
  CHECK(signalfd(fd, &set, 0) == fd && poll(&p, 1, 1000) == 1 && read(fd, got, sizeof got[0]) == sizeof got[0]);
  CHECK(got[0].signo == SIGUSR1 && got[0].code == SI_TKILL);
  // A timer's signal carries its overrun.
  void* t;
  struct sigevent event = {(void*)9, SIGUSR1, SIGEV_SIGNAL, NULL, NULL, {0}};
  const struct itimerspec at = in_ms(5, 0);
  CHECK(timer_create(MONOTONIC, &event, &t) == 0 && timer_settime(t, 0, &at, NULL) == 0 && poll(&p, 1, 3000) == 1);
  CHECK(read(fd, got, sizeof got) == sizeof got[0] && got[0].code == SI_TIMER && got[0].ptr == 9 && got[0].pid == 0 && got[0].overrun == 0);
  CHECK(timer_delete(t) == 0);
  // What is wrong.
  errno = 0;
  CHECK(read(fd, got, 100) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(write(fd, got, sizeof got) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(signalfd(-1, &set, 1) == -1 && errno == EINVAL);
  const int counter = eventfd(0, 0);
  errno = 0;
  CHECK(signalfd(counter, &set, 0) == -1 && errno == EINVAL && close(counter) == 0 && close(fd) == 0);
  // One that waits.
  const int waits = signalfd(-1, &set, 0);
  long thread;
  CHECK(waits >= 0 && pthread_create(&thread, NULL, send_later, (void*)5) == 0);
  CHECK(read(waits, got, sizeof got) == sizeof got[0] && got[0].ptr == 5 && pthread_join(thread, NULL) == 0 && close(waits) == 0);
  CHECK(sigprocmask(SIG_SETMASK, &before, NULL) == 0);
  return 0;
}

int memory_calls(void) {
  char* m = mmap(NULL, 4 * 4096, 3, 0x22, -1, 0);
  unsigned char there[4] = {0};
  CHECK(m != (char*)-1 && mincore(m, 3 * 4096 + 1, there) == 0 && (there[0] & 1) && (there[3] & 1));
  errno = 0;
  CHECK(mincore(m + 1, 4096, there) == -1 && errno == EINVAL);
  CHECK(mlock2(m, 4096, 0) == 0 && mlock2(m, 4096, 1) == 0 && mlockall(3) == 0 && munlockall() == 0);
  errno = 0;
  CHECK(mlock2(m, 4096, 2) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(mlockall(0) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(mseal(m, 4096, 0) == -1 && errno == ENOSYS);
  m[0] = 5;
  CHECK(posix_madvise(m, 4096, 4) == 0 && m[0] == 5);  // POSIX_MADV_DONTNEED: nothing is lost
  errno = 0;
  CHECK(posix_madvise(m, 4096, 3) == 0 && posix_madvise(m + 1, 4096, 3) == EINVAL && errno == 0);
  // Its own memory read as another process's would be: up to the first range that is not there.
  char from[8] = "abcdefg", to[8] = {0}, more[8] = {0};
  struct iovec local[2] = {{to, 3}, {more, 8}}, remote[2] = {{from, 8}, {m + 3 * 4096, 4096}};
  CHECK(process_vm_readv(getpid(), local, 2, remote, 1, 0) == 8 && to[2] == 'c' && to[3] == 0 && strcmp(more, "defg") == 0);
  CHECK(munmap(m + 3 * 4096, 4096) == 0);
  local[1].length = 0;
  remote[0].length = 2;
  CHECK(process_vm_readv(getpid(), local, 2, remote, 2, 0) == 2);
  errno = 0;
  CHECK(process_vm_readv(getpid(), local, 1, remote + 1, 1, 0) == -1 && errno == EFAULT);
  struct iovec source = {"xyz", 4}, target = {from, 4};
  CHECK(process_vm_writev(getpid(), &source, 1, &target, 1, 0) == 4 && strcmp(from, "xyz") == 0);
  errno = 0;
  CHECK(process_vm_readv(getpid(), local, 1, remote, 1, 1) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(mincore(m, 4 * 4096, there) == -1 && errno == ENOMEM && munmap(m, 3 * 4096) == 0);
  // The program break.
  char* start = sbrk(0);
  CHECK(start != (char*)-1 && sbrk(100000) == start && sbrk(0) == start + 100000);
  memset(start, 1, 100000);
  CHECK(sbrk(-50000) == start + 100000 && sbrk(0) == start + 50000 && start[49999] == 1 && brk(start + 200000) == 0);
  start[199999] = 1;
  CHECK(sbrk(0) == start + 200000 && brk(start) == 0 && sbrk(0) == start);
  errno = 0;
  CHECK(sbrk((ptrdiff_t)1 << 46) == (void*)-1 && errno == ENOMEM);
  return 0;
}

static int never(void* arg) { return arg != NULL; }
int calls_refused(void) {
  char name[8];
  CHECK(getdomainname(name, sizeof name) == 0 && strcmp(name, "(none)") == 0);
  errno = 0;
  CHECK(getdomainname(name, 6) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(sethostname("a", 1) == -1 && errno == EPERM);
  errno = 0;
  CHECK(acct(NULL) == -1 && errno == EPERM);
  errno = 0;
  CHECK(chroot("/data") == -1 && errno == EPERM);
  errno = 0;
  CHECK(reboot(0x1234567) == -1 && errno == EPERM);
  errno = 0;
  CHECK(swapoff("/dev/null") == -1 && errno == EPERM);
  errno = 0;
  CHECK(semget(1, 1, 0) == -1 && errno == ENOSYS);
  errno = 0;
  CHECK(shmget(1, 1, 0) == -1 && errno == ENOSYS);
  errno = 0;
  CHECK(shmat(1, NULL, 0) == (void*)-1 && errno == ENOSYS);
  errno = 0;
  CHECK(msgget(1, 0) == -1 && errno == ENOSYS);
  uint32_t version[2] = {0x20080522, 0}, sets[6] = {1, 1, 1, 1, 1, 1};
  CHECK(capget(version, sets) == 0 && !sets[0] && !sets[1] && !sets[5] && capset(version, sets) == 0);
  sets[1] = 1;
  errno = 0;
  CHECK(capset(version, sets) == -1 && errno == EPERM);
  version[0] = 5;
  errno = 0;
  CHECK(capget(version, sets) == -1 && errno == EINVAL && version[0] == 0x20080522);
  CHECK(unshare(0) == 0 && unshare(0x200) == 0);
  errno = 0;
  CHECK(unshare(0x40000000) == -1 && errno == EPERM);
  errno = 0;
  CHECK(unshare(0x10000000) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(setns(12345, 0) == -1 && errno == 9);
  errno = 0;
  CHECK(clone(never, NULL, 0, NULL) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(clone3(NULL, 0, never, NULL) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(_Fork() == -1 && errno == ENOSYS);
  errno = 0;
  CHECK(daemon(0, 0) == -1 && errno == ENOSYS);
  errno = 0;
  CHECK(ptrace(0, 0, NULL, NULL) == -1 && errno == EACCES);
  errno = 0;
  CHECK(ptrace(16, getpid(), NULL, NULL) == -1 && errno == EPERM);
  errno = 0;
  CHECK(ptrace(16, 0x7ffffff0, NULL, NULL) == -1 && errno == ESRCH);
  return 0;
}

int scheduling_attributes(void) {
  struct sched_attr a, b;
  const int nice = getpriority(0, 0);
  memset(&a, 0xff, sizeof a);
  CHECK(sched_getattr(0, &a, sizeof a, 0) == 0 && a.size == 56 && a.policy == 0 && a.nice == nice && a.priority == 0 && a.util_max == 1024);
  memset(&b, 0xff, sizeof b);
  CHECK(sched_getattr(0, &b, 48, 0) == 0 && b.size == 48 && b.util_max == 0xffffffff);
  errno = 0;
  CHECK(sched_getattr(0, &b, 40, 0) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(sched_getattr(-1, &b, 56, 0) == -1 && errno == EINVAL);
  a.nice = nice == 5 ? 4 : 5;
  CHECK(sched_setattr(0, &a, 0) == 0 && getpriority(0, 0) == a.nice && setpriority(0, 0, nice) == 0);
  a.policy = 1, a.priority = 1;
  errno = 0;
  CHECK(sched_setattr(0, &a, 0) == -1 && errno == EPERM);
  a.policy = 9;
  errno = 0;
  CHECK(sched_setattr(0, &a, 0) == -1 && errno == EINVAL);
  a.size = 40;
  errno = 0;
  CHECK(sched_setattr(0, &a, 0) == -1 && errno == E2BIG && a.size == 56);
  return 0;
}

// Functions libc called that do not return to it: a longjmp over qsort to the function that called it, to one
// further up, or to the callback another qsort waits for.
static long g_out[32], g_middle[32];
static int g_compared;
static int by_value(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }
static int leaving(const void* a, const void* b) {
  if (++g_compared == 3) longjmp(g_out, 0);
  return by_value(a, b);
}
static int leaving_to_middle(const void* a, const void* b) {
  if (++g_compared == 3) longjmp(g_middle, *(const int*)a + 100);
  return by_value(a, b);
}
static int deeper(const void* a, const void* b) {
  int v[] = {4, 3, 2, 1, *(const int*)a, *(const int*)b};
  qsort(v, 6, sizeof(int), leaving);
  return 0;
}
static int sorting_too(const void* a, const void* b) {
  int v[] = {4, 3, 2, 1};
  g_compared = 0;
  const int r = setjmp(g_middle);
  if (!r) qsort(v, 4, sizeof(int), leaving_to_middle);
  return r > 100 && r <= 104 ? by_value(a, b) : 0;
}
int left_callbacks(void) {
  const double half = getpid() * 0.5;
  for (int round = 0; round < 200; ++round) {
    int v[] = {5, 2, 8, 1, 7, 3, 6, 4};
    g_compared = 0;
    int r = setjmp(g_out);
    if (!r) {
      qsort(v, 8, sizeof(int), leaving);
      return __LINE__;
    }
    CHECK(r == 1 && g_compared == 3);
    g_compared = 0;
    r = _setjmp(g_out);
    if (!r) {
      qsort(v, 8, sizeof(int), deeper);
      return __LINE__;
    }
    CHECK(r == 1 && g_compared == 3 && half == getpid() * 0.5);
    int w[] = {5, 2, 8, 1, 7, 3, 6, 4};
    qsort(w, 8, sizeof(int), sorting_too);
    for (int i = 0; i < 8; ++i) CHECK(w[i] == i + 1);
  }
  return 0;
}

// Handlers left by siglongjmp, however the signal came, with the mask sigsetjmp saved, or as it is in the handler.
static long* g_to;
static void leave_handler(int sig, struct siginfo* info, void* context) {
  (void)info, (void)context;
  g_count = g_count + 1;
  siglongjmp(g_to, sig);
}
static long send_to_me(int how, int sig) {
  if (how == 0) return raise(sig);
  if (how == 1) return kill(getpid(), sig);
#if defined(__aarch64__)
  register long number __asm__("x8") = 131, pid __asm__("x0") = getpid(), tid __asm__("x1") = gettid(), s __asm__("x2") = sig;
  __asm__ volatile("svc #0" : "+r"(pid) : "r"(number), "r"(tid), "r"(s) : "memory");
  return pid;
#else
  return syscall(234, (long)getpid(), (long)gettid(), (long)sig);
#endif
}
static int blocked(int sig) {
  unsigned long mask = 0;
  sigprocmask(SIG_BLOCK, NULL, &mask);
  return (mask & bit(sig)) != 0;
}
int left_handlers(void) {
  struct sigaction old, old2, act = {4 /* SA_SIGINFO */, leave_handler, 0, NULL};
  const unsigned long one = bit(SIGUSR1), two = bit(SIGUSR2);
  CHECK(sigaction(SIGUSR1, &act, &old) == 0);
  g_to = g_out;
  for (int round = 0; round < 60; ++round) {
    const int how = round % 3;
    g_count = 0;
    int r = sigsetjmp(g_out, 1);
    if (!r) {
      send_to_me(how, SIGUSR1);
      usleep(1000000);
      return __LINE__;
    }
    CHECK(r == SIGUSR1 && g_count == 1 && !blocked(SIGUSR1));
    r = how ? _setjmp(g_out) : sigsetjmp(g_out, 0);
    if (!r) {
      send_to_me(how, SIGUSR1);
      usleep(1000000);
      return __LINE__;
    }
    CHECK(r == SIGUSR1 && g_count == 2 && blocked(SIGUSR1));
    CHECK(sigprocmask(SIG_UNBLOCK, &one, NULL) == 0);
  }
  // A signal that waits comes when longjmp puts the mask back, before setjmp returns; its handler may lead elsewhere.
  handle(SIGUSR2, &old2);
  int r = setjmp(g_out);
  if (!r) {
    CHECK(sigprocmask(SIG_BLOCK, &two, NULL) == 0 && raise(SIGUSR2) == 0 && g_count == 0);
    longjmp(g_out, 5);
  }
  CHECK(r == 5 && g_count == 1 && g_sig == SIGUSR2 && !blocked(SIGUSR2));
  CHECK(sigaction(SIGUSR2, &act, NULL) == 0);
  g_to = g_middle;
  g_count = 0;
  r = setjmp(g_middle);
  if (!r) {
    if (setjmp(g_out)) return __LINE__;
    CHECK(sigprocmask(SIG_BLOCK, &two, NULL) == 0 && raise(SIGUSR2) == 0 && g_count == 0);
    longjmp(g_out, 5);
  }
  CHECK(r == SIGUSR2 && g_count == 1 && !blocked(SIGUSR2));
  CHECK(sigaction(SIGUSR1, &old, NULL) == 0 && sigaction(SIGUSR2, &old2, NULL) == 0);
  return 0;
}

// The waits that a signal of another thread ends, or that it is handled in: those of the locks, semaphores and futexes,
// of pthread_join and of poll. Each has its own thread, which says when it is about to wait and what it got.
#if defined(__aarch64__)
enum { FUTEX = 98 };
#else
enum { FUTEX = 202 };
#endif
enum { SA_SIGINFO = 4, SA_RESTART = 0x10000000 };
enum { WAIT_SEM, WAIT_SEM_TIMED, WAIT_MUTEX, WAIT_COND, WAIT_COND_TIMED, WAIT_RWLOCK, WAIT_FUTEX, WAIT_FUTEX_TIMED, WAIT_JOIN, WAIT_POLL, WAITS };
struct waiter {
  int kind;
  volatile int ready, done, result, error;
  long thread, other;
  unsigned sem;
  long mutex[5], cond[6], lock[7];
  volatile int word, go;
};
static struct waiter g_waiters[WAITS];
static int futex_call(volatile int* word, long op, long value, const struct timespec* timeout) {
  return (int)syscall(FUTEX, word, op, value, timeout, 0l, 0l);
}
static struct timespec in_seconds(int clock, long seconds) {
  struct timespec t;
  clock_gettime(clock, &t);
  t.tv_sec += seconds;
  return t;
}
static void* until_told(void* word) {
  while (!*(volatile int*)word) usleep(1000);
  return NULL;
}
static void* wait_somewhere(void* p) {
  struct waiter* w = p;
  const struct timespec late = in_seconds(REALTIME, 60), minute = {60, 0};
  struct pollfd none = {-1, 0, 0};
  int r = 0;
  errno = 0;
  if (w->kind == WAIT_COND || w->kind == WAIT_COND_TIMED) pthread_mutex_lock(w->mutex);
  w->ready = 1;
  switch (w->kind) {
    case WAIT_SEM: r = sem_wait(&w->sem); break;
    case WAIT_SEM_TIMED: r = sem_timedwait(&w->sem, &late); break;
    case WAIT_MUTEX: r = pthread_mutex_lock(w->mutex); break;
    case WAIT_COND: r = pthread_cond_wait(w->cond, w->mutex); break;
    case WAIT_COND_TIMED: r = pthread_cond_timedwait(w->cond, w->mutex, &late); break;
    case WAIT_RWLOCK: r = pthread_rwlock_rdlock(w->lock); break;
    // 0 may be a wake for nothing (futex(2)).
    case WAIT_FUTEX: while ((r = futex_call(&w->word, 128, 0, NULL)) == 0 && !w->word) {} break;
    case WAIT_FUTEX_TIMED: while ((r = futex_call(&w->word, 128, 0, &minute)) == 0 && !w->word) {} break;
    case WAIT_JOIN: r = pthread_join(w->other, NULL); break;
    case WAIT_POLL: r = poll(&none, 1, 60000); break;
  }
  w->error = errno;
  w->result = r;
  w->done = 1;
  if (w->kind == WAIT_MUTEX || w->kind == WAIT_COND || w->kind == WAIT_COND_TIMED) pthread_mutex_unlock(w->mutex);
  if (w->kind == WAIT_RWLOCK) pthread_rwlock_unlock(w->lock);
  return NULL;
}
static int start_waiter(int kind) {
  struct waiter* w = &g_waiters[kind];
  memset(w, 0, sizeof *w);
  w->kind = kind;
  if (kind == WAIT_MUTEX) CHECK(pthread_mutex_lock(w->mutex) == 0);
  if (kind == WAIT_RWLOCK) CHECK(pthread_rwlock_wrlock(w->lock) == 0);
  if (kind == WAIT_JOIN) CHECK(pthread_create(&w->other, NULL, until_told, (void*)&w->go) == 0);
  CHECK(pthread_create(&w->thread, NULL, wait_somewhere, w) == 0);
  while (!w->ready) usleep(1000);
  return 0;
}
// Ends the wait as its own kind of wake does, if a handler did not.
static int release_waiter(int kind) {
  struct waiter* w = &g_waiters[kind];
  if (kind == WAIT_MUTEX) CHECK(pthread_mutex_unlock(w->mutex) == 0);
  if (kind == WAIT_RWLOCK) CHECK(pthread_rwlock_unlock(w->lock) == 0);
  w->go = 1;
  w->word = 1;
  for (int i = 0; i < 5000 && !w->done; ++i) {
    if (kind == WAIT_SEM || kind == WAIT_SEM_TIMED) sem_post(&w->sem);
    if (kind == WAIT_COND || kind == WAIT_COND_TIMED) pthread_cond_signal(w->cond);
    if (kind == WAIT_FUTEX || kind == WAIT_FUTEX_TIMED) futex_call(&w->word, 129, 1, NULL);
    usleep(1000);
  }
  CHECK(w->done && pthread_join(w->thread, NULL) == 0);
  return 0;
}
static volatile int g_ran_on[WAITS];
static void count_waiter(int sig, struct siginfo* info, void* context) {
  (void)sig, (void)info, (void)context;
  const int error = errno;
  for (int i = 0; i < WAITS; ++i) {
    if (pthread_equal(g_waiters[i].thread, pthread_self())) g_ran_on[i] = g_ran_on[i] + 1;
  }
  errno = error;
}
int interrupted_waits(void) {
  struct sigaction old;
  for (int restart = 0; restart < 2; ++restart) {
    struct sigaction act = {SA_SIGINFO | (restart ? SA_RESTART : 0), count_waiter, 0, NULL};
    CHECK(sigaction(SIGUSR1, &act, restart ? NULL : &old) == 0);
    for (int kind = 0; kind < WAITS; ++kind) {
      struct waiter* w = &g_waiters[kind];
      if (start_waiter(kind)) return __LINE__ * 100 + kind;
      usleep(20000);  // it is asleep by now
      g_ran_on[kind] = 0;
      if (w->done || pthread_kill(w->thread, SIGUSR1)) return __LINE__ * 100 + kind;
      for (int i = 0; i < 3000 && !g_ran_on[kind]; ++i) usleep(1000);
      if (g_ran_on[kind] != 1) return __LINE__ * 100 + kind;  // handled while it waits
      // EINTR: a wait with a limit whatever the handler, the others without SA_RESTART; never for the locks.
      const int limited = kind == WAIT_SEM_TIMED || kind == WAIT_FUTEX_TIMED || kind == WAIT_POLL;
      const int ends = limited || (!restart && (kind == WAIT_SEM || kind == WAIT_FUTEX));
      for (int i = 0; i < (ends ? 3000 : 50) && !w->done; ++i) usleep(1000);
      if (ends && !(w->done && w->result == -1 && w->error == EINTR)) return __LINE__ * 100 + kind;
      const int woken = kind == WAIT_COND_TIMED || (!restart && kind == WAIT_COND);  // for nothing, as bionic's
      if (!ends && w->done != woken) return __LINE__ * 100 + kind;
      if (release_waiter(kind)) return __LINE__ * 100 + kind;
      if (!ends && w->result != 0) return __LINE__ * 100 + kind;
    }
  }
  CHECK(sigaction(SIGUSR1, &old, NULL) == 0);
  return 0;
}

// A collector that stops the other threads as Boehm's does (Unity, Mono): a signal to each, whose handler posts a
// semaphore, then waits in sigsuspend for the signal that lets it go on.
static unsigned g_answers;
static volatile int g_world_stopped;
static void stop_here(int sig, struct siginfo* info, void* context) {
  (void)sig, (void)info, (void)context;
  const int error = errno;
  const unsigned long all_but_go = ~bit(SIGUSR2);
  sem_post(&g_answers);
  while (g_world_stopped) sigsuspend(&all_but_go);
  sem_post(&g_answers);
  errno = error;
}
static void go_on(int sig, struct siginfo* info, void* context) { (void)sig, (void)info, (void)context; }
static int all_answered(int count) {
  const struct timespec late = in_seconds(REALTIME, 10);
  while (count) {
    if (sem_timedwait(&g_answers, &late) == 0) --count;
    else CHECK(errno == EINTR);
  }
  return 0;
}
int stopped_world(void) {
  const struct sigaction stop = {SA_SIGINFO | SA_RESTART, stop_here, ~0ul, NULL}, go = {SA_SIGINFO | SA_RESTART, go_on, 0, NULL};
  struct sigaction old, old2;
  CHECK(sem_init(&g_answers, 0, 0) == 0 && sigaction(SIGUSR1, &stop, &old) == 0 && sigaction(SIGUSR2, &go, &old2) == 0);
  static const int kinds[] = {WAIT_SEM, WAIT_MUTEX, WAIT_COND, WAIT_RWLOCK, WAIT_FUTEX, WAIT_JOIN};
  enum { KINDS = sizeof kinds / sizeof *kinds };
  for (int i = 0; i < KINDS; ++i) CHECK(start_waiter(kinds[i]) == 0);
  for (int round = 0; round < 100; ++round) {
    g_world_stopped = 1;
    for (int i = 0; i < KINDS; ++i) CHECK(pthread_kill(g_waiters[kinds[i]].thread, SIGUSR1) == 0);
    CHECK(all_answered(KINDS) == 0);
    g_world_stopped = 0;
    for (int i = 0; i < KINDS; ++i) CHECK(pthread_kill(g_waiters[kinds[i]].thread, SIGUSR2) == 0);
    CHECK(all_answered(KINDS) == 0);
  }
  for (int i = 0; i < KINDS; ++i) {
    CHECK(!g_waiters[kinds[i]].done && release_waiter(kinds[i]) == 0 && g_waiters[kinds[i]].result == 0);
  }
  CHECK(sigaction(SIGUSR1, &old, NULL) == 0 && sigaction(SIGUSR2, &old2, NULL) == 0);
  return 0;
}
