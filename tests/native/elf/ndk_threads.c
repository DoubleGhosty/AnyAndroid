// pthread.h, semaphore.h, threads.h and sched.h beyond the basics (test_bionic.cpp, test_arm64.cpp),
// called as a library of the NDK calls them, on x86_64 and on arm64: waits with a time limit on both
// clocks, read-write locks and their preference, barriers, spin locks, cleanup handlers, C11's
// threads, the clocks of processor time. Expected results are bionic's (android-17.0.0_r1). Each
// function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EPERM = 1, ESRCH = 3, EAGAIN = 11, EBUSY = 16, EINVAL = 22, EDEADLK = 35, ENOSYS = 38, EOVERFLOW = 75, ETIMEDOUT = 110 };
enum { REALTIME = 0, MONOTONIC = 1 };
enum { thrd_success = 0, thrd_busy = 1, thrd_error = 2, thrd_timedout = 4 };

typedef long pthread_t;
typedef struct { int32_t private[10]; } pthread_mutex_t;
typedef struct { int32_t private[12]; } pthread_cond_t;
typedef struct { int32_t private[14]; } pthread_rwlock_t;
typedef struct { int64_t private[4]; } pthread_barrier_t;
typedef struct { int64_t private; } pthread_spinlock_t;
typedef struct { uint32_t flags; char rest[52]; } pthread_attr_t;
typedef struct { unsigned count; int reserved[3]; } sem_t;
struct timespec { long tv_sec, tv_nsec; };
struct cleanup { struct cleanup* previous; void (*routine)(void*); void* arg; };

