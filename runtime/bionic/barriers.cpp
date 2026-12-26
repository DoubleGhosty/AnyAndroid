// pthread.h's barriers and spin locks, as bionic's (pthread_barrier.cpp and pthread_spinlock.cpp at
// android-17.0.0_r1), on the words of the .so's objects.
#include "bionic/internal.h"
#include "bionic/waits.h"

namespace aa::bionic {

namespace {

constexpr int kSerialThread = -1;  // PTHREAD_BARRIER_SERIAL_THREAD
constexpr uint32_t kWait = 0, kRelease = 1;

// pthread_barrier_t: 32 bytes. Each round lets `init_count` threads in, then out.
struct Barrier {
  uint32_t init_count;
  std::atomic<uint32_t> state;       // kWait while threads arrive, kRelease while they leave
  std::atomic<uint32_t> wait_count;  // entered and not yet out
  uint32_t shared;
  uint32_t reserved[4];
};
static_assert(sizeof(Barrier) == 32);

int AA_SYSV bi_barrierattr_init(int* attr) {
  *attr = 0;
  return 0;
}
int AA_SYSV bi_barrierattr_getpshared(const int* attr, int* shared) {
  *shared = *attr & 1;
  return 0;
}
int AA_SYSV bi_barrierattr_setpshared(int* attr, int shared) {
  *attr = (*attr & ~1) | (shared == 1);
  return 0;
}

int AA_SYSV bi_barrier_init(Barrier* b, const int* attr, unsigned count) {
  if (count == 0) return kEINVAL;
  b->init_count = count;
  b->state.store(kWait);
  b->wait_count.store(0);
  b->shared = attr && (*attr & 1);
  return 0;
}

int AA_SYSV bi_barrier_wait(Barrier* b) {
  while (b->state.load() == kRelease) wait_on(b->state, kRelease);  // the round before is not over
  uint32_t before = b->wait_count.load();
  do {
    if (before >= b->init_count) return kEINVAL;
  } while (!b->wait_count.compare_exchange_weak(before, before + 1));
  int result = 0;
  if (before + 1 == b->init_count) {
    result = kSerialThread;
    if (before != 0) {
      b->state.store(kRelease);
      wake_all(b->state);
    }
  } else {
    while (b->state.load() == kWait) wait_on(b->state, kWait);
  }
  if (b->wait_count.fetch_sub(1) == 1) {
    b->state.store(kWait);
    wake_all(b->state);
  }
  return result;
}

int AA_SYSV bi_barrier_destroy(Barrier* b) {
  if (b->init_count == 0) return kEINVAL;
  while (b->state.load() == kRelease) wait_on(b->state, kRelease);
  if (b->wait_count.load() != 0) return kEBUSY;
  b->init_count = 0;
  return 0;
}

// pthread_spinlock_t: 8 bytes, the first word 0 free, 1 locked, 2 locked with a thread asleep: after
// 10000 attempts, a thread waits instead of spinning.
using Word = std::atomic<uint32_t>;
int AA_SYSV bi_spin_init(Word* lock, int) {
  lock->store(0);
  return 0;
}
int AA_SYSV bi_spin_trylock(Word* lock) {
  uint32_t free = 0;
  return lock->compare_exchange_strong(free, 1, std::memory_order_acquire) ? 0 : kEBUSY;
}
int AA_SYSV bi_spin_lock(Word* lock) {
  for (int i = 0; i < 10000; ++i) {
    if (bi_spin_trylock(lock) == 0) return 0;
  }
  while (lock->exchange(2, std::memory_order_acquire) != 0) wait_on(*lock, 2);
  return 0;
}
int AA_SYSV bi_spin_unlock(Word* lock) {
  if (lock->exchange(0, std::memory_order_release) == 2) wake_one(*lock);
  return 0;
}

}  // namespace

void add_barriers(Table& t) {
  t["pthread_barrierattr_init"] = addr(&bi_barrierattr_init);
  t["pthread_barrierattr_destroy"] = addr(&bi_barrierattr_init);  // 0 too
  t["pthread_barrierattr_getpshared"] = addr(&bi_barrierattr_getpshared);
  t["pthread_barrierattr_setpshared"] = addr(&bi_barrierattr_setpshared);
  t["pthread_barrier_init"] = addr(&bi_barrier_init);
  t["pthread_barrier_wait"] = addr(&bi_barrier_wait);
  t["pthread_barrier_destroy"] = addr(&bi_barrier_destroy);
  t["pthread_spin_init"] = addr(&bi_spin_init);
  t["pthread_spin_destroy"] = addr(&bi_spin_trylock);  // EBUSY while it is held
  t["pthread_spin_trylock"] = addr(&bi_spin_trylock);
  t["pthread_spin_lock"] = addr(&bi_spin_lock);
  t["pthread_spin_unlock"] = addr(&bi_spin_unlock);
}

}  // namespace aa::bionic
