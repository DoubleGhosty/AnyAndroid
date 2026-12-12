// pthread.h for code that runs on threads it did not create: mutexes, condition variables,
// pthread_once, thread-specific keys, identities. The .so's structures are filled in place with
// bionic's sizes and initializers (pthread.h at android-17.0.0_r1: pthread_mutex_t is 40 bytes,
// PTHREAD_MUTEX_INITIALIZER and its recursive and error-checking variants put the type in bits
// 14-15 of the first word), so statically initialized objects work without a call.
// The waits are WaitOnAddress/WakeByAddress on those words.
// Not here yet: pthread_create and pthread_join (G4-J6 runs native code on the runtime's
// threads), key destructors at thread exit, timed waits, process-shared objects, rwlocks.

#include <windows.h>

#include <atomic>
#include <mutex>

#include "bionic/internal.h"
#include "elf/elf_tls.h"

namespace aa::bionic {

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

void wait_on(std::atomic<uint32_t>& word, uint32_t value) {
  WaitOnAddress(reinterpret_cast<volatile void*>(&word), &value, sizeof(value), INFINITE);
}
void wake_one(std::atomic<uint32_t>& word) { WakeByAddressSingle(reinterpret_cast<void*>(&word)); }
void wake_all(std::atomic<uint32_t>& word) { WakeByAddressAll(reinterpret_cast<void*>(&word)); }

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

void take(Mutex* m) {
  if (try_take(m)) return;
  uint32_t type_bits = m->state.load(std::memory_order_relaxed) & kTypeMask;
  for (;;) {
    uint32_t s = m->state.exchange(type_bits | 2, std::memory_order_acquire);
    if ((s & kLockMask) == 0) return;  // was free: ours, marked contended
    wait_on(m->state, type_bits | 2);
  }
}

void give(Mutex* m) {
  uint32_t type_bits = m->state.load(std::memory_order_relaxed) & kTypeMask;
  uint32_t s = m->state.exchange(type_bits, std::memory_order_release);
  if ((s & kLockMask) == 2) wake_one(m->state);
}

int AA_SYSV bi_mutex_lock(Mutex* m) {
  uint32_t self = GetCurrentThreadId();
  int type = type_of(m);
  if (type != kNormal && m->owner.load(std::memory_order_relaxed) == self) {
    if (type == kErrorCheck) return kEDEADLK;
    ++m->count;
    return 0;
  }
  take(m);  // a normal mutex locked again by its owner waits forever, as in bionic
  m->owner.store(self, std::memory_order_relaxed);
  return 0;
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
int AA_SYSV bi_mutexattr_gettype(const int64_t* attr, int* type) {
  *type = int(*attr & 0xf);
  return 0;
}

// pthread_cond_t: 48 bytes on LP64; PTHREAD_COND_INITIALIZER is all zeros. A sequence number
// that every signal changes: a waiter sleeps until it differs from the value it saw before
// releasing the mutex, so a signal between the unlock and the wait is not lost.
struct Cond {
  std::atomic<uint32_t> sequence;
  uint32_t reserved[11];
};
static_assert(sizeof(Cond) == 48);

int AA_SYSV bi_cond_init(Cond* c, const void*) {
  c->sequence.store(0);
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
int AA_SYSV bi_cond_wait(Cond* c, Mutex* m) {
  uint32_t seen = c->sequence.load(std::memory_order_acquire);
  uint32_t depth = m->count;  // a recursive mutex is released and retaken as a whole
  m->count = 0;
  int r = bi_mutex_unlock(m);
  if (r) {
    m->count = depth;
    return r;
  }
  wait_on(c->sequence, seen);  // returns at once if a signal came after `seen`
  bi_mutex_lock(m);
  m->count = depth;
  return 0;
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

// pthread_t is a long; the Windows thread id stands for it (and for the Linux tid).
int64_t AA_SYSV bi_pthread_self() { return int64_t(GetCurrentThreadId()); }
int AA_SYSV bi_pthread_equal(int64_t a, int64_t b) { return a == b; }
int AA_SYSV bi_gettid() { return int(GetCurrentThreadId()); }
int AA_SYSV bi_getpid() { return int(GetCurrentProcessId()); }
int AA_SYSV bi_sched_yield() {
  SwitchToThread();
  return 0;
}

}  // namespace

void add_threads(Table& t) {
  t["pthread_mutex_init"] = addr(&bi_mutex_init);
  t["pthread_mutex_destroy"] = addr(&bi_mutex_destroy);
  t["pthread_mutex_lock"] = addr(&bi_mutex_lock);
  t["pthread_mutex_trylock"] = addr(&bi_mutex_trylock);
  t["pthread_mutex_unlock"] = addr(&bi_mutex_unlock);
  t["pthread_mutexattr_init"] = addr(&bi_mutexattr_init);
  t["pthread_mutexattr_destroy"] = addr(&bi_mutexattr_destroy);
  t["pthread_mutexattr_settype"] = addr(&bi_mutexattr_settype);
  t["pthread_mutexattr_gettype"] = addr(&bi_mutexattr_gettype);
  t["pthread_cond_init"] = addr(&bi_cond_init);
  t["pthread_cond_destroy"] = addr(&bi_cond_destroy);
  t["pthread_cond_signal"] = addr(&bi_cond_signal);
  t["pthread_cond_broadcast"] = addr(&bi_cond_broadcast);
  t["pthread_cond_wait"] = addr(&bi_cond_wait);
  t["pthread_once"] = addr(&bi_once);
  t["pthread_key_create"] = addr(&bi_key_create);
  t["pthread_key_delete"] = addr(&bi_key_delete);
  t["pthread_getspecific"] = addr(&bi_getspecific);
  t["pthread_setspecific"] = addr(&bi_setspecific);
  t["pthread_self"] = addr(&bi_pthread_self);
  t["pthread_equal"] = addr(&bi_pthread_equal);
  t["gettid"] = addr(&bi_gettid);
  t["getpid"] = addr(&bi_getpid);
  t["sched_yield"] = addr(&bi_sched_yield);
  // ELF TLS of the general-dynamic model (bionic's libc exports it): runtime/elf/elf_tls.h.
  t["__tls_get_addr"] = addr(&elf::tls_get_addr);
}

}  // namespace aa::bionic