extern int* __errno(void);
#define errno (*__errno())
extern int pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*), pthread_join(pthread_t, void**);
extern pthread_t pthread_self(void);
extern _Noreturn void pthread_exit(void*);
extern int pthread_mutexattr_init(long*), pthread_mutexattr_settype(long*, int), pthread_mutexattr_setpshared(long*, int), pthread_mutexattr_getpshared(const long*, int*);
extern int pthread_mutex_init(pthread_mutex_t*, const long*), pthread_mutex_lock(pthread_mutex_t*), pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_mutex_trylock(pthread_mutex_t*), pthread_mutex_timedlock(pthread_mutex_t*, const struct timespec*);
extern int pthread_mutex_timedlock_monotonic_np(pthread_mutex_t*, const struct timespec*), pthread_mutex_clocklock(pthread_mutex_t*, int, const struct timespec*);
extern int pthread_condattr_init(long*), pthread_condattr_setclock(long*, int), pthread_cond_init(pthread_cond_t*, const long*), pthread_cond_signal(pthread_cond_t*);
extern int pthread_cond_timedwait(pthread_cond_t*, pthread_mutex_t*, const struct timespec*), pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
extern int pthread_cond_timedwait_monotonic_np(pthread_cond_t*, pthread_mutex_t*, const struct timespec*), pthread_cond_clockwait(pthread_cond_t*, pthread_mutex_t*, int, const struct timespec*);
extern int pthread_rwlockattr_init(long*), pthread_rwlockattr_destroy(long*), pthread_rwlockattr_setkind_np(long*, int), pthread_rwlockattr_getkind_np(const long*, int*);
extern int pthread_rwlockattr_setpshared(long*, int), pthread_rwlockattr_getpshared(const long*, int*);
extern int pthread_rwlock_init(pthread_rwlock_t*, const long*), pthread_rwlock_destroy(pthread_rwlock_t*), pthread_rwlock_rdlock(pthread_rwlock_t*), pthread_rwlock_wrlock(pthread_rwlock_t*);
extern int pthread_rwlock_tryrdlock(pthread_rwlock_t*), pthread_rwlock_trywrlock(pthread_rwlock_t*), pthread_rwlock_unlock(pthread_rwlock_t*);
extern int pthread_rwlock_timedrdlock(pthread_rwlock_t*, const struct timespec*), pthread_rwlock_timedwrlock(pthread_rwlock_t*, const struct timespec*);
extern int pthread_rwlock_timedrdlock_monotonic_np(pthread_rwlock_t*, const struct timespec*), pthread_rwlock_timedwrlock_monotonic_np(pthread_rwlock_t*, const struct timespec*);
extern int pthread_rwlock_clockrdlock(pthread_rwlock_t*, int, const struct timespec*), pthread_rwlock_clockwrlock(pthread_rwlock_t*, int, const struct timespec*);
extern int pthread_barrierattr_init(int*), pthread_barrierattr_setpshared(int*, int), pthread_barrierattr_getpshared(const int*, int*), pthread_barrierattr_destroy(int*);
extern int pthread_barrier_init(pthread_barrier_t*, const int*, unsigned), pthread_barrier_wait(pthread_barrier_t*), pthread_barrier_destroy(pthread_barrier_t*);
extern int pthread_spin_init(pthread_spinlock_t*, int), pthread_spin_lock(pthread_spinlock_t*), pthread_spin_trylock(pthread_spinlock_t*), pthread_spin_unlock(pthread_spinlock_t*), pthread_spin_destroy(pthread_spinlock_t*);
extern int sem_init(sem_t*, int, unsigned), sem_post(sem_t*), sem_wait(sem_t*), sem_trywait(sem_t*), sem_getvalue(sem_t*, int*), sem_timedwait(sem_t*, const struct timespec*);
extern int sem_timedwait_monotonic_np(sem_t*, const struct timespec*), sem_clockwait(sem_t*, int, const struct timespec*), sem_close(sem_t*), sem_unlink(const char*);
extern sem_t* sem_open(const char*, int, ...);
extern void __pthread_cleanup_push(struct cleanup*, void (*)(void*), void*), __pthread_cleanup_pop(struct cleanup*, int);
extern int pthread_key_create(unsigned*, void (*)(void*)), pthread_setspecific(unsigned, const void*);
extern int mtx_init(pthread_mutex_t*, int), mtx_lock(pthread_mutex_t*), mtx_trylock(pthread_mutex_t*), mtx_timedlock(pthread_mutex_t*, const struct timespec*), mtx_unlock(pthread_mutex_t*);
extern void mtx_destroy(pthread_mutex_t*), cnd_destroy(pthread_cond_t*), call_once(int*, void (*)(void)), thrd_yield(void), tss_delete(unsigned);
extern int cnd_init(pthread_cond_t*), cnd_signal(pthread_cond_t*), cnd_broadcast(pthread_cond_t*), cnd_wait(pthread_cond_t*, pthread_mutex_t*), cnd_timedwait(pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
extern int thrd_create(pthread_t*, int (*)(void*), void*), thrd_join(pthread_t, int*), thrd_detach(pthread_t), thrd_equal(pthread_t, pthread_t), thrd_sleep(const struct timespec*, struct timespec*);
extern pthread_t thrd_current(void);
extern _Noreturn void thrd_exit(int);
extern int tss_create(unsigned*, void (*)(void*)), tss_set(unsigned, void*);
extern void* tss_get(unsigned);
extern int clock_gettime(int, struct timespec*), clock_nanosleep(int, int, const struct timespec*, struct timespec*), clock_getcpuclockid(int, int*), pthread_getcpuclockid(pthread_t, int*), clock_settime(int, const struct timespec*);
extern int pthread_attr_init(pthread_attr_t*), pthread_attr_setinheritsched(pthread_attr_t*, int), pthread_attr_getinheritsched(const pthread_attr_t*, int*);
extern int sched_getscheduler(int), sched_setscheduler(int, int, const int*), sched_setparam(int, const int*), sched_getparam(int, int*), sched_rr_get_interval(int, struct timespec*), sched_getcpu(void);
extern int pthread_setschedprio(pthread_t, int), pthread_getaffinity_np(pthread_t, size_t, uint64_t*), pthread_setaffinity_np(pthread_t, size_t, const uint64_t*), __sched_cpucount(size_t, const uint64_t*);
extern uint64_t* __sched_cpualloc(size_t);
extern void __sched_cpufree(uint64_t*);

static long now(int clock) {
  struct timespec t;
  clock_gettime(clock, &t);
  return t.tv_sec * 1000000000 + t.tv_nsec;
}
static struct timespec after(int clock, long ms) {
  long t = now(clock) + ms * 1000000;
  struct timespec at = {t / 1000000000, t % 1000000000};
  return at;
}
static long value(struct timespec t) { return t.tv_sec * 1000000000 + t.tv_nsec; }
static void pause_ms(long ms) {
  struct timespec t = {ms / 1000, ms % 1000 * 1000000};
  clock_nanosleep(MONOTONIC, 0, &t, NULL);
}
static const struct timespec kBad = {1, 1000000000}, kPast = {-1, 0};

// What a second thread does with a lock while the first waits for it.
struct held {
  void* lock;
  int (*take)(void*), (*give)(void*);
  int ready, told;  // atomic
  int error;
};
static void* hold(void* p) {
  struct held* h = p;
  h->error = h->take(h->lock);
  __atomic_store_n(&h->ready, 1, __ATOMIC_SEQ_CST);
  // Not for a fixed time: on a busy machine the first thread's waits last longer than any. (Ten seconds at most.)
  for (int i = 0; i < 1000 && !__atomic_load_n(&h->told, __ATOMIC_SEQ_CST); ++i) pause_ms(10);
  pause_ms(30);
  h->error |= h->give(h->lock);
  return NULL;
}
// The lock is given back 30 ms after let_go.
static void let_go(struct held* h) { __atomic_store_n(&h->told, 1, __ATOMIC_SEQ_CST); }
static pthread_t held_by_another(struct held* h, void* lock, void* take, void* give) {
  *h = (struct held){lock, (int (*)(void*))take, (int (*)(void*))give, 0, 0, 0};
  pthread_t t = 0;
  pthread_create(&t, NULL, hold, h);
  while (!__atomic_load_n(&h->ready, __ATOMIC_SEQ_CST)) thrd_yield();
  return t;
}

int timed_mutexes(void) {
  pthread_mutex_t m;
  long attr;
  int shared;
  CHECK(pthread_mutexattr_init(&attr) == 0 && pthread_mutexattr_setpshared(&attr, 1) == 0 && attr == 0x10);
  CHECK(pthread_mutexattr_getpshared(&attr, &shared) == 0 && shared == 1 && pthread_mutexattr_setpshared(&attr, 2) == EINVAL);
  for (int type = 0; type < 3; ++type) {
    CHECK(pthread_mutexattr_init(&attr) == 0 && pthread_mutexattr_settype(&attr, type) == 0 && pthread_mutex_init(&m, &attr) == 0);
    struct held h;
    pthread_t t = held_by_another(&h, &m, pthread_mutex_lock, pthread_mutex_unlock);
    struct timespec at = after(REALTIME, 30);
    CHECK(pthread_mutex_timedlock(&m, &at) == ETIMEDOUT && now(REALTIME) >= value(at));
    at = after(MONOTONIC, 10);
    CHECK(pthread_mutex_timedlock_monotonic_np(&m, &at) == ETIMEDOUT && now(MONOTONIC) >= value(at));
    at = after(MONOTONIC, 5);
    CHECK(pthread_mutex_clocklock(&m, MONOTONIC, &at) == ETIMEDOUT && now(MONOTONIC) >= value(at));
    CHECK(pthread_mutex_clocklock(&m, 7, &at) == EINVAL && pthread_mutex_timedlock(&m, &kBad) == EINVAL && pthread_mutex_timedlock(&m, &kPast) == ETIMEDOUT);
    at = after(REALTIME, 5000);
    let_go(&h);
    CHECK(pthread_mutex_timedlock(&m, &at) == 0 && now(REALTIME) < value(at));  // given back in time
    CHECK(pthread_join(t, NULL) == 0 && h.error == 0);
    if (type == 0) CHECK(pthread_mutex_timedlock(&m, &kPast) == ETIMEDOUT);
    if (type == 1) CHECK(pthread_mutex_timedlock(&m, &kBad) == 0 && pthread_mutex_unlock(&m) == 0);  // ours: the time is not read
    if (type == 2) CHECK(pthread_mutex_timedlock(&m, &at) == EDEADLK);
    CHECK(pthread_mutex_unlock(&m) == 0);
    CHECK(pthread_mutex_timedlock(&m, &kBad) == 0 && pthread_mutex_unlock(&m) == 0);  // free: neither
  }
  return 0;
}

int timed_conditions(void) {
  pthread_mutex_t m = {{0}};
  pthread_cond_t c = {{0}}, monotonic;
  long attr;
  CHECK(pthread_condattr_init(&attr) == 0 && pthread_condattr_setclock(&attr, MONOTONIC) == 0 && pthread_cond_init(&monotonic, &attr) == 0);
  CHECK(pthread_mutex_lock(&m) == 0);
  struct timespec at = after(REALTIME, 20);
  CHECK(pthread_cond_timedwait(&c, &m, &at) == ETIMEDOUT && now(REALTIME) >= value(at));
  at = after(MONOTONIC, 20);
  CHECK(pthread_cond_timedwait(&monotonic, &m, &at) == ETIMEDOUT && now(MONOTONIC) >= value(at));
  at = after(MONOTONIC, 5);
  CHECK(pthread_cond_timedwait_monotonic_np(&c, &m, &at) == ETIMEDOUT && now(MONOTONIC) >= value(at));
  at = after(REALTIME, 5);
  CHECK(pthread_cond_clockwait(&monotonic, &m, REALTIME, &at) == ETIMEDOUT && now(REALTIME) >= value(at));
  CHECK(pthread_cond_clockwait(&c, &m, 2, &at) == EINVAL && pthread_cond_timedwait(&c, &m, &kBad) == EINVAL && pthread_cond_timedwait(&c, &m, &kPast) == ETIMEDOUT);
  CHECK(pthread_mutex_trylock(&m) == EBUSY && pthread_mutex_unlock(&m) == 0);  // taken again each time
  return 0;
}

struct counted {
  pthread_rwlock_t lock;
  int order;  // atomic
  int reader, writer;
};
static void* write_once(void* p) {
  struct counted* c = p;
  pthread_rwlock_wrlock(&c->lock);
  c->writer = __atomic_add_fetch(&c->order, 1, __ATOMIC_SEQ_CST);
  pthread_rwlock_unlock(&c->lock);
  return NULL;
}
static void* read_once(void* p) {
  struct counted* c = p;
  pthread_rwlock_rdlock(&c->lock);
  c->reader = __atomic_add_fetch(&c->order, 1, __ATOMIC_SEQ_CST);
  pthread_rwlock_unlock(&c->lock);
  return NULL;
}

int read_write_locks(void) {
  pthread_rwlock_t l = {{0}};
  struct held h;
  pthread_t t = held_by_another(&h, &l, pthread_rwlock_wrlock, pthread_rwlock_unlock);
  struct timespec at = after(REALTIME, 15);
  CHECK(pthread_rwlock_timedrdlock(&l, &at) == ETIMEDOUT && now(REALTIME) >= value(at));
  at = after(REALTIME, 5);
  CHECK(pthread_rwlock_timedwrlock(&l, &at) == ETIMEDOUT && now(REALTIME) >= value(at));
  at = after(MONOTONIC, 5);
  CHECK(pthread_rwlock_timedrdlock_monotonic_np(&l, &at) == ETIMEDOUT && now(MONOTONIC) >= value(at));
  at = after(MONOTONIC, 5);
  CHECK(pthread_rwlock_timedwrlock_monotonic_np(&l, &at) == ETIMEDOUT && now(MONOTONIC) >= value(at));
  at = after(MONOTONIC, 5);
  CHECK(pthread_rwlock_clockrdlock(&l, MONOTONIC, &at) == ETIMEDOUT && pthread_rwlock_clockwrlock(&l, REALTIME, &kPast) == ETIMEDOUT);
  CHECK(pthread_rwlock_clockrdlock(&l, 4, &at) == EINVAL && pthread_rwlock_timedrdlock(&l, &kBad) == EINVAL);
  CHECK(pthread_rwlock_tryrdlock(&l) == EBUSY && pthread_rwlock_trywrlock(&l) == EBUSY);
  at = after(REALTIME, 5000);
  let_go(&h);
  CHECK(pthread_rwlock_timedrdlock(&l, &at) == 0 && pthread_join(t, NULL) == 0 && h.error == 0);
  CHECK(pthread_rwlock_rdlock(&l) == 0 && pthread_rwlock_trywrlock(&l) == EBUSY && pthread_rwlock_destroy(&l) == EBUSY);
  CHECK(pthread_rwlock_unlock(&l) == 0 && pthread_rwlock_unlock(&l) == 0 && pthread_rwlock_unlock(&l) == EPERM);
  CHECK(pthread_rwlock_timedwrlock(&l, &kBad) == 0 && pthread_rwlock_wrlock(&l) == EDEADLK && pthread_rwlock_rdlock(&l) == EDEADLK);
  CHECK(pthread_rwlock_unlock(&l) == 0 && pthread_rwlock_destroy(&l) == 0);

  long attr = 7;
  int v;
  CHECK(pthread_rwlockattr_init(&attr) == 0 && attr == 0 && pthread_rwlockattr_setpshared(&attr, 1) == 0 && attr == 1);
  CHECK(pthread_rwlockattr_getpshared(&attr, &v) == 0 && v == 1 && pthread_rwlockattr_setpshared(&attr, 2) == EINVAL);
  CHECK(pthread_rwlockattr_setkind_np(&attr, 1) == 0 && attr == 3 && pthread_rwlockattr_getkind_np(&attr, &v) == 0 && v == 1);
  CHECK(pthread_rwlockattr_setkind_np(&attr, 2) == EINVAL);
  // A writer waits for our reading; a new reader goes before it, or after with the preference.
  for (int prefer = 0; prefer < 2; ++prefer) {
    struct counted c = {.order = 0};
    CHECK(pthread_rwlockattr_init(&attr) == 0 && pthread_rwlockattr_setkind_np(&attr, prefer) == 0);
    CHECK(pthread_rwlock_init(&c.lock, &attr) == 0 && pthread_rwlock_rdlock(&c.lock) == 0);
    pthread_t writer, reader;
    CHECK(pthread_create(&writer, NULL, write_once, &c) == 0);
    pause_ms(40);
    int r = pthread_rwlock_tryrdlock(&c.lock);
    for (int i = 0; prefer && r == 0 && i < 2000; ++i) {  // the writer has not come to the lock yet
      CHECK(pthread_rwlock_unlock(&c.lock) == 0);
      pause_ms(5);
      r = pthread_rwlock_tryrdlock(&c.lock);
    }
    CHECK(r == (prefer ? EBUSY : 0));
    if (!prefer) CHECK(pthread_rwlock_unlock(&c.lock) == 0);
    CHECK(pthread_create(&reader, NULL, read_once, &c) == 0);
    pause_ms(40);
    for (int i = 0; !prefer && !__atomic_load_n(&c.order, __ATOMIC_SEQ_CST) && i < 2000; ++i) pause_ms(5);  // it reads beside us
    CHECK(pthread_rwlock_unlock(&c.lock) == 0 && pthread_join(writer, NULL) == 0 && pthread_join(reader, NULL) == 0);
    CHECK(prefer ? c.writer == 1 && c.reader == 2 : c.reader == 1 && c.writer == 2);
  }
  // A writer that gives up lets in the readers it held back.
  pthread_rwlockattr_init(&attr), pthread_rwlockattr_setkind_np(&attr, 1);
  struct counted c = {.order = 0};
  pthread_t reader;
  CHECK(pthread_rwlock_init(&c.lock, &attr) == 0);
  t = held_by_another(&h, &c.lock, pthread_rwlock_rdlock, pthread_rwlock_unlock);
  long start = now(MONOTONIC);
  CHECK(pthread_create(&reader, NULL, read_once, &c) == 0 && pthread_join(reader, NULL) == 0 && c.reader == 1);
  at = after(REALTIME, 60);
  CHECK(pthread_rwlock_timedwrlock(&c.lock, &at) == ETIMEDOUT);
  CHECK(pthread_rwlock_tryrdlock(&c.lock) == 0 && pthread_rwlock_unlock(&c.lock) == 0 && now(MONOTONIC) - start < 9000000000);  // none waited for the end
  let_go(&h);
  CHECK(pthread_join(t, NULL) == 0 && pthread_rwlockattr_destroy(&attr) == 0 && attr == -1);
  return 0;
}

static void* post_later(void* p) {
  pause_ms(40);
  sem_post(p);
  return NULL;
}
int semaphores(void) {
  sem_t s;
  int v;
  errno = 0;
  CHECK(sem_init(&s, 0, 0x40000000) == -1 && errno == EINVAL && sem_init(&s, 0, 0x3fffffff) == 0);
  errno = 0;
  CHECK(sem_post(&s) == -1 && errno == EOVERFLOW && sem_getvalue(&s, &v) == 0 && v == 0x3fffffff);
  CHECK(sem_init(&s, 0, 1) == 0 && sem_timedwait(&s, NULL) == 0);  // free: the time is not read
  errno = 0;
  CHECK(sem_timedwait(&s, NULL) == -1 && errno == EINVAL && (errno = 0, sem_timedwait(&s, &kBad)) == -1 && errno == EINVAL);
  struct timespec at = after(REALTIME, 15);
  errno = 0;
  CHECK(sem_timedwait(&s, &at) == -1 && errno == ETIMEDOUT && now(REALTIME) >= value(at));
  at = after(MONOTONIC, 5), errno = 0;
  CHECK(sem_timedwait_monotonic_np(&s, &at) == -1 && errno == ETIMEDOUT && now(MONOTONIC) >= value(at));
  at = after(MONOTONIC, 5), errno = 0;
  CHECK(sem_clockwait(&s, MONOTONIC, &at) == -1 && errno == ETIMEDOUT && sem_clockwait(&s, 7, &at) == EINVAL);
  errno = 0;
  CHECK(sem_trywait(&s) == -1 && errno == EAGAIN);
  pthread_t t;
  CHECK(pthread_create(&t, NULL, post_later, &s) == 0);
  at = after(MONOTONIC, 5000);
  CHECK(sem_clockwait(&s, MONOTONIC, &at) == 0 && pthread_join(t, NULL) == 0 && sem_getvalue(&s, &v) == 0 && v == 0);
  errno = 0;
  CHECK(!sem_open("/s", 0100, 0600, 1) && errno == ENOSYS && sem_close(&s) == -1 && sem_unlink("/s") == -1);
  return 0;
}

enum { kThreads = 5, kRounds = 200 };
struct rounds {
  pthread_barrier_t barrier;
  pthread_spinlock_t spin;
  int arrived[kRounds];  // atomic
  int serial;            // atomic
  int wrong;             // atomic
  long total;            // under `spin`
};
static void* go_round(void* p) {
  struct rounds* r = p;
  for (int i = 0; i < kRounds; ++i) {
    __atomic_add_fetch(&r->arrived[i], 1, __ATOMIC_SEQ_CST);
    int result = pthread_barrier_wait(&r->barrier);
    if (result == -1) __atomic_add_fetch(&r->serial, 1, __ATOMIC_SEQ_CST);
    else if (result) __atomic_store_n(&r->wrong, __LINE__, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&r->arrived[i], __ATOMIC_SEQ_CST) != kThreads) __atomic_store_n(&r->wrong, __LINE__, __ATOMIC_SEQ_CST);
    for (int j = 0; j < 20; ++j) {
      pthread_spin_lock(&r->spin);
      r->total = r->total + 1;
      pthread_spin_unlock(&r->spin);
    }
  }
  return NULL;
}
int barriers_and_spin_locks(void) {
  static struct rounds r;
  int attr = 5, shared;
  CHECK(pthread_barrierattr_init(&attr) == 0 && attr == 0 && pthread_barrierattr_setpshared(&attr, 1) == 0);
  CHECK(pthread_barrierattr_getpshared(&attr, &shared) == 0 && shared == 1 && pthread_barrierattr_destroy(&attr) == 0 && attr == 0);
  CHECK(pthread_barrier_init(&r.barrier, NULL, 0) == EINVAL && pthread_barrier_init(&r.barrier, &attr, 1) == 0);
  CHECK(pthread_barrier_wait(&r.barrier) == -1 && pthread_barrier_wait(&r.barrier) == -1);
  CHECK(pthread_barrier_destroy(&r.barrier) == 0 && pthread_barrier_destroy(&r.barrier) == EINVAL);
  CHECK(pthread_barrier_init(&r.barrier, NULL, kThreads) == 0 && pthread_spin_init(&r.spin, 0) == 0);
  pthread_t t[kThreads];
  for (int i = 0; i < kThreads; ++i) CHECK(pthread_create(&t[i], NULL, go_round, &r) == 0);
  for (int i = 0; i < kThreads; ++i) CHECK(pthread_join(t[i], NULL) == 0);
  if (r.wrong) return r.wrong;
  CHECK(r.serial == kRounds && r.total == (long)kThreads * kRounds * 20 && pthread_barrier_destroy(&r.barrier) == 0);
  CHECK(pthread_spin_trylock(&r.spin) == 0 && pthread_spin_trylock(&r.spin) == EBUSY && pthread_spin_destroy(&r.spin) == EBUSY);
  CHECK(pthread_spin_unlock(&r.spin) == 0 && pthread_spin_destroy(&r.spin) == 0);
  return 0;
}

