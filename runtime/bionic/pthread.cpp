// Threads of the .so (pthread.h): pthread_create runs the start routine on a Windows thread with
// bionic's thread area (elf::attach_thread: %fs slots, stack guard); pthread_t is a pointer to
// the thread's record, as bionic's pthread_internal_t*, made on first use for a thread the shims
// did not create (the runtime's threads). Joinable and detached threads, pthread_exit, the
// thread-specific data destructors at exit, the attributes bionic keeps (pthread_attr_t of
// LP64), pthread_getattr_np, thread names. Not here: signals (pthread_kill only checks that the
// thread exists), scheduling parameters (kept, without effect), a caller-supplied stack
// (pthread_attr_setstack: only its size is used).
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

#include "bionic/internal.h"
#include "bionic/waits.h"
#include "elf/elf_tls.h"

namespace aa::bionic {

namespace {

constexpr int kESRCH = 3, kERANGE_ = 34;
constexpr uint32_t kAttrDetached = 1, kAttrInherit = 4, kAttrExplicit = 8;
constexpr size_t kDefaultStack = 1024 * 1024 - 2 * 4096;  // bionic: 1 MiB less its guard and thread area
constexpr size_t kGuard = 4096;

// bionic's pthread_attr_t on LP64.
struct Attr {
  uint32_t flags;
  void* stack_base;
  size_t stack_size;
  size_t guard_size;
  int32_t sched_policy;
  int32_t sched_priority;
  char reserved[16];
};
static_assert(sizeof(Attr) == 56);

using StartFn = void*(AA_SYSV*)(void*);

struct Thread {
  HANDLE handle = nullptr;  // ours, for joining (nullptr: a thread not created here)
  DWORD tid = 0;
  StartFn start = nullptr;
  void* arg = nullptr;
  void* result = nullptr;
  Attr attr{};
  std::atomic<int> state{0};  // 0 joinable, 1 detached, 2 joined (or being joined)
  bool foreign = false;
  uint64_t signal_mask = 0;  // its creator's
};

std::mutex g_threads_lock;
thread_local Thread* t_self = nullptr;

Thread* self() {
  if (!t_self) {
    // A thread the shims did not create: its record lives as long as the thread.
    thread_local Thread record;
    record.tid = GetCurrentThreadId();
    record.foreign = true;
    record.attr.stack_size = kDefaultStack;
    record.attr.guard_size = kGuard;
    t_self = &record;
  }
  return t_self;
}

// The end of a thread of ours: destructors, then the record freed if detached.
void finish(Thread* t, void* result) {
  t->result = result;
  run_key_destructors();
  set_signal_mask(~uint64_t(0));  // nothing of the thread is there for a handler any more, as in bionic
  int expected = 1;
  if (t->state.load() == 1 && t->state.compare_exchange_strong(expected, 1)) {
    CloseHandle(t->handle);
    delete t;
  }
}

DWORD WINAPI thread_main(void* p) {
  auto* t = static_cast<Thread*>(p);
  t_self = t;
  set_signal_mask(t->signal_mask);
  elf::commit_stack(SIZE_MAX);
  elf::attach_thread();
  void* result = t->start(t->arg);
  finish(t, result);
  return 0;
}

int AA_SYSV bi_attr_init(Attr* a) {
  *a = Attr{};
  a->stack_size = kDefaultStack;
  a->guard_size = kGuard;
  return 0;
}
int AA_SYSV bi_attr_destroy(Attr* a) {
  std::memset(a, 0x42, sizeof(*a));  // as bionic
  return 0;
}
int AA_SYSV bi_attr_setdetachstate(Attr* a, int state) {
  if (state == 1) a->flags |= kAttrDetached;        // PTHREAD_CREATE_DETACHED
  else if (state == 0) a->flags &= ~kAttrDetached;  // PTHREAD_CREATE_JOINABLE
  else return kEINVAL;
  return 0;
}
int AA_SYSV bi_attr_getdetachstate(const Attr* a, int* state) {
  *state = (a->flags & kAttrDetached) ? 1 : 0;
  return 0;
}
int AA_SYSV bi_attr_setstacksize(Attr* a, size_t size) {
  if (size < 16384) return kEINVAL;  // PTHREAD_STACK_MIN (LP64)
  a->stack_size = size;
  return 0;
}
int AA_SYSV bi_attr_getstacksize(const Attr* a, size_t* size) {
  *size = a->stack_size;
  return 0;
}
int AA_SYSV bi_attr_setstack(Attr* a, void* base, size_t size) {
  if ((size & 15) || size < 16384 || (reinterpret_cast<uintptr_t>(base) & 15)) return kEINVAL;
  a->stack_base = base;
  a->stack_size = size;
  return 0;
}
int AA_SYSV bi_attr_getstack(const Attr* a, void** base, size_t* size) {
  *base = a->stack_base;
  *size = a->stack_size;
  return 0;
}
int AA_SYSV bi_attr_setguardsize(Attr* a, size_t size) {
  a->guard_size = size;
  return 0;
}
int AA_SYSV bi_attr_getguardsize(const Attr* a, size_t* size) {
  *size = a->guard_size;
  return 0;
}
int AA_SYSV bi_attr_setschedpolicy(Attr* a, int policy) {
  a->sched_policy = policy;
  return 0;
}
int AA_SYSV bi_attr_getschedpolicy(const Attr* a, int* policy) {
  *policy = a->sched_policy;
  return 0;
}
int AA_SYSV bi_attr_setschedparam(Attr* a, const int* param) {
  a->sched_priority = *param;
  return 0;
}
int AA_SYSV bi_attr_getschedparam(const Attr* a, int* param) {
  *param = a->sched_priority;
  return 0;
}
int AA_SYSV bi_attr_setinheritsched(Attr* a, int inherit) {  // PTHREAD_EXPLICIT_SCHED 0, INHERIT_SCHED 1
  if (inherit != 0 && inherit != 1) return kEINVAL;
  a->flags = (a->flags & ~(kAttrInherit | kAttrExplicit)) | (inherit ? kAttrInherit : kAttrExplicit);
  return 0;
}
int AA_SYSV bi_attr_getinheritsched(const Attr* a, int* inherit) {
  if (a->flags & (kAttrInherit | kAttrExplicit)) *inherit = (a->flags & kAttrInherit) != 0;
  else *inherit = a->sched_policy == 0;  // as before the attribute existed
  return 0;
}
int AA_SYSV bi_attr_setscope(Attr*, int scope) { return scope == 0 ? 0 : scope == 1 ? 95 /* EOPNOTSUPP */ : kEINVAL; }
int AA_SYSV bi_attr_getscope(const Attr*, int* scope) {
  *scope = 0;  // PTHREAD_SCOPE_SYSTEM
  return 0;
}

int AA_SYSV bi_create(Thread** out, const Attr* attr, StartFn start, void* arg) {
  auto* t = new Thread();
  if (attr) t->attr = *attr;
  else bi_attr_init(&t->attr);
  t->start = start;
  t->arg = arg;
  t->signal_mask = signal_mask();
  if (t->attr.flags & kAttrDetached) t->state = 1;
  // The handle is kept open until the thread is joined, or until it ends if detached. The host's functions take more
  // stack than those of Linux.
  constexpr size_t kHostRoom = 256 << 10;
  t->handle = CreateThread(nullptr, t->attr.stack_size + t->attr.guard_size + kHostRoom, thread_main, t,
                           STACK_SIZE_PARAM_IS_A_RESERVATION | CREATE_SUSPENDED, &t->tid);
  if (!t->handle) {
    delete t;
    return kEAGAIN;
  }
  *out = t;
  ResumeThread(t->handle);
  return 0;
}

Thread* AA_SYSV bi_self() { return self(); }
int AA_SYSV bi_equal(Thread* a, Thread* b) { return a == b; }

// The signals sent to the calling thread meanwhile are handled during the wait (an alertable one: signals.cpp).
void wait_for_end(HANDLE thread) {
  while (WaitForSingleObjectEx(thread, INFINITE, TRUE) == WAIT_IO_COMPLETION) {
  }
}

int AA_SYSV bi_join(Thread* t, void** result) {
  if (t == self()) return kEDEADLK;
  if (!t) return kESRCH;
  int expected = 0;
  if (!t->state.compare_exchange_strong(expected, 2)) return kEINVAL;  // detached, or joined already
  if (t->foreign) {
    HANDLE h = OpenThread(SYNCHRONIZE, FALSE, t->tid);
    if (!h) return kESRCH;
    wait_for_end(h);
    CloseHandle(h);
    if (result) *result = nullptr;
    return 0;
  }
  wait_for_end(t->handle);
  if (result) *result = t->result;
  CloseHandle(t->handle);
  delete t;
  return 0;
}

int AA_SYSV bi_detach(Thread* t) {
  if (!t) return kESRCH;
  int expected = 0;
  if (!t->state.compare_exchange_strong(expected, 1)) return kEINVAL;
  if (t->foreign) return 0;
  // Already ended: its record is ours to free.
  if (WaitForSingleObject(t->handle, 0) == WAIT_OBJECT_0) {
    CloseHandle(t->handle);
    delete t;
  }
  return 0;
}

// pthread_exit: the destructors run, then the thread ends where it is (bionic does not unwind
// C++ frames either). On a thread the shims did not create, only the destructors run before it
// ends.
[[noreturn]] void AA_SYSV bi_exit(void* value) {
  Thread* t = self();
  if (t->foreign) {
    run_key_destructors();
  } else {
    finish(t, value);
  }
  ExitThread(0);
}

// pthread_getattr_np: the thread's attributes, with its stack as Windows reserved it (base: the
// lowest address, as bionic reports it).
int AA_SYSV bi_getattr_np(Thread* t, Attr* out) {
  *out = t->attr;
  if (t->state == 1) out->flags |= kAttrDetached;
  if (t == self()) {
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    out->stack_base = reinterpret_cast<void*>(low);
    out->stack_size = size_t(high - low);
  }
  return 0;
}

int AA_SYSV bi_setname_np(Thread* t, const char* name) {
  size_t n = std::strlen(name);
  if (n > 15) return kERANGE_;  // 16 bytes with the NUL, as the kernel's comm
  HANDLE h = t == self() ? GetCurrentThread() : (t->handle ? t->handle : OpenThread(THREAD_SET_LIMITED_INFORMATION, FALSE, t->tid));
  if (!h) return kESRCH;
  std::wstring w(name, name + n);
  SetThreadDescription(h, w.c_str());
  if (h != GetCurrentThread() && h != t->handle) CloseHandle(h);
  return 0;
}
int AA_SYSV bi_getname_np(Thread* t, char* buf, size_t size) {
  HANDLE h = t == self() ? GetCurrentThread() : t->handle;
  std::string name;
  PWSTR w = nullptr;
  if (h && SUCCEEDED(GetThreadDescription(h, &w)) && w) {
    for (PWSTR p = w; *p; ++p) name.push_back(char(*p < 0x80 ? *p : '?'));
    LocalFree(w);
  }
  if (name.size() >= size) return kERANGE_;
  std::memcpy(buf, name.c_str(), name.size() + 1);
  return 0;
}

int AA_SYSV bi_kill(Thread* t, int sig) {
  if (!t) return kESRCH;
  return signal_thread(t->tid, sig);  // signals.cpp
}
int AA_SYSV bi_sigqueue(Thread* t, int sig, uint64_t value) {
  if (!t) return kESRCH;
  return signal_thread(t->tid, sig, value);
}
int AA_SYSV bi_gettid_np(Thread* t) { return int(t->tid); }

// The clock of a thread's processor time, as the kernel numbers it: the thread's id negated above
// three bits, 6 in them (time.cpp reads it).
int AA_SYSV bi_getcpuclockid(Thread* t, int* clock) {
  if (!t) return kESRCH;
  *clock = int((~t->tid << 3) | 6);
  return 0;
}

// C11's thrd_t is pthread_t; a thread's int result travels in pthread_join's pointer.
struct C11Start {
  int(AA_SYSV* run)(void*);
  void* arg;
};
void* AA_SYSV c11_main(void* p) {
  const C11Start start = *static_cast<C11Start*>(p);
  delete static_cast<C11Start*>(p);
  return reinterpret_cast<void*>(uintptr_t(start.run(start.arg)));
}
int AA_SYSV bi_thrd_create(Thread** out, int(AA_SYSV* run)(void*), void* arg) {
  auto* start = new C11Start{run, arg};
  const int e = bi_create(out, nullptr, c11_main, start);
  if (e) delete start;
  return thread_error(e);
}
int AA_SYSV bi_thrd_join(Thread* t, int* result) {
  void* value = nullptr;
  if (bi_join(t, &value)) return thread_error(kEINVAL);
  if (result) *result = int(reinterpret_cast<intptr_t>(value));
  return 0;
}
int AA_SYSV bi_thrd_detach(Thread* t) { return thread_error(bi_detach(t)); }
[[noreturn]] void AA_SYSV bi_thrd_exit(int result) { bi_exit(reinterpret_cast<void*>(uintptr_t(result))); }
void AA_SYSV bi_thrd_yield() { SwitchToThread(); }

}  // namespace

int start_detached_thread(const void* attributes, StartFn start, void* arg) {
  Attr attr;
  if (attributes) attr = *static_cast<const Attr*>(attributes);
  else bi_attr_init(&attr);
  attr.flags |= kAttrDetached;
  Thread* t;
  return bi_create(&t, &attr, start, arg);
}

void add_pthread(Table& t) {
  t["pthread_create"] = addr(&bi_create);
  t["pthread_self"] = addr(&bi_self);
  t["pthread_equal"] = addr(&bi_equal);
  t["pthread_join"] = addr(&bi_join);
  t["pthread_detach"] = addr(&bi_detach);
  t["pthread_exit"] = addr(&bi_exit);
  t["pthread_getattr_np"] = addr(&bi_getattr_np);
  t["pthread_setname_np"] = addr(&bi_setname_np);
  t["pthread_getname_np"] = addr(&bi_getname_np);
  t["pthread_kill"] = addr(&bi_kill);
  t["pthread_sigqueue"] = addr(&bi_sigqueue);
  t["pthread_gettid_np"] = addr(&bi_gettid_np);
  t["pthread_getcpuclockid"] = addr(&bi_getcpuclockid);
  t["thrd_create"] = addr(&bi_thrd_create);
  t["thrd_join"] = addr(&bi_thrd_join);
  t["thrd_detach"] = addr(&bi_thrd_detach);
  t["thrd_exit"] = addr(&bi_thrd_exit);
  t["thrd_yield"] = addr(&bi_thrd_yield);
  t["thrd_current"] = addr(&bi_self);
  t["thrd_equal"] = addr(&bi_equal);
  t["pthread_attr_setinheritsched"] = addr(&bi_attr_setinheritsched);
  t["pthread_attr_getinheritsched"] = addr(&bi_attr_getinheritsched);
  t["pthread_attr_init"] = addr(&bi_attr_init);
  t["pthread_attr_destroy"] = addr(&bi_attr_destroy);
  t["pthread_attr_setdetachstate"] = addr(&bi_attr_setdetachstate);
  t["pthread_attr_getdetachstate"] = addr(&bi_attr_getdetachstate);
  t["pthread_attr_setstacksize"] = addr(&bi_attr_setstacksize);
  t["pthread_attr_getstacksize"] = addr(&bi_attr_getstacksize);
  t["pthread_attr_setstack"] = addr(&bi_attr_setstack);
  t["pthread_attr_getstack"] = addr(&bi_attr_getstack);
  t["pthread_attr_setguardsize"] = addr(&bi_attr_setguardsize);
  t["pthread_attr_getguardsize"] = addr(&bi_attr_getguardsize);
  t["pthread_attr_setschedpolicy"] = addr(&bi_attr_setschedpolicy);
  t["pthread_attr_getschedpolicy"] = addr(&bi_attr_getschedpolicy);
  t["pthread_attr_setschedparam"] = addr(&bi_attr_setschedparam);
  t["pthread_attr_getschedparam"] = addr(&bi_attr_getschedparam);
  t["pthread_attr_setscope"] = addr(&bi_attr_setscope);
  t["pthread_attr_getscope"] = addr(&bi_attr_getscope);
}

}  // namespace aa::bionic
