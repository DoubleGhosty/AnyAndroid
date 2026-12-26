// pthread.h for code that runs on threads it did not create: mutexes, condition variables,
// pthread_once, thread-specific keys, identities. The .so's structures are filled in place with
// bionic's sizes and initializers (pthread.h at android-17.0.0_r1: pthread_mutex_t is 40 bytes,
// PTHREAD_MUTEX_INITIALIZER and its recursive and error-checking variants put the type in bits
// 14-15 of the first word), so statically initialized objects work without a call.
// The waits are WaitOnAddress/WakeByAddress on those words; read-write locks and semaphores too, and
// threads.h's mtx_t, cnd_t, tss_t and once_flag, which are those of pthread.h under other names.
// Threads themselves: pthread.cpp. Barriers and spin locks: barriers.cpp. Not here: objects shared
// between processes (the attribute is kept, the waits stay in the process).

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

#include "common/clock.h"
#include "bionic/internal.h"
#include "bionic/waits.h"
#include "elf/elf_tls.h"

namespace aa::bionic {

int check_timespec(const Timespec* at) {
  if (!at) return 0;
  if (at->tv_nsec < 0 || at->tv_nsec >= 1000000000) return kEINVAL;
  return at->tv_sec < 0 ? kETIMEDOUT : 0;
}

bool wait_until(std::atomic<uint32_t>& word, uint32_t value, const Timespec* at, bool realtime) {
  auto* address = reinterpret_cast<volatile void*>(&word);
  if (!at) {
    WaitOnAddress(address, &value, sizeof(value), INFINITE);
    return true;
  }
  constexpr int64_t kSecond = 1000000000, kEver = std::numeric_limits<int64_t>::max();
  const int64_t due = at->tv_sec >= kEver / kSecond ? kEver : at->tv_sec * kSecond + at->tv_nsec;
  for (;;) {
    const int64_t left = due - (realtime ? clock::unix_millis() * 1000000 : clock::monotonic_nanos());
    if (left <= 0) return false;
    const auto ms = DWORD(std::min<int64_t>((left - 1) / 1000000 + 1, 0x7fffffff));
    if (WaitOnAddress(address, &value, sizeof(value), ms) || GetLastError() != ERROR_TIMEOUT) return true;
  }
}

int thread_error(int error) {
  switch (error) {
    case 0: return 0;           // thrd_success
    case kENOMEM: return 3;     // thrd_nomem
    case kETIMEDOUT: return 4;  // thrd_timedout
    case kEBUSY: return 1;      // thrd_busy
    default: return 2;          // thrd_error
  }
}

namespace {

constexpr int kNormal = 0, kRecursive = 1, kErrorCheck = 2;

// Our view of bionic's 40-byte pthread_mutex_t.
struct Mutex {
  std::atomic<uint32_t> state;  // bits 14-15: type (as bionic); bits 0-1: 0 free, 1 locked, 2 contended
  std::atomic<uint32_t> owner;  // Windows thread id of the owner
  uint32_t count;               // recursive depth beyond the first lock
  uint32_t reserved[7];
};
static_assert(sizeof(Mutex) == 40);

constexpr uint32_t kTypeShift = 14, kTypeMask = 3u << kTypeShift, kLockMask = 3;

int type_of(const Mutex* m) { return int((m->state.load(std::memory_order_relaxed) & kTypeMask) >> kTypeShift); }

int AA_SYSV bi_mutex_init(Mutex* m, const int64_t* attr) {
  int type = attr ? int(*attr & 0xf) : kNormal;
  if (type > kErrorCheck) return kEINVAL;
  m->state.store(uint32_t(type) << kTypeShift, std::memory_order_relaxed);
  m->owner.store(0, std::memory_order_relaxed);
  m->count = 0;
  return 0;
}

int AA_SYSV bi_mutex_destroy(Mutex* m) {
  if (m->state.load() & kLockMask) return kEBUSY;
  return 0;
}

// The lock word without the owner checks: 1 when taken uncontended, 2 when others may wait.
bool try_take(Mutex* m) {
  uint32_t s = m->state.load(std::memory_order_relaxed);
  uint32_t type_bits = s & kTypeMask;
  uint32_t expected = type_bits;
  return m->state.compare_exchange_strong(expected, type_bits | 1, std::memory_order_acquire);
}

void give(Mutex* m) {
  uint32_t type_bits = m->state.load(std::memory_order_relaxed) & kTypeMask;
  uint32_t s = m->state.exchange(type_bits, std::memory_order_release);
  if ((s & kLockMask) == 2) wake_one(m->state);
}

// Takes `m`, waiting until `at` on its clock (null: as long as it takes).
int lock_until(Mutex* m, const Timespec* at, bool realtime) {
  const uint32_t self = GetCurrentThreadId();
  const int type = type_of(m);
  if (type != kNormal && m->owner.load(std::memory_order_relaxed) == self) {
    if (type == kErrorCheck) return kEDEADLK;
    ++m->count;
    return 0;
  }
  // A normal mutex locked again by its owner waits, as in bionic.
  if (!try_take(m)) {
    if (int e = check_timespec(at)) return e;
    const uint32_t contended = (m->state.load(std::memory_order_relaxed) & kTypeMask) | 2;
    while (m->state.exchange(contended, std::memory_order_acquire) & kLockMask) {
      if (!wait_until(m->state, contended, at, realtime)) return kETIMEDOUT;
    }
  }
  m->owner.store(self, std::memory_order_relaxed);
  return 0;
}

int AA_SYSV bi_mutex_lock(Mutex* m) { return lock_until(m, nullptr, false); }
int AA_SYSV bi_mutex_timedlock(Mutex* m, const Timespec* at) { return lock_until(m, at, true); }
int AA_SYSV bi_mutex_timedlock_monotonic(Mutex* m, const Timespec* at) { return lock_until(m, at, false); }
int AA_SYSV bi_mutex_clocklock(Mutex* m, int clock, const Timespec* at) {
  return clock == kClockRealtime || clock == kClockMonotonic ? lock_until(m, at, clock == kClockRealtime) : kEINVAL;
}

int AA_SYSV bi_mutex_trylock(Mutex* m) {
  uint32_t self = GetCurrentThreadId();
  int type = type_of(m);
  if (type == kRecursive && m->owner.load(std::memory_order_relaxed) == self) {
    ++m->count;
    return 0;
  }
  if (!try_take(m)) return kEBUSY;
  m->owner.store(self, std::memory_order_relaxed);
  return 0;
}

int AA_SYSV bi_mutex_unlock(Mutex* m) {
  int type = type_of(m);
  if (type != kNormal) {
    if ((m->state.load() & kLockMask) == 0 || m->owner.load(std::memory_order_relaxed) != GetCurrentThreadId()) {
      return kEPERM;
    }
    if (m->count) {
      --m->count;
      return 0;
    }
  }
  m->owner.store(0, std::memory_order_relaxed);
  give(m);
  return 0;
}

// pthread_mutexattr_t is a long: the type in bits 0-3 (bionic's MUTEXATTR_TYPE_MASK).
int AA_SYSV bi_mutexattr_init(int64_t* attr) {
  *attr = kNormal;
  return 0;
}
int AA_SYSV bi_mutexattr_destroy(int64_t* attr) {
  *attr = -1;
  return 0;
}
int AA_SYSV bi_mutexattr_settype(int64_t* attr, int type) {
  if (type < kNormal || type > kErrorCheck) return kEINVAL;
  *attr = (*attr & ~int64_t(0xf)) | type;
  return 0;
}
// pthread_mutexattr_setprotocol (bionic: bit 5 of the attribute): PTHREAD_PRIO_NONE (0) or
// PTHREAD_PRIO_INHERIT (1) is recorded; priorities are not inherited here (one priority).
int AA_SYSV bi_mutexattr_setprotocol(int64_t* attr, int protocol) {
  if (protocol != 0 && protocol != 1) return kEINVAL;
  *attr = (*attr & ~int64_t(0x20)) | (int64_t(protocol) << 5);
  return 0;
}
int AA_SYSV bi_mutexattr_getprotocol(const int64_t* attr, int* protocol) {
  *protocol = int((*attr >> 5) & 1);
  return 0;
}
int AA_SYSV bi_mutexattr_gettype(const int64_t* attr, int* type) {
  *type = int(*attr & 0xf);
  return 0;
}
int AA_SYSV bi_mutexattr_setpshared(int64_t* attr, int shared) {  // bit 4
  if (shared != 0 && shared != 1) return kEINVAL;
  *attr = (*attr & ~int64_t(0x10)) | (int64_t(shared) << 4);
  return 0;
}
int AA_SYSV bi_mutexattr_getpshared(const int64_t* attr, int* shared) {
  *shared = int((*attr >> 4) & 1);
  return 0;
}

// pthread_cond_t: 48 bytes on LP64; PTHREAD_COND_INITIALIZER is all zeros. A sequence number
// that every signal changes: a waiter sleeps until it differs from the value it saw before
// releasing the mutex, so a signal between the unlock and the wait is not lost. `flags` holds
// the attribute's bits as bionic's pthread_cond_internal_t: process-shared (bit 0) and the clock
// of pthread_cond_timedwait (bit 1: CLOCK_MONOTONIC, otherwise CLOCK_REALTIME).
struct Cond {
  std::atomic<uint32_t> sequence;
  uint32_t flags;
  uint32_t reserved[10];
};
static_assert(sizeof(Cond) == 48);
constexpr uint32_t kCondSharedMask = 1, kCondClockMask = 2;

// pthread_condattr_t is a long (bionic): the same two bits, 0 by pthread_condattr_init.
int AA_SYSV bi_condattr_init(int64_t* attr) {
  if (!attr) return kEINVAL;
  *attr = 0;
  return 0;
}
int AA_SYSV bi_condattr_destroy(int64_t* attr) {
  if (!attr) return kEINVAL;
  *attr = 0xdeada11d;  // bionic's value for a destroyed attribute
  return 0;
}
int AA_SYSV bi_condattr_setclock(int64_t* attr, int clock) {
  if (clock != 0 && clock != 1) return kEINVAL;  // CLOCK_REALTIME, CLOCK_MONOTONIC only
  *attr = (*attr & ~int64_t(kCondClockMask)) | (int64_t(clock) << 1);
  return 0;
}
int AA_SYSV bi_condattr_getclock(const int64_t* attr, int* clock) {
  *clock = int((*attr & kCondClockMask) >> 1);
  return 0;
}
int AA_SYSV bi_condattr_setpshared(int64_t* attr, int shared) {
  if (shared != 0 && shared != 1) return kEINVAL;  // PTHREAD_PROCESS_PRIVATE, _SHARED
  *attr = (*attr & ~int64_t(kCondSharedMask)) | shared;
  return 0;
}
int AA_SYSV bi_condattr_getpshared(const int64_t* attr, int* shared) {
  *shared = int(*attr & kCondSharedMask);
  return 0;
}

int AA_SYSV bi_cond_init(Cond* c, const int64_t* attr) {
  c->sequence.store(0);
  c->flags = attr ? uint32_t(*attr & (kCondSharedMask | kCondClockMask)) : 0;
  return 0;
}
int AA_SYSV bi_cond_destroy(Cond*) { return 0; }
int AA_SYSV bi_cond_signal(Cond* c) {
  c->sequence.fetch_add(1, std::memory_order_release);
  wake_one(c->sequence);
  return 0;
}
int AA_SYSV bi_cond_broadcast(Cond* c) {
  c->sequence.fetch_add(1, std::memory_order_release);
  wake_all(c->sequence);
  return 0;
}
// Waits for a signal until `at` on its clock (null: as long as it takes): ETIMEDOUT once it has
// passed. A recursive mutex is released and retaken as a whole.
int cond_wait_until(Cond* c, Mutex* m, const Timespec* at, bool realtime) {
  if (int e = check_timespec(at)) return e;
  const uint32_t seen = c->sequence.load(std::memory_order_acquire);
  const uint32_t depth = m->count;
  m->count = 0;
  if (int e = bi_mutex_unlock(m)) {
    m->count = depth;
    return e;
  }
  // Returns at once if a signal came after `seen`.
  const bool woken = wait_until(c->sequence, seen, at, realtime);
  const bool timed_out = !woken && c->sequence.load(std::memory_order_acquire) == seen;
  bi_mutex_lock(m);
  m->count = depth;
  return timed_out ? kETIMEDOUT : 0;
}

int AA_SYSV bi_cond_wait(Cond* c, Mutex* m) { return cond_wait_until(c, m, nullptr, false); }
// On the condition variable's clock: CLOCK_REALTIME, or CLOCK_MONOTONIC by pthread_condattr_setclock.
int AA_SYSV bi_cond_timedwait(Cond* c, Mutex* m, const Timespec* at) {
  return cond_wait_until(c, m, at, !(c->flags & kCondClockMask));
}
int AA_SYSV bi_cond_timedwait_monotonic(Cond* c, Mutex* m, const Timespec* at) { return cond_wait_until(c, m, at, false); }
int AA_SYSV bi_cond_clockwait(Cond* c, Mutex* m, int clock, const Timespec* at) {
  return clock == kClockRealtime || clock == kClockMonotonic ? cond_wait_until(c, m, at, clock == kClockRealtime) : kEINVAL;
}

// pthread_rwlockattr_t is a long: process-shared in bit 0, the kind in bit 1
// (PTHREAD_RWLOCK_PREFER_READER_NP, or PREFER_WRITER_NONRECURSIVE_NP: a new reader lets a waiting
// writer go first).
int AA_SYSV bi_rwlockattr_init(int64_t* attr) {
  *attr = 0;
  return 0;
}
int AA_SYSV bi_rwlockattr_destroy(int64_t* attr) {
  *attr = -1;
  return 0;
}
template <int Bit>
int AA_SYSV bi_rwlockattr_set(int64_t* attr, int value) {
  if (value != 0 && value != 1) return kEINVAL;
  *attr = (*attr & ~(int64_t(1) << Bit)) | (int64_t(value) << Bit);
  return 0;
}
template <int Bit>
int AA_SYSV bi_rwlockattr_get(const int64_t* attr, int* value) {
  *value = int((*attr >> Bit) & 1);
  return 0;
}

// pthread_rwlock_t (56 bytes on LP64, PTHREAD_RWLOCK_INITIALIZER all zeros): the number of readers,
// or kWriter while a writer holds it. `serial` changes each time a waiter may go on; who waits reads
// it before looking at the lock, so a change in between is not lost.
struct RwLock {
  std::atomic<uint32_t> state;
  std::atomic<uint32_t> writer;  // Windows thread id of the writer
  std::atomic<uint32_t> serial;
  std::atomic<uint32_t> waiting_writers;
  uint32_t prefer_writers;
  uint32_t reserved[9];
};
static_assert(sizeof(RwLock) == 56);
constexpr uint32_t kWriter = 0xffffffffu;

void let_waiters_look(RwLock* l) {
  l->serial.fetch_add(1);
  wake_all(l->serial);
}
int AA_SYSV bi_rwlock_init(RwLock* l, const int64_t* attr) {
  std::memset(static_cast<void*>(l), 0, sizeof(*l));
  l->prefer_writers = attr ? uint32_t((*attr >> 1) & 1) : 0;
  return 0;
}
int AA_SYSV bi_rwlock_destroy(RwLock* l) { return l->state.load() ? kEBUSY : 0; }
int AA_SYSV bi_rwlock_tryrdlock(RwLock* l) {
  if (l->prefer_writers && l->waiting_writers.load()) return kEBUSY;
  uint32_t s = l->state.load();
  while (s < kWriter - 1) {
    if (l->state.compare_exchange_weak(s, s + 1, std::memory_order_acquire)) return 0;
  }
  return s == kWriter ? kEBUSY : kEAGAIN;  // held by a writer; as many readers as can be counted
}
int AA_SYSV bi_rwlock_trywrlock(RwLock* l) {
  uint32_t zero = 0;
  if (!l->state.compare_exchange_strong(zero, kWriter, std::memory_order_acquire)) return kEBUSY;
  l->writer.store(GetCurrentThreadId(), std::memory_order_relaxed);
  return 0;
}
// The lock by `attempt`, tried again at each change until `at` on its clock (null: no limit).
int rwlock_until(RwLock* l, int(AA_SYSV* attempt)(RwLock*), const Timespec* at, bool realtime) {
  if (l->writer.load(std::memory_order_relaxed) == GetCurrentThreadId()) return kEDEADLK;
  for (;;) {
    const uint32_t serial = l->serial.load();
    if (int e = attempt(l); e != kEBUSY) return e;
    if (int e = check_timespec(at)) return e;
    if (!wait_until(l->serial, serial, at, realtime)) return kETIMEDOUT;
  }
}
int read_until(RwLock* l, const Timespec* at, bool realtime) { return rwlock_until(l, bi_rwlock_tryrdlock, at, realtime); }
int write_until(RwLock* l, const Timespec* at, bool realtime) {
  if (bi_rwlock_trywrlock(l) == 0) return 0;
  l->waiting_writers.fetch_add(1);
  const int e = rwlock_until(l, bi_rwlock_trywrlock, at, realtime);
  l->waiting_writers.fetch_sub(1);
  if (e && l->prefer_writers) let_waiters_look(l);  // the readers that let this one go first
  return e;
}
int AA_SYSV bi_rwlock_rdlock(RwLock* l) { return read_until(l, nullptr, false); }
int AA_SYSV bi_rwlock_wrlock(RwLock* l) { return write_until(l, nullptr, false); }
template <auto Until, bool Realtime>
int AA_SYSV bi_rwlock_timed(RwLock* l, const Timespec* at) {
  return Until(l, at, Realtime);
}
template <auto Until>
int AA_SYSV bi_rwlock_clock(RwLock* l, int clock, const Timespec* at) {
  return clock == kClockRealtime || clock == kClockMonotonic ? Until(l, at, clock == kClockRealtime) : kEINVAL;
}
int AA_SYSV bi_rwlock_unlock(RwLock* l) {
  uint32_t s = l->state.load(std::memory_order_relaxed);
  if (s == 0) return kEPERM;
  if (s == kWriter) {
    if (l->writer.load(std::memory_order_relaxed) != GetCurrentThreadId()) return kEPERM;
    l->writer.store(0, std::memory_order_relaxed);
    l->state.store(0);
    let_waiters_look(l);
  } else if (l->state.fetch_sub(1) == 1) {
    let_waiters_look(l);
  }
  return 0;
}

// syscall(2) for the calls code issues directly: futex (FUTEX_WAIT and FUTEX_WAKE, private or
// not, with a relative timeout; libc++'s atomic wait; FUTEX_WAIT_BITSET and FUTEX_WAKE_BITSET
// with an absolute timeout on CLOCK_MONOTONIC, or CLOCK_REALTIME with FUTEX_CLOCK_REALTIME, as
// abseil's FutexWaiter uses them: the mask is taken as FUTEX_BITSET_MATCH_ANY), gettid,
// getrandom; others ENOSYS.
constexpr int64_t kSysFutex = 202, kSysGettid = 186, kSysGetrandom = 318;
int64_t AA_SYSV bi_syscall(int64_t number, ...) {
  AA_SYSV_VA_START(ap, number);
  SysvVaList* list = AA_SYSV_VA_PTR(ap);
  int64_t result;
  if (number == kSysFutex) {
    auto* word = reinterpret_cast<volatile uint32_t*>(va_next_gp(list));
    int raw_op = int(va_next_gp(list));
    int op = raw_op & 0x7f;  // without FUTEX_PRIVATE_FLAG (128) and FUTEX_CLOCK_REALTIME (256)
    uint32_t value = uint32_t(va_next_gp(list));
    auto* timeout = reinterpret_cast<const Timespec*>(va_next_gp(list));
    if (op == 0 || op == 9) {  // FUTEX_WAIT, FUTEX_WAIT_BITSET
      if (*word != value) {
        result = fail(kEAGAIN);
      } else if (check_timespec(timeout)) {
        result = fail(kEINVAL);
      } else {
        Timespec due{};
        if (timeout && op == 0) {  // a duration
          const int64_t now = clock::monotonic_nanos();
          due = {now / 1000000000 + timeout->tv_sec, now % 1000000000 + timeout->tv_nsec};
          timeout = &due;
        }
        const bool realtime = op == 9 && (raw_op & 256);
        auto& futex = *reinterpret_cast<std::atomic<uint32_t>*>(const_cast<uint32_t*>(word));
        result = wait_until(futex, value, timeout, realtime) ? 0 : fail(kETIMEDOUT);
      }
    } else if (op == 1 || op == 10) {  // FUTEX_WAKE, FUTEX_WAKE_BITSET: the count of woken waiters is
                                       // not known; report the request
      if (value == 1) WakeByAddressSingle(const_cast<uint32_t*>(word));
      else WakeByAddressAll(const_cast<uint32_t*>(word));
      result = 0;
    } else {
      result = fail(kENOSYS);
    }
  } else if (number == kSysGettid) {
    result = int64_t(GetCurrentThreadId());
  } else if (number == kSysGetrandom) {
    auto* buf = reinterpret_cast<uint8_t*>(va_next_gp(list));
    size_t n = size_t(va_next_gp(list));
    result = BCryptGenRandom(nullptr, buf, ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 ? int64_t(n) : fail(kEIO);
  } else {
    result = fail(kENOSYS);
  }
  AA_SYSV_VA_END(ap);
  return result;
}

// pthread_once_t is an int, PTHREAD_ONCE_INIT 0: 1 while the routine runs, 2 when done.
int AA_SYSV bi_once(std::atomic<uint32_t>* once, void(AA_SYSV* routine)()) {
  for (;;) {
    uint32_t s = once->load(std::memory_order_acquire);
    if (s == 2) return 0;
    uint32_t zero = 0;
    if (s == 0 && once->compare_exchange_strong(zero, 1, std::memory_order_acquire)) {
      routine();
      once->store(2, std::memory_order_release);
      wake_all(*once);
      return 0;
    }
    if (s == 1) wait_on(*once, 1);
  }
}

// Thread-specific keys: bionic's PTHREAD_KEYS_MAX (128) usable keys; a key is its index with
// bit 31 set (KEY_VALID_FLAG), as bionic's. Values live in a per-thread table.
constexpr uint32_t kKeysMax = 128, kKeyValid = 1u << 31;
std::mutex g_keys_lock;
bool g_key_used[kKeysMax];
void(AA_SYSV* g_key_destructor[kKeysMax])(void*);

void** thread_values() {
  thread_local void* values[kKeysMax] = {};
  return values;
}
bool valid_key(uint32_t key) {
  uint32_t i = key & ~kKeyValid;
  if (!(key & kKeyValid) || i >= kKeysMax) return false;
  std::lock_guard<std::mutex> lock(g_keys_lock);
  return g_key_used[i];
}

int AA_SYSV bi_key_create(uint32_t* key, void(AA_SYSV* destructor)(void*)) {
  std::lock_guard<std::mutex> lock(g_keys_lock);
  for (uint32_t i = 0; i < kKeysMax; ++i) {
    if (!g_key_used[i]) {
      g_key_used[i] = true;
      g_key_destructor[i] = destructor;
      *key = i | kKeyValid;
      return 0;
    }
  }
  return kEAGAIN;
}
int AA_SYSV bi_key_delete(uint32_t key) {
  if (!valid_key(key)) return kEINVAL;
  std::lock_guard<std::mutex> lock(g_keys_lock);
  g_key_used[key & ~kKeyValid] = false;
  return 0;
}
void* AA_SYSV bi_getspecific(uint32_t key) {
  if (!valid_key(key)) return nullptr;
  return thread_values()[key & ~kKeyValid];
}
int AA_SYSV bi_setspecific(uint32_t key, const void* value) {
  if (!valid_key(key)) return kEINVAL;
  thread_values()[key & ~kKeyValid] = const_cast<void*>(value);
  return 0;
}

// The Windows thread id stands for the Linux tid.
int AA_SYSV bi_gettid() { return int(GetCurrentThreadId()); }
int AA_SYSV bi_getpid() { return int(GetCurrentProcessId()); }
int AA_SYSV bi_sched_yield() {
  SwitchToThread();
  return 0;
}

// sem_t (semaphore.h): 16 bytes on LP64, opaque to its users; here its first word is the count,
// waited on as the futex words above. pshared is accepted, the semaphore staying local to the
// process (no memory shared with another one holds it here). Named semaphores do not exist on Android.
constexpr unsigned kSemValueMax = 0x3fffffff;
std::atomic<uint32_t>& sem_count(void* sem) { return *reinterpret_cast<std::atomic<uint32_t>*>(sem); }

int AA_SYSV bi_sem_init(void* sem, int, unsigned value) {
  if (value > kSemValueMax) return fail(kEINVAL);
  std::memset(sem, 0, 16);
  sem_count(sem).store(value);
  return 0;
}
int AA_SYSV bi_sem_destroy(void*) { return 0; }
int AA_SYSV bi_sem_post(void* sem) {
  auto& count = sem_count(sem);
  uint32_t c = count.load();
  do {
    if (c == kSemValueMax) return fail(kEOVERFLOW);
  } while (!count.compare_exchange_weak(c, c + 1));
  wake_one(count);
  return 0;
}
bool try_decrement(void* sem) {
  auto& count = sem_count(sem);
  uint32_t c = count.load();
  while (c > 0) {
    if (count.compare_exchange_weak(c, c - 1)) return true;
  }
  return false;
}
int AA_SYSV bi_sem_trywait(void* sem) { return try_decrement(sem) ? 0 : fail(kEAGAIN); }
int AA_SYSV bi_sem_wait(void* sem) {
  while (!try_decrement(sem)) wait_on(sem_count(sem), 0);
  return 0;
}
int sem_wait_until(void* sem, const Timespec* at, bool realtime) {
  if (try_decrement(sem)) return 0;
  if (int e = at ? check_timespec(at) : kEINVAL) return fail(e);
  do {
    if (!wait_until(sem_count(sem), 0, at, realtime)) return fail(kETIMEDOUT);
  } while (!try_decrement(sem));
  return 0;
}
int AA_SYSV bi_sem_timedwait(void* sem, const Timespec* at) { return sem_wait_until(sem, at, true); }
int AA_SYSV bi_sem_timedwait_monotonic(void* sem, const Timespec* at) { return sem_wait_until(sem, at, false); }
int AA_SYSV bi_sem_clockwait(void* sem, int clock, const Timespec* at) {
  // An unknown clock is the result itself, not errno, as in bionic.
  return clock == kClockRealtime || clock == kClockMonotonic ? sem_wait_until(sem, at, clock == kClockRealtime) : kEINVAL;
}
void* AA_SYSV bi_sem_open(const char*, int, ...) {
  set_errno(kENOSYS);
  return nullptr;  // SEM_FAILED
}
int AA_SYSV bi_sem_close(void*) { return fail(kENOSYS); }
int AA_SYSV bi_sem_unlink(const char*) { return fail(kENOSYS); }
int AA_SYSV bi_sem_getvalue(void* sem, int* value) {
  *value = int(sem_count(sem).load());
  return 0;
}

// __cxa_thread_atexit_impl (bionic's __cxa_thread_atexit_impl.cpp): the destructors of the
// calling thread's thread_local objects (libc++ registers them), run in reverse order by
// __cxa_thread_finalize when the thread ends, before the keys' destructors.
struct ThreadAtExit {
  void(AA_SYSV* fn)(void*);
  void* arg;
};
std::vector<ThreadAtExit>& thread_at_exit() {
  thread_local std::vector<ThreadAtExit> v;
  return v;
}

int AA_SYSV bi_cxa_thread_atexit_impl(void(AA_SYSV* fn)(void*), void* arg, void*) {
  thread_at_exit().push_back({fn, arg});
  return 0;
}

// __cxa_thread_finalize: the last registered first; a destructor may register more.
void run_thread_at_exit() {
  auto& list = thread_at_exit();
  while (!list.empty()) {
    ThreadAtExit e = list.back();
    list.pop_back();
    e.fn(e.arg);
  }
}

// pthread_cleanup_push and _pop: a list on the callers' stacks (__pthread_cleanup_t: the previous one,
// the routine, its argument), run by pthread_exit after the thread_local destructors.
struct Cleanup {
  Cleanup* previous;
  void(AA_SYSV* routine)(void*);
  void* arg;
};
thread_local Cleanup* t_cleanups = nullptr;
void AA_SYSV bi_cleanup_push(Cleanup* c, void(AA_SYSV* routine)(void*), void* arg) {
  *c = {t_cleanups, routine, arg};
  t_cleanups = c;
}
void AA_SYSV bi_cleanup_pop(Cleanup* c, int execute) {
  t_cleanups = c->previous;
  if (execute) c->routine(c->arg);
}

// C11's threads.h (bits/threads_inlines.h; its thrd_ functions: pthread.cpp).
template <auto F, class... A>
int AA_SYSV c11(A... args) {
  return thread_error(F(args...));
}
int AA_SYSV bi_mtx_init(Mutex* m, int type) {  // mtx_plain 1, mtx_recursive 2, mtx_timed 4
  const int64_t attr = type & 2 ? kRecursive : kNormal;
  type &= ~2;
  if (type != 1 && type != 4) return thread_error(kEINVAL);
  return thread_error(bi_mutex_init(m, &attr));
}
void AA_SYSV bi_mtx_destroy(Mutex* m) { bi_mutex_destroy(m); }
int AA_SYSV bi_cnd_init(Cond* c) { return thread_error(bi_cond_init(c, nullptr)); }
void AA_SYSV bi_cnd_destroy(Cond* c) { bi_cond_destroy(c); }
void AA_SYSV bi_tss_delete(uint32_t key) { bi_key_delete(key); }
void AA_SYSV bi_call_once(std::atomic<uint32_t>* once, void(AA_SYSV* routine)()) { bi_once(once, routine); }

}  // namespace

// bionic's pthread_key_clean_all: up to PTHREAD_DESTRUCTOR_ITERATIONS (4) passes over the
// calling thread's non-null values of keys with a destructor, each value cleared before its
// destructor runs.
void run_key_destructors() {
  run_thread_at_exit();  // pthread_exit: __cxa_thread_finalize, the cleanup handlers, then the keys
  while (Cleanup* c = t_cleanups) {
    t_cleanups = c->previous;
    c->routine(c->arg);
  }
  for (int pass = 0; pass < 4; ++pass) {
    bool called = false;
    for (uint32_t i = 0; i < kKeysMax; ++i) {
      void(AA_SYSV * destructor)(void*) = nullptr;
      {
        std::lock_guard<std::mutex> lock(g_keys_lock);
        if (g_key_used[i]) destructor = g_key_destructor[i];
      }
      void* value = thread_values()[i];
      if (!destructor || !value) continue;
      thread_values()[i] = nullptr;
      destructor(value);
      called = true;
    }
    if (!called) return;
  }
}

void add_threads(Table& t) {
  t["sem_init"] = addr(&bi_sem_init);
  t["sem_destroy"] = addr(&bi_sem_destroy);
  t["sem_post"] = addr(&bi_sem_post);
  t["sem_wait"] = addr(&bi_sem_wait);
  t["sem_trywait"] = addr(&bi_sem_trywait);
  t["sem_getvalue"] = addr(&bi_sem_getvalue);
  t["__cxa_thread_atexit_impl"] = addr(&bi_cxa_thread_atexit_impl);
  t["pthread_mutex_init"] = addr(&bi_mutex_init);
  t["pthread_mutex_destroy"] = addr(&bi_mutex_destroy);
  t["pthread_mutex_lock"] = addr(&bi_mutex_lock);
  t["pthread_mutex_trylock"] = addr(&bi_mutex_trylock);
  t["pthread_mutex_unlock"] = addr(&bi_mutex_unlock);
  t["pthread_mutexattr_init"] = addr(&bi_mutexattr_init);
  t["pthread_mutexattr_destroy"] = addr(&bi_mutexattr_destroy);
  t["pthread_mutexattr_settype"] = addr(&bi_mutexattr_settype);
  t["pthread_mutexattr_gettype"] = addr(&bi_mutexattr_gettype);
  t["pthread_mutexattr_setprotocol"] = addr(&bi_mutexattr_setprotocol);
  t["pthread_mutexattr_getprotocol"] = addr(&bi_mutexattr_getprotocol);
  t["pthread_cond_init"] = addr(&bi_cond_init);
  t["pthread_condattr_init"] = addr(&bi_condattr_init);
  t["pthread_condattr_destroy"] = addr(&bi_condattr_destroy);
  t["pthread_condattr_setclock"] = addr(&bi_condattr_setclock);
  t["pthread_condattr_getclock"] = addr(&bi_condattr_getclock);
  t["pthread_condattr_setpshared"] = addr(&bi_condattr_setpshared);
  t["pthread_condattr_getpshared"] = addr(&bi_condattr_getpshared);
  t["pthread_cond_destroy"] = addr(&bi_cond_destroy);
  t["pthread_cond_signal"] = addr(&bi_cond_signal);
  t["pthread_cond_broadcast"] = addr(&bi_cond_broadcast);
  t["pthread_cond_wait"] = addr(&bi_cond_wait);
  t["pthread_once"] = addr(&bi_once);
  t["pthread_key_create"] = addr(&bi_key_create);
  t["pthread_key_delete"] = addr(&bi_key_delete);
  t["pthread_getspecific"] = addr(&bi_getspecific);
  t["pthread_setspecific"] = addr(&bi_setspecific);
  t["gettid"] = addr(&bi_gettid);
  t["getpid"] = addr(&bi_getpid);
  t["sched_yield"] = addr(&bi_sched_yield);
  t["pthread_cond_timedwait"] = addr(&bi_cond_timedwait);
  t["pthread_rwlock_init"] = addr(&bi_rwlock_init);
  t["pthread_rwlock_destroy"] = addr(&bi_rwlock_destroy);
  t["pthread_rwlock_rdlock"] = addr(&bi_rwlock_rdlock);
  t["pthread_rwlock_tryrdlock"] = addr(&bi_rwlock_tryrdlock);
  t["pthread_rwlock_wrlock"] = addr(&bi_rwlock_wrlock);
  t["pthread_rwlock_trywrlock"] = addr(&bi_rwlock_trywrlock);
  t["pthread_rwlock_unlock"] = addr(&bi_rwlock_unlock);
  t["pthread_mutex_timedlock"] = addr(&bi_mutex_timedlock);
  t["pthread_mutex_timedlock_monotonic_np"] = addr(&bi_mutex_timedlock_monotonic);
  t["pthread_mutex_clocklock"] = addr(&bi_mutex_clocklock);
  t["pthread_mutexattr_setpshared"] = addr(&bi_mutexattr_setpshared);
  t["pthread_mutexattr_getpshared"] = addr(&bi_mutexattr_getpshared);
  t["pthread_cond_timedwait_monotonic_np"] = addr(&bi_cond_timedwait_monotonic);
  t["pthread_cond_clockwait"] = addr(&bi_cond_clockwait);
  t["pthread_rwlockattr_init"] = addr(&bi_rwlockattr_init);
  t["pthread_rwlockattr_destroy"] = addr(&bi_rwlockattr_destroy);
  t["pthread_rwlockattr_setpshared"] = addr(&bi_rwlockattr_set<0>);
  t["pthread_rwlockattr_getpshared"] = addr(&bi_rwlockattr_get<0>);
  t["pthread_rwlockattr_setkind_np"] = addr(&bi_rwlockattr_set<1>);
  t["pthread_rwlockattr_getkind_np"] = addr(&bi_rwlockattr_get<1>);
  t["pthread_rwlock_timedrdlock"] = addr(&bi_rwlock_timed<read_until, true>);
  t["pthread_rwlock_timedrdlock_monotonic_np"] = addr(&bi_rwlock_timed<read_until, false>);
  t["pthread_rwlock_clockrdlock"] = addr(&bi_rwlock_clock<read_until>);
  t["pthread_rwlock_timedwrlock"] = addr(&bi_rwlock_timed<write_until, true>);
  t["pthread_rwlock_timedwrlock_monotonic_np"] = addr(&bi_rwlock_timed<write_until, false>);
  t["pthread_rwlock_clockwrlock"] = addr(&bi_rwlock_clock<write_until>);
  t["sem_timedwait"] = addr(&bi_sem_timedwait);
  t["sem_timedwait_monotonic_np"] = addr(&bi_sem_timedwait_monotonic);
  t["sem_clockwait"] = addr(&bi_sem_clockwait);
  t["sem_open"] = addr(&bi_sem_open);
  t["sem_close"] = addr(&bi_sem_close);
  t["sem_unlink"] = addr(&bi_sem_unlink);
  t["__pthread_cleanup_push"] = addr(&bi_cleanup_push);
  t["__pthread_cleanup_pop"] = addr(&bi_cleanup_pop);
  t["mtx_init"] = addr(&bi_mtx_init);
  t["mtx_destroy"] = addr(&bi_mtx_destroy);
  t["mtx_lock"] = addr(&c11<bi_mutex_lock, Mutex*>);
  t["mtx_trylock"] = addr(&c11<bi_mutex_trylock, Mutex*>);
  t["mtx_timedlock"] = addr(&c11<bi_mutex_timedlock, Mutex*, const Timespec*>);
  t["mtx_unlock"] = addr(&c11<bi_mutex_unlock, Mutex*>);
  t["cnd_init"] = addr(&bi_cnd_init);
  t["cnd_destroy"] = addr(&bi_cnd_destroy);
  t["cnd_signal"] = addr(&c11<bi_cond_signal, Cond*>);
  t["cnd_broadcast"] = addr(&c11<bi_cond_broadcast, Cond*>);
  t["cnd_wait"] = addr(&c11<bi_cond_wait, Cond*, Mutex*>);
  t["cnd_timedwait"] = addr(&c11<bi_cond_timedwait, Cond*, Mutex*, const Timespec*>);
  t["tss_create"] = addr(&c11<bi_key_create, uint32_t*, void(AA_SYSV*)(void*)>);
  t["tss_delete"] = addr(&bi_tss_delete);
  t["tss_get"] = addr(&bi_getspecific);
  t["tss_set"] = addr(&c11<bi_setspecific, uint32_t, const void*>);
  t["call_once"] = addr(&bi_call_once);
  t["syscall"] = addr(&bi_syscall);
  // ELF TLS of the general-dynamic model (bionic's libc exports it): runtime/elf/elf_tls.h.
  t["__tls_get_addr"] = addr(&elf::tls_get_addr);
}

}  // namespace aa::bionic