static char g_trace[8];
static int g_traced;
static unsigned g_key;
static void trace(void* letter) { g_trace[g_traced++] = *(const char*)letter; }
static void* leave_early(void* unused) {
  struct cleanup a, b, c;
  pthread_setspecific(g_key, "k");
  __pthread_cleanup_push(&a, trace, "a");
  __pthread_cleanup_push(&b, trace, "b");
  __pthread_cleanup_push(&c, trace, "c");
  __pthread_cleanup_pop(&c, 1);
  __pthread_cleanup_push(&c, trace, "d");
  __pthread_cleanup_pop(&c, 0);
  pthread_exit(unused);
}
int cleanup_handlers(void) {
  pthread_t t;
  void* result = NULL;
  g_traced = 0;
  CHECK(pthread_key_create(&g_key, trace) == 0 && pthread_create(&t, NULL, leave_early, &g_key) == 0);
  CHECK(pthread_join(t, &result) == 0 && result == &g_key && g_traced == 4);
  CHECK(g_trace[0] == 'c' && g_trace[1] == 'b' && g_trace[2] == 'a' && g_trace[3] == 'k');  // the keys last
  return 0;
}

struct ping {
  pthread_mutex_t m;
  pthread_cond_t c;
  int turn, seen;
};
static unsigned g_tss;
static int g_freed, g_once_runs;
static void free_value(void* p) { g_freed += *(int*)p; }
static void run_once(void) { ++g_once_runs; }
static int answer(void* p) {
  struct ping* g = p;
  static int one = 1;
  if (tss_set(g_tss, &one) || tss_get(g_tss) != &one) return -1;
  mtx_lock(&g->m);
  for (int i = 0; i < 50; ++i) {
    while (g->turn != 1) cnd_wait(&g->c, &g->m);
    ++g->seen, g->turn = 0;
    cnd_signal(&g->c);
  }
  mtx_unlock(&g->m);
  thrd_exit(-7);
}
static int nothing(void* p) { return p != NULL; }
int c11_threads(void) {
  static struct ping g;
  static int once;
  pthread_t t;
  int result = 0;
  CHECK(mtx_init(&g.m, 0) == thrd_error && mtx_init(&g.m, 8) == thrd_error && mtx_init(&g.m, 1 | 2) == thrd_success);
  CHECK(mtx_lock(&g.m) == 0 && mtx_trylock(&g.m) == 0 && mtx_unlock(&g.m) == 0 && mtx_unlock(&g.m) == 0 && mtx_unlock(&g.m) == thrd_error);
  CHECK(mtx_init(&g.m, 4) == 0 && cnd_init(&g.c) == 0 && tss_create(&g_tss, free_value) == 0);
  CHECK(mtx_lock(&g.m) == 0 && mtx_trylock(&g.m) == thrd_busy);
  struct timespec at = after(REALTIME, 10);
  CHECK(mtx_timedlock(&g.m, &at) == thrd_timedout && now(REALTIME) >= value(at));
  at = after(REALTIME, 10);
  CHECK(cnd_timedwait(&g.c, &g.m, &at) == thrd_timedout && now(REALTIME) >= value(at) && cnd_timedwait(&g.c, &g.m, &kBad) == thrd_error);
  CHECK(thrd_create(&t, answer, &g) == thrd_success && !thrd_equal(t, thrd_current()) && thrd_equal(thrd_current(), pthread_self()));
  for (int i = 0; i < 50; ++i) {
    g.turn = 1;
    cnd_broadcast(&g.c);
    while (g.turn != 0) cnd_wait(&g.c, &g.m);
    CHECK(g.seen == i + 1);
  }
  CHECK(mtx_unlock(&g.m) == 0 && thrd_join(t, &result) == 0 && result == -7 && g_freed == 1);
  CHECK(thrd_create(&t, nothing, &g) == 0 && thrd_join(t, &result) == 0 && result == 1);
  CHECK(thrd_create(&t, nothing, NULL) == 0 && thrd_detach(t) == 0);
  call_once(&once, run_once), call_once(&once, run_once);
  CHECK(g_once_runs == 1);
  long start = now(MONOTONIC);
  struct timespec d = {0, 20000000};
  CHECK(thrd_sleep(&d, NULL) == 0 && now(MONOTONIC) - start >= 19000000 && thrd_sleep(&kBad, NULL) == -2);
  tss_delete(g_tss), cnd_destroy(&g.c), mtx_destroy(&g.m);
  return 0;
}

static void* spin_for(void* p) {
  long start = now(3 /* CLOCK_THREAD_CPUTIME_ID */);
  while (now(3) - start < 60000000) {
  }
  __atomic_store_n((int*)p, 1, __ATOMIC_SEQ_CST);
  while (__atomic_load_n((int*)p, __ATOMIC_SEQ_CST) != 2) pause_ms(1);
  return NULL;
}
int processor_time(void) {
  int clock = 0, state = 0;
  pthread_t t;
  CHECK(pthread_create(&t, NULL, spin_for, &state) == 0 && pthread_getcpuclockid(t, &clock) == 0 && clock < 0);
  while (__atomic_load_n(&state, __ATOMIC_SEQ_CST) != 1) pause_ms(1);
  long theirs = now(clock);
  CHECK(theirs >= 60000000 && theirs < 5000000000);
  int process = 0, own = 0;
  CHECK(clock_getcpuclockid(0, &process) == 0 && now(process) >= theirs && clock_getcpuclockid(-2, &process) == ESRCH);
  CHECK(pthread_getcpuclockid(pthread_self(), &own) == 0 && own != clock && now(own) <= now(3) + 1000000000);
  __atomic_store_n(&state, 2, __ATOMIC_SEQ_CST);
  CHECK(pthread_join(t, NULL) == 0);
  struct timespec at = after(MONOTONIC, 20);
  CHECK(clock_nanosleep(MONOTONIC, 1, &at, NULL) == 0 && now(MONOTONIC) >= value(at) - 1000000);
  CHECK(clock_nanosleep(MONOTONIC, 1, &at, NULL) == 0 && clock_nanosleep(3, 0, &at, NULL) == EINVAL && clock_nanosleep(MONOTONIC, 0, &kBad, NULL) == EINVAL);
  errno = 0;
  CHECK(clock_settime(REALTIME, &at) == -1 && errno == EPERM && (errno = 0, clock_settime(MONOTONIC, &at)) == -1 && errno == EINVAL);
  return 0;
}

int scheduling(void) {
  pthread_attr_t a;
  int v = 0, zero = 0, ten = 10, hundred = 100;
  CHECK(pthread_attr_init(&a) == 0 && pthread_attr_getinheritsched(&a, &v) == 0 && v == 1);
  CHECK(pthread_attr_setinheritsched(&a, 0) == 0 && a.flags == 8 && pthread_attr_getinheritsched(&a, &v) == 0 && v == 0);
  CHECK(pthread_attr_setinheritsched(&a, 1) == 0 && a.flags == 4 && pthread_attr_setinheritsched(&a, 2) == EINVAL);
  CHECK(sched_getscheduler(0) == 0 && sched_getscheduler(-1) == -1 && sched_getparam(0, &v) == 0 && v == 0);
  errno = 0;
  CHECK(sched_setscheduler(0, 0, &zero) == 0 && sched_setscheduler(0, 1, &ten) == -1 && errno == EPERM);
  errno = 0;
  CHECK(sched_setscheduler(0, 1, &hundred) == -1 && errno == EINVAL && sched_setscheduler(0, 0, &ten) == -1 && sched_setscheduler(0, 9, &zero) == -1);
  CHECK(sched_setparam(0, &zero) == 0 && sched_setparam(0, &ten) == -1 && pthread_setschedprio(pthread_self(), 0) == 0 && pthread_setschedprio(pthread_self(), 3) == EINVAL);
  struct timespec slice = {1, 0};
  CHECK(sched_rr_get_interval(0, &slice) == 0 && slice.tv_sec == 0 && slice.tv_nsec > 0);
  uint64_t* set = __sched_cpualloc(1024);
  CHECK(set && pthread_getaffinity_np(pthread_self(), 128, set) == 0);
  int count = __sched_cpucount(128, set), cpu = sched_getcpu();
  CHECK(count >= 1 && cpu >= 0 && cpu < 1024 && (set[cpu / 64] >> (cpu % 64) & 1));
  CHECK(pthread_setaffinity_np(pthread_self(), 128, set) == 0);
  for (int i = 0; i < 16; ++i) set[i] = 0;
  CHECK(__sched_cpucount(128, set) == 0 && pthread_setaffinity_np(pthread_self(), 128, set) == EINVAL && pthread_getaffinity_np(0, 128, set) == ESRCH);
  __sched_cpufree(set);
  return 0;
}
