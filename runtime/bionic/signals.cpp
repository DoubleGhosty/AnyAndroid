// Signals as Linux delivers them to a process of bionic (asm-generic numbers, x86_64 layouts):
// the disposition of each signal (sigaction: SA_SIGINFO, SA_RESETHAND, SA_NODEFER, the
// handler's mask), each thread's mask and pending signals, and delivery:
//  - to the calling thread at once (raise, a kill or pthread_kill of itself), before the call
//    returns, as Linux delivers on the way back to user space;
//  - to another thread asynchronously, by a special user APC (QueueUserAPC2): Windows interrupts
//    that thread wherever it runs and the handler runs there, as a signal would (a plain APC,
//    run at its next alertable wait, where special ones do not exist). Windows does not end a wait
//    on an address for an APC, so those of the locks, semaphores and futexes go through sleep_on,
//    which the sender ends (end_sleep); the waits of Winsock and pthread_join's are alertable;
//  - blocked, a signal stays pending until the thread unblocks it (sigprocmask), or sigwait
//    takes it;
//  - a signal directed at the process goes to the calling thread if it does not block it, else
//    to another thread of the shims that does not, else stays pending for the process.
// Default actions: the terminating signals end the process (exit status 128 + signal, the
// message bionic's debuggerd would log); SIGCHLD, SIGURG, SIGWINCH and SIGCONT are ignored, and
// so are the stop signals (no job control here).
// Faults of the libraries' x86_64 code (an exception of the processor at an instruction of a
// loaded library) are signals too, when the library set a handler: SIGSEGV (access violation,
// SEGV_MAPERR or SEGV_ACCERR, si_addr), SIGBUS (page error), SIGFPE (integer division by zero or
// overflow, floating-point exceptions), SIGILL (illegal or privileged instruction), SIGTRAP
// (int3). The handler runs on the faulting thread with a Linux x86_64 ucontext_t made from the
// Windows context (gregs, the signal mask); the registers it leaves there are resumed, or it
// leaves by siglongjmp. Without a handler, or with the signal blocked, the fault ends the process, with
// the lines debuggerd logs (die_of_fault). The faults of AArch64 code come from its translator
// (deliver_fault), which also runs the handlers that are such code (GuestSignals): on the guest's stack or
// sigaltstack's, with an arm64 ucontext_t, a signal of another thread waiting for a stop between two blocks.
// setjmp and longjmp of that code: setjmp.S, the signal mask through aa_bionic_save_mask.
// Not done: faults in the shims' own code (Linux would deliver those too), signals from other
// processes, x86_64 handlers on sigaltstack's stack (a stack overflow stays fatal).
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "common/log.h"
#include "elf/elf_tls.h"
#include "bionic/waits.h"
#include "internal.h"

namespace aa::bionic {

namespace {

// bionic x86_64: sigset_t is an unsigned long, one bit per signal 1 to 64 (bit sig - 1).
using SigSet = uint64_t;
constexpr int kNsig = 64;
constexpr int kSigKill = 9, kSigStop = 19, kSigAbrt = 6;
constexpr SigSet bit(int sig) { return SigSet(1) << (sig - 1); }
constexpr SigSet kUnblockable = bit(kSigKill) | bit(kSigStop);

// struct sigaction of bionic LP64: int sa_flags, the handler, sa_mask, sa_restorer (32 bytes).
struct LinuxSigaction {
  int32_t sa_flags;
  int32_t padding;
  uint64_t handler;
  SigSet sa_mask;
  uint64_t sa_restorer;
};
static_assert(sizeof(LinuxSigaction) == 32);
constexpr int32_t kSaSiginfo = 0x4, kSaOnstack = 0x08000000, kSaRestart = 0x10000000, kSaNodefer = 0x40000000,
                  kSaResethand = 0x80000000;
constexpr uint64_t kSigDfl = 0, kSigIgn = 1;

// siginfo_t (128 bytes): signo, errno, code, then for a signal of a process its pid, uid and
// value (sigqueue), for one of a timer its id, overrun and value.
struct LinuxSiginfo {
  int32_t si_signo, si_errno, si_code, pad;
  int32_t si_pid;
  uint32_t si_uid;
  uint64_t si_value;
  uint8_t rest[96];
};
static_assert(sizeof(LinuxSiginfo) == 128);
constexpr int32_t kSiUser = 0, kSiKernel = 0x80, kSiQueue = -1, kSiTkill = -6;

// Linux x86_64 ucontext_t (bionic's sys/ucontext.h): uc_flags, uc_link, uc_stack, the
// mcontext (23 general registers, the FPU state pointer, reserved words), the signal mask, then
// the FPU state (fxsave format) the pointer points to.
enum Greg : int {
  kR8, kR9, kR10, kR11, kR12, kR13, kR14, kR15, kRdi, kRsi, kRbp, kRbx, kRdx, kRax, kRcx, kRsp, kRip,
  kEfl, kCsgsfs, kErr, kTrapno, kOldmask, kCr2, kNgreg
};
struct LinuxUcontext {
  uint64_t uc_flags, uc_link;
  uint64_t ss_sp;
  int32_t ss_flags, ss_pad;
  uint64_t ss_size;
  int64_t gregs[kNgreg];
  uint64_t fpregs;
  uint64_t reserved1[8];
  SigSet uc_sigmask;
  alignas(16) uint8_t fpregs_mem[512];
};
static_assert(offsetof(LinuxUcontext, gregs) == 40 && offsetof(LinuxUcontext, uc_sigmask) == 296);

struct AlternateStack {  // stack_t
  uint64_t sp;
  int32_t flags, padding;
  uint64_t size;
};
static_assert(sizeof(AlternateStack) == 24);

// A signal sent and not yet taken: its code and value, and the timer it comes from, if any.
struct Pending {
  int32_t code = kSiUser;
  uint64_t value = 0;
  std::shared_ptr<TimerEvent> timer;
  int32_t id = int32_t(GetCurrentProcessId());  // si_pid, si_timerid
  uint32_t detail = 0;                          // si_uid, si_overrun
};
// Lowest signal first, then the oldest. A signal below SIGRTMIN is there once (the first sent stays,
// __send_signal_locked), but for the timers, which each have their own; the real-time ones queue.
using Queue = std::multimap<int, Pending>;
void add_pending(Queue& queue, int sig, Pending p) {
  if (sig < 32 && !p.timer && queue.contains(sig)) return;
  queue.emplace(sig, std::move(p));
}

// A thread's signals: its mask, those pending for it, and a wait for sigwait and sigsuspend.
struct ThreadSignals {
  DWORD tid = 0;
  std::atomic<SigSet> mask{0};
  std::mutex lock;
  std::condition_variable changed;
  Queue pending;
  uint64_t handled = 0;           // how many handlers ran (the thread's own count)
  uint64_t not_restarting = 0;    // those of them without SA_RESTART
  std::atomic<void*> sleeping_on{nullptr};  // the word sleep_on waits on, if it does
  std::atomic<bool> called{false};          // a signal came for it meanwhile (end_sleep)
  AlternateStack alternate{0, 2, 0, 0};  // sigaltstack: SS_DISABLE until one is given
};

// A lock of this file. A signal from another thread interrupts wherever the thread is (interrupt):
// while it holds one of them, delivery waits for the last to be released.
thread_local int t_held = 0;
thread_local bool t_missed = false;
void deliver_missed();
class Hold {
 public:
  explicit Hold(std::mutex& m) : lock_(m, std::defer_lock) {
    ++t_held;
    lock_.lock();
  }
  ~Hold() {
    lock_.unlock();
    if (--t_held == 0 && t_missed) deliver_missed();
  }
  Hold(const Hold&) = delete;
  Hold& operator=(const Hold&) = delete;
  std::unique_lock<std::mutex>& lock() { return lock_; }

 private:
  std::unique_lock<std::mutex> lock_;
};

std::mutex g_lock;  // the actions, the threads, the process's pending signals
LinuxSigaction g_actions[kNsig + 1] = {};
std::map<DWORD, std::shared_ptr<ThreadSignals>>& threads() {
  static auto* m = new std::map<DWORD, std::shared_ptr<ThreadSignals>>;  // never destroyed
  return *m;
}
Queue& process_pending() {
  static auto* m = new Queue;
  return *m;
}

// The descriptors of signalfd: told when what is pending may have changed, without the locks here.
std::atomic<int> g_watcher_count{0};
std::vector<std::weak_ptr<SignalWatcher>>& watchers() {
  static auto* v = new std::vector<std::weak_ptr<SignalWatcher>>;
  return *v;
}
void pending_changed();

// The record of thread `tid` of this process, made when first needed (under g_lock): by the
// thread itself, or by another one that signals it; null for a thread that is not ours.
std::shared_ptr<ThreadSignals> record_of(DWORD tid) {
  auto& slot = threads()[tid];
  if (!slot) {
    HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
    bool ours = h && GetProcessIdOfThread(h) == GetCurrentProcessId();
    if (h) CloseHandle(h);
    if (!ours) {
      threads().erase(tid);
      return nullptr;
    }
    slot = std::make_shared<ThreadSignals>();
    slot->tid = tid;
  }
  return slot;
}

// The calling thread's record, known to the others until the thread ends.
struct ThreadEntry {
  std::shared_ptr<ThreadSignals> s;
  ThreadEntry() {
    ++t_held;
    {
      std::lock_guard<std::mutex> guard(g_lock);
      s = record_of(GetCurrentThreadId());
    }
    --t_held;
  }
  ~ThreadEntry() {
    ++t_held;  // for good: the thread takes no signal any more
    std::lock_guard<std::mutex> guard(g_lock);
    threads().erase(s->tid);
  }
};
ThreadSignals& self() {
  thread_local ThreadEntry entry;
  return *entry.s;
}

const char* name_of(int sig) {
  static const char* const kNames[] = {"?",       "SIGHUP",  "SIGINT",    "SIGQUIT", "SIGILL",  "SIGTRAP",
                                       "SIGABRT", "SIGBUS",  "SIGFPE",    "SIGKILL", "SIGUSR1", "SIGSEGV",
                                       "SIGUSR2", "SIGPIPE", "SIGALRM",   "SIGTERM", "SIGSTKFLT", "SIGCHLD",
                                       "SIGCONT", "SIGSTOP", "SIGTSTP",   "SIGTTIN", "SIGTTOU", "SIGURG",
                                       "SIGXCPU", "SIGXFSZ", "SIGVTALRM", "SIGPROF", "SIGWINCH", "SIGIO",
                                       "SIGPWR",  "SIGSYS"};
  return sig >= 1 && sig <= 31 ? kNames[sig] : "SIGRT";
}

// The default action of a signal: ignored (SIGCHLD, SIGCONT, SIGURG, SIGWINCH; the stop signals,
// without job control here) or the end of the process.
bool ignored_by_default(int sig) {
  return sig == 17 || sig == 18 || sig == 23 || sig == 28 || (sig >= 19 && sig <= 22);
}
[[noreturn]] void terminate_by(int sig, int code) {
  aa::log::print_error("F/libc: Fatal signal %d (%s), code %d in tid %lu\n", sig, name_of(sig), code,
                       GetCurrentThreadId());
  TerminateProcess(GetCurrentProcess(), kKilledBySignal | UINT(sig));
  for (;;) {
  }
}

// A signal of `wanted` taken from `queue`, with what its siginfo says; 0 when there is none. That of a
// timer may then be sent again: the expirations missed meanwhile are its overrun (posixtimer_rearm).
int take(Queue& queue, SigSet wanted, Pending& p) {
  for (auto it = queue.begin(); it != queue.end(); ++it) {
    if (!(wanted & bit(it->first))) continue;
    const int sig = it->first;
    p = std::move(it->second);
    queue.erase(it);
    if (p.timer) {
      p.timer->queued = false;
      p.detail = uint32_t(p.timer->overrun.exchange(0));
      p.timer->last_overrun = int(p.detail);
      p.id = p.timer->id;
    } else if (p.code != kSiKernel) {
      p.detail = uint32_t(process().uid);
    } else {
      p.id = 0;
    }
    return sig;
  }
  return 0;
}
int take(ThreadSignals& t, SigSet wanted, Pending& p) {
  int sig;
  {
    Hold guard(t.lock);
    sig = take(t.pending, wanted, p);
  }
  if (!sig) {
    Hold guard(g_lock);
    sig = take(process_pending(), wanted, p);
  }
  if (sig) pending_changed();
  return sig;
}
LinuxSiginfo info_of(int sig, const Pending& p) {
  LinuxSiginfo info{};
  info.si_signo = sig;
  info.si_code = p.code;
  info.si_pid = p.id;
  info.si_uid = p.detail;
  info.si_value = p.value;
  return info;
}

GuestSignals g_guest;  // the translator of AArch64 code, if any

// Runs the handler of `action` on the calling thread, with its mask and the signal itself blocked (SA_NODEFER: not
// the signal). What it leaves in the ucontext_t holds afterwards, the mask first (rt_sigreturn). A handler that is
// AArch64 code runs in the translator, which makes its own context, on sigaltstack's stack when SA_ONSTACK asks.
void run_handler(ThreadSignals& t, const LinuxSigaction& action, int sig, LinuxSiginfo& info, LinuxUcontext& u,
                 const Fault* fault = nullptr) {
  ++t.handled;
  if (!(action.sa_flags & kSaRestart)) ++t.not_restarting;
  const SigSet saved = t.mask.load();
  t.mask.store((saved | action.sa_mask | ((action.sa_flags & kSaNodefer) ? 0 : bit(sig))) & ~kUnblockable);
  HandlerRun run;
  run.handler = action.handler;
  run.sig = sig;
  run.info = &info;
  run.mask = saved;
  run.fault = fault;
  run.stack = t.alternate.sp;
  run.stack_size = t.alternate.size;
  run.on_stack = (action.sa_flags & kSaOnstack) != 0;
  if (!g_guest.handle || !g_guest.handle(run)) {
    u.uc_sigmask = saved;
    if (action.sa_flags & kSaSiginfo) {
      reinterpret_cast<void(AA_SYSV*)(int, LinuxSiginfo*, void*)>(action.handler)(sig, &info, &u);
    } else {
      reinterpret_cast<void(AA_SYSV*)(int)>(action.handler)(sig);
    }
    run.mask = u.uc_sigmask;
  }
  t.mask.store(run.mask & ~kUnblockable);
}

// Runs the action of `sig` on the calling thread (its mask allows it).
void run_action(ThreadSignals& t, int sig, const Pending& p) {
  LinuxSigaction action;
  {
    Hold guard(g_lock);
    action = g_actions[sig];
    if (action.handler > kSigIgn && (action.sa_flags & kSaResethand)) g_actions[sig].handler = kSigDfl;
  }
  if (sig == kSigKill) terminate_by(sig, p.code);
  if (action.handler == kSigIgn) return;
  if (action.handler == kSigDfl) {
    if (ignored_by_default(sig)) return;
    terminate_by(sig, p.code);
  }
  LinuxSiginfo info = info_of(sig, p);
  LinuxUcontext u{};  // x86_64: the mask only (the registers are on the thread's stack, where Windows saved them)
  run_handler(t, action, sig, info, u);
}

// Delivers the signals pending for the calling thread (or its process) that it does not block.
void deliver_pending(ThreadSignals& t) {
  Pending p;
  while (const int sig = take(t, ~t.mask.load(), p)) run_action(t, sig, p);
}

// The special user APC that interrupts another thread: its pending signals, there.
void CALLBACK deliver_apc(ULONG_PTR) {
  if (t_held) {
    t_missed = true;
  } else {
    deliver_signals();
  }
}
void deliver_missed() {
  t_missed = false;
  deliver_signals();
}

using QueueUserApc2 = BOOL(WINAPI*)(PAPCFUNC, HANDLE, ULONG_PTR, int);
void interrupt(DWORD tid) {
  static const auto queue2 =
      reinterpret_cast<QueueUserApc2>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueueUserAPC2")));
  HANDLE h = OpenThread(THREAD_SET_CONTEXT, FALSE, tid);
  if (!h) return;
  constexpr int kSpecialUserApc = 1;  // QUEUE_USER_APC_FLAGS_SPECIAL_USER_APC
  if (!queue2 || !queue2(deliver_apc, h, 0, kSpecialUserApc)) QueueUserAPC(deliver_apc, h, 0);
  CloseHandle(h);
}

// Takes `t` out of sleep_on, if it is there. Woken again until it has left: between its last look at `called` and its
// sleep, a wake reaches nobody. Other threads asleep on the same word wake for nothing (waits.h).
void end_sleep(ThreadSignals& t) {
  t.called = true;
  for (int i = 1;; ++i) {
    void* word = t.sleeping_on.load();
    if (!word || !t.called.load()) return;
    WakeByAddressAll(word);
    if (i <= 64) {
      SwitchToThread();
      continue;
    }
    Sleep(1);
    if (i % 256) continue;
    HANDLE h = OpenThread(SYNCHRONIZE, FALSE, t.tid);
    const bool ended = !h || WaitForSingleObject(h, 0) == WAIT_OBJECT_0;  // killed in its sleep
    if (h) CloseHandle(h);
    if (ended) return;
  }
}

// A signal for thread `tid` (0: the process). SIGKILL ends the process at once.
int send(DWORD tid, int sig, int32_t code, uint64_t value) {
  if (sig < 0 || sig > kNsig) return kEINVAL;
  if (sig == 0) return 0;  // the existence check of kill(pid, 0)
  if (sig == kSigKill) terminate_by(sig, code);
  ThreadSignals& me = self();
  std::shared_ptr<ThreadSignals> target;
  {
    Hold guard(g_lock);
    if (tid == 0) {
      // To the process: the calling thread first, then any thread of ours that allows it.
      if (!(me.mask.load() & bit(sig))) {
        target = threads()[me.tid];
      } else {
        for (auto& [id, t] : threads()) {
          if (!(t->mask.load() & bit(sig))) {
            target = t;
            break;
          }
        }
      }
      if (!target) {
        add_pending(process_pending(), sig, {code, value, nullptr});
        for (auto& [id, t] : threads()) t->changed.notify_all();  // a sigwait may take it
      }
    } else {
      target = record_of(tid);
      if (!target) return 3;  // ESRCH
    }
  }
  if (!target) {
    pending_changed();
    return 0;
  }
  {
    Hold guard(target->lock);
    add_pending(target->pending, sig, {code, value, nullptr});
  }
  target->changed.notify_all();
  pending_changed();
  if (target.get() == &me) {
    deliver_pending(me);
  } else if (!(target->mask.load() & bit(sig))) {
    interrupt(target->tid);
    end_sleep(*target);
  }
  return 0;
}

void pending_changed() {
  if (g_watcher_count.load() == 0) return;
  std::vector<std::shared_ptr<SignalWatcher>> told;
  {
    Hold guard(g_lock);
    for (const auto& w : watchers()) {
      if (auto alive = w.lock()) told.push_back(std::move(alive));
    }
  }
  for (const auto& w : told) w->pending_signals_changed();
}

int AA_SYSV bi_sigemptyset(SigSet* set) {
  if (!set) return fail(kEINVAL);
  *set = 0;
  return 0;
}
int AA_SYSV bi_sigfillset(SigSet* set) {
  if (!set) return fail(kEINVAL);
  *set = ~SigSet(0);
  return 0;
}
int AA_SYSV bi_sigaddset(SigSet* set, int sig) {
  if (!set || sig < 1 || sig > kNsig) return fail(kEINVAL);
  *set |= bit(sig);
  return 0;
}
int AA_SYSV bi_sigdelset(SigSet* set, int sig) {
  if (!set || sig < 1 || sig > kNsig) return fail(kEINVAL);
  *set &= ~bit(sig);
  return 0;
}
int AA_SYSV bi_sigismember(const SigSet* set, int sig) {
  if (!set || sig < 1 || sig > kNsig) return fail(kEINVAL);
  return (*set >> (sig - 1)) & 1 ? 1 : 0;
}

// SIG_BLOCK 0, SIG_UNBLOCK 1, SIG_SETMASK 2. SIGKILL and SIGSTOP are never blocked; a signal
// pending and now unblocked is delivered before the call returns.
int mask(int how, const SigSet* set, SigSet* old) {
  ThreadSignals& t = self();
  if (old) *old = t.mask.load();
  if (!set) return 0;
  SigSet m = t.mask.load();
  switch (how) {
    case 0: m |= *set; break;
    case 1: m &= ~*set; break;
    case 2: m = *set; break;
    default: return kEINVAL;
  }
  t.mask.store(m & ~kUnblockable);
  deliver_pending(t);
  return 0;
}
int AA_SYSV bi_pthread_sigmask(int how, const SigSet* set, SigSet* old) { return mask(how, set, old); }
int AA_SYSV bi_sigprocmask(int how, const SigSet* set, SigSet* old) {
  int e = mask(how, set, old);
  return e ? fail(e) : 0;
}

// --- Faults of the libraries' code ------------------------------------------------------------

constexpr int kSigIll = 4, kSigTrap = 5, kSigBus = 7, kSigFpe = 8, kSigSegv = 11;

void to_linux(const CONTEXT& c, LinuxUcontext& u) {
  const DWORD64 regs[kR15 + 1] = {c.R8, c.R9, c.R10, c.R11, c.R12, c.R13, c.R14, c.R15};
  for (int i = kR8; i <= kR15; ++i) u.gregs[i] = int64_t(regs[i]);
  u.gregs[kRdi] = int64_t(c.Rdi);
  u.gregs[kRsi] = int64_t(c.Rsi);
  u.gregs[kRbp] = int64_t(c.Rbp);
  u.gregs[kRbx] = int64_t(c.Rbx);
  u.gregs[kRdx] = int64_t(c.Rdx);
  u.gregs[kRax] = int64_t(c.Rax);
  u.gregs[kRcx] = int64_t(c.Rcx);
  u.gregs[kRsp] = int64_t(c.Rsp);
  u.gregs[kRip] = int64_t(c.Rip);
  u.gregs[kEfl] = int64_t(c.EFlags);
  std::memcpy(u.fpregs_mem, &c.FltSave, sizeof u.fpregs_mem);  // XMM_SAVE_AREA32: the fxsave layout
  u.fpregs = reinterpret_cast<uintptr_t>(u.fpregs_mem);
}

void from_linux(const LinuxUcontext& u, CONTEXT& c) {
  DWORD64* regs[kR15 + 1] = {&c.R8, &c.R9, &c.R10, &c.R11, &c.R12, &c.R13, &c.R14, &c.R15};
  for (int i = kR8; i <= kR15; ++i) *regs[i] = DWORD64(u.gregs[i]);
  c.Rdi = DWORD64(u.gregs[kRdi]);
  c.Rsi = DWORD64(u.gregs[kRsi]);
  c.Rbp = DWORD64(u.gregs[kRbp]);
  c.Rbx = DWORD64(u.gregs[kRbx]);
  c.Rdx = DWORD64(u.gregs[kRdx]);
  c.Rax = DWORD64(u.gregs[kRax]);
  c.Rcx = DWORD64(u.gregs[kRcx]);
  c.Rsp = DWORD64(u.gregs[kRsp]);
  c.Rip = DWORD64(u.gregs[kRip]);
  c.EFlags = DWORD(u.gregs[kEfl]);
  std::memcpy(&c.FltSave, u.fpregs_mem, sizeof u.fpregs_mem);
}

// The signal, si_code and fault address of a processor exception (Linux's for the same trap).
bool signal_of(const EXCEPTION_RECORD& r, int& sig, int32_t& code, uint64_t& address) {
  address = uint64_t(reinterpret_cast<uintptr_t>(r.ExceptionAddress));
  switch (r.ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION:
      sig = kSigSegv;
      code = 1;
      if (r.NumberParameters >= 2) {
        address = uint64_t(r.ExceptionInformation[1]);
        code = segv_code(address);
      }
      return true;
    case EXCEPTION_IN_PAGE_ERROR:
      sig = kSigBus;
      code = 2;  // BUS_ADRERR
      if (r.NumberParameters >= 2) address = uint64_t(r.ExceptionInformation[1]);
      return true;
    case EXCEPTION_INT_DIVIDE_BY_ZERO: sig = kSigFpe, code = 1; return true;   // FPE_INTDIV
    case EXCEPTION_INT_OVERFLOW: sig = kSigFpe, code = 2; return true;         // FPE_INTOVF
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: sig = kSigFpe, code = 3; return true;   // FPE_FLTDIV
    case EXCEPTION_FLT_OVERFLOW: sig = kSigFpe, code = 4; return true;         // FPE_FLTOVF
    case EXCEPTION_FLT_UNDERFLOW: sig = kSigFpe, code = 5; return true;        // FPE_FLTUND
    case EXCEPTION_FLT_INEXACT_RESULT: sig = kSigFpe, code = 6; return true;   // FPE_FLTRES
    case EXCEPTION_FLT_INVALID_OPERATION: sig = kSigFpe, code = 7; return true;  // FPE_FLTINV
    case EXCEPTION_ILLEGAL_INSTRUCTION: sig = kSigIll, code = 2; return true;  // ILL_ILLOPN
    case EXCEPTION_PRIV_INSTRUCTION: sig = kSigIll, code = 5; return true;     // ILL_PRVOPC
    case EXCEPTION_BREAKPOINT: sig = kSigTrap, code = 1; return true;          // TRAP_BRKPT
    default: return false;
  }
}

// The action of a fault's signal: false when it ends the process (default, ignored, or blocked: force_sig).
bool fault_action(ThreadSignals& t, int sig, LinuxSigaction& action) {
  Hold guard(g_lock);
  action = g_actions[sig];
  if (action.handler <= kSigIgn || (t.mask.load() & bit(sig))) return false;
  if (action.sa_flags & kSaResethand) g_actions[sig].handler = kSigDfl;
  return true;
}
LinuxSiginfo info_of_fault(int sig, int32_t code, uint64_t address) {
  LinuxSiginfo info{};
  info.si_signo = sig;
  info.si_code = code;
  std::memcpy(&info.si_pid, &address, 8);  // si_addr: the union's first field, at offset 16
  return info;
}

// The module of the host that holds `address` and the offset there, "anyandroid.exe+0x1234"; empty for none.
std::string host_place(uint64_t address) {
  HMODULE module = nullptr;
  wchar_t path[MAX_PATH];
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<const wchar_t*>(uintptr_t(address)), &module) ||
      !GetModuleFileNameW(module, path, MAX_PATH)) {
    return {};
  }
  const wchar_t* name = std::wcsrchr(path, L'\\');
  std::string place;
  for (const wchar_t* c = name ? name + 1 : path; *c; ++c) place += *c < 128 ? char(*c) : '?';
  char offset[32];
  std::snprintf(offset, sizeof offset, "+0x%llx", static_cast<unsigned long long>(address - reinterpret_cast<uintptr_t>(module)));
  return place + offset;
}

// Whether nothing will take a fault outside the libraries: its frames, up to the first of the program's own (which
// handles none, C++ aside) or to code without unwind information, have no exception handler. A DLL of Windows may
// handle its own faults.
bool is_unhandled(CONTEXT c) {
  const HMODULE program = GetModuleHandleW(nullptr);
  for (int depth = 0; depth < 64; ++depth) {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<const wchar_t*>(uintptr_t(c.Rip)), &module);
    if (module == program) return true;
    DWORD64 base = 0;
    PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
    if (!f) return !module;  // a call to nowhere, or a leaf function of a DLL
    void* data = nullptr;
    DWORD64 frame = 0;
    if (RtlVirtualUnwind(UNW_FLAG_EHANDLER, base, c.Rip, f, &c, &data, &frame, nullptr)) return false;
    if (!c.Rip) return false;
  }
  return false;
}

// What debuggerd would log of a fault of the host itself. The frames of the libraries have no unwind information for
// Windows, whose own report then never comes: the places are the words of the stack that point into code.
void report_host_fault(const EXCEPTION_RECORD& r, const CONTEXT& c, int sig, int32_t code, uint64_t address) {
  static std::atomic<bool> reported{false};
  if (reported.exchange(true)) return;
  char line[160];
  std::snprintf(line, sizeof line, "F/libc: Fatal signal %d (%s), code %d, fault addr 0x%llx in tid %lu (exception 0x%lx in the host)\n",
                sig, name_of(sig), code, static_cast<unsigned long long>(address), GetCurrentThreadId(), r.ExceptionCode);
  std::string text = line;
  auto place = [](uint64_t at) {
    std::string s = code_place(at);
    return s.empty() ? host_place(at) : s;
  };
  int frame = 0;
  auto add = [&](uint64_t at, const std::string& where) {
    std::snprintf(line, sizeof line, "F/DEBUG:   #%02d pc %016llx  ", frame++, static_cast<unsigned long long>(at));
    text += line + (where.empty() ? std::string("<unknown>") : where) + "\n";
  };
  add(c.Rip, place(c.Rip));
  MEMORY_BASIC_INFORMATION stack{};
  if (VirtualQuery(reinterpret_cast<const void*>(uintptr_t(c.Rsp)), &stack, sizeof stack)) {
    const auto* top = reinterpret_cast<const uint64_t*>(reinterpret_cast<uintptr_t>(stack.BaseAddress) + stack.RegionSize);
    for (const auto* p = reinterpret_cast<const uint64_t*>(uintptr_t(c.Rsp) & ~uintptr_t(7)); p < top && frame < 48; ++p) {
      MEMORY_BASIC_INFORMATION code_page{};
      if (*p < 0x10000 || !VirtualQuery(reinterpret_cast<const void*>(uintptr_t(*p)), &code_page, sizeof code_page)) continue;
      if (code_page.State != MEM_COMMIT || !(code_page.Protect & 0xF0)) continue;  // not executable
      if (const std::string where = place(*p); !where.empty()) add(*p, where);
    }
  }
  aa::log::print_error("%s", text.c_str());
}

// Last of the vectored handlers (the %fs patcher and the AArch64 translator come first): a fault
// at an instruction of a library, or of the host that nothing takes.
LONG CALLBACK on_library_fault(EXCEPTION_POINTERS* e) {
  int sig = 0;
  int32_t code = 0;
  uint64_t address = 0;
  if (!signal_of(*e->ExceptionRecord, sig, code, address)) return EXCEPTION_CONTINUE_SEARCH;
  CONTEXT& context = *e->ContextRecord;
  if (!elf::is_library_code(uintptr_t(context.Rip))) {
    static std::atomic<DWORD> looking{0};  // the thread whose stack is read: a fault of that is not looked at in turn
    DWORD nobody = 0;
    if (!looking.compare_exchange_strong(nobody, GetCurrentThreadId())) return EXCEPTION_CONTINUE_SEARCH;
    if (is_unhandled(context)) report_host_fault(*e->ExceptionRecord, context, sig, code, address);
    looking = 0;
    return EXCEPTION_CONTINUE_SEARCH;
  }
  ThreadSignals& t = self();
  LinuxSigaction action;
  if (!fault_action(t, sig, action)) {
    Fault f;
    f.sig = sig;
    f.code = code;
    f.address = address;
    f.pc = context.Rip;
    die_of_fault(f, {{"rip", context.Rip}, {"rsp", context.Rsp}, {"rbp", context.Rbp}, {"rax", context.Rax},
                     {"rbx", context.Rbx}, {"rcx", context.Rcx}, {"rdx", context.Rdx}, {"rsi", context.Rsi},
                     {"rdi", context.Rdi}, {"r8", context.R8}, {"r9", context.R9}, {"r10", context.R10},
                     {"r11", context.R11}, {"r12", context.R12}, {"r13", context.R13}, {"r14", context.R14},
                     {"r15", context.R15}});
  }
  // int3 has executed: Linux reports the address after it, in RIP.
  LinuxUcontext u{};
  to_linux(context, u);
  u.gregs[kTrapno] = sig == kSigSegv ? 14 : sig == kSigFpe ? 0 : sig == kSigIll ? 6 : sig == kSigTrap ? 3 : 0;
  if (sig == kSigSegv) u.gregs[kCr2] = int64_t(address);
  if (sig == kSigTrap) u.gregs[kRip] = int64_t(context.Rip) + 1;
  LinuxSiginfo info = info_of_fault(sig, code, address);
  elf::attach_thread();
  run_handler(t, action, sig, info, u);
  from_linux(u, context);  // rt_sigreturn: the registers the handler leaves
  return EXCEPTION_CONTINUE_EXECUTION;
}

// sigaction: SIGKILL and SIGSTOP refuse a new action (EINVAL), as the kernel does.
int AA_SYSV bi_sigaction(int sig, const LinuxSigaction* act, LinuxSigaction* old) {
  if (sig < 1 || sig > kNsig) return fail(kEINVAL);
  if (act && (sig == kSigKill || sig == kSigStop)) return fail(kEINVAL);
  Hold guard(g_lock);
  if (old) *old = g_actions[sig];
  if (act) {
    g_actions[sig] = *act;
    g_actions[sig].padding = 0;
  }
  return 0;
}
// signal (bsd_signal): sigaction with SA_RESTART, the previous handler returned (SIG_ERR -1).
uint64_t AA_SYSV bi_signal(int sig, uint64_t handler) {
  LinuxSigaction act{}, old{};
  act.handler = handler;
  act.sa_flags = kSaRestart;
  if (bi_sigaction(sig, &act, &old) != 0) return ~uint64_t(0);
  return old.handler;
}

int AA_SYSV bi_raise(int sig) {
  int e = send(self().tid, sig, kSiTkill, 0);
  return e ? fail(e) : 0;
}
// kill: this process (its pid, 0, -1: its group, everyone it may signal); another one: EPERM.
int AA_SYSV bi_kill(int pid, int sig) {
  if (pid != 0 && pid != -1 && pid != int(GetCurrentProcessId()) && pid != -int(GetCurrentProcessId())) {
    if (sig < 0 || sig > kNsig) return fail(kEINVAL);
    if (pid > 0 && signal_child(pid, sig)) return 0;
    const HANDLE other = pid > 0 ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid)) : nullptr;
    bool there = pid > 0 && !other && GetLastError() == ERROR_ACCESS_DENIED;
    if (other) {  // one that has ended is there as long as someone holds it
      DWORD code = 0;
      there = GetExitCodeProcess(other, &code) && code == STILL_ACTIVE;
      CloseHandle(other);
    }
    return fail(there ? kEPERM : kESRCH);
  }
  int e = send(0, sig, kSiUser, 0);
  return e ? fail(e) : 0;
}
int AA_SYSV bi_tgkill(int tgid, int tid, int sig) {
  if (tgid != int(GetCurrentProcessId())) return fail(3);  // ESRCH
  int e = send(DWORD(tid), sig, kSiTkill, 0);
  return e ? fail(e) : 0;
}
int AA_SYSV bi_tkill(int tid, int sig) {
  int e = send(DWORD(tid), sig, kSiTkill, 0);
  return e ? fail(e) : 0;
}
int AA_SYSV bi_sigqueue(int pid, int sig, uint64_t value) {
  if (pid != int(GetCurrentProcessId())) return fail(1);
  int e = send(0, sig, kSiQueue, value);
  return e ? fail(e) : 0;
}

int AA_SYSV bi_sigpending(SigSet* set) {
  if (!set) return fail(kEINVAL);
  ThreadSignals& t = self();
  SigSet s = 0;
  {
    Hold guard(t.lock);
    for (auto& [sig, p] : t.pending) s |= bit(sig);
  }
  {
    Hold guard(g_lock);
    for (auto& [sig, p] : process_pending()) s |= bit(sig);
  }
  *set = s;
  return 0;
}

// Waits, at most until `until`, for a signal of `wanted` to be pending for the thread or its process;
// a little at a time, since a signal of the process is not always announced.
using SignalClock = std::chrono::steady_clock;
void wait_pending(ThreadSignals& t, SigSet wanted, SignalClock::time_point until) {
  Hold hold(t.lock);
  const auto any = [&](const Queue& pending) {
    for (const auto& [sig, p] : pending) {
      if (wanted & bit(sig)) return true;
    }
    return false;
  };
  if (any(t.pending)) return;
  {
    Hold guard(g_lock);
    if (any(process_pending())) return;
  }
  t.changed.wait_until(hold.lock(), std::min(until, SignalClock::now() + std::chrono::milliseconds(50)));
}

// sigtimedwait: a pending signal of `set` taken (not handled) and returned; EAGAIN at the timeout
// (null: no timeout), EINTR when the handler of another signal ran meanwhile.
int AA_SYSV bi_sigtimedwait(const SigSet* set, LinuxSiginfo* info, const int64_t* timeout) {
  if (!set) return fail(kEINVAL);
  if (timeout && (timeout[0] < 0 || uint64_t(timeout[1]) >= 1000000000)) return fail(kEINVAL);
  auto until = SignalClock::time_point::max();
  // (a time beyond a century: no limit)
  if (timeout && timeout[0] < 3600LL * 24 * 36525) {
    until = SignalClock::now() + std::chrono::seconds(timeout[0]) + std::chrono::nanoseconds(timeout[1]);
  }
  ThreadSignals& t = self();
  int sig;
  Pending p;
  const uint64_t before = t.handled;
  for (;;) {
    const bool late = SignalClock::now() >= until;
    sig = take(t, *set, p);
    if (sig) break;
    deliver_pending(t);
    if (t.handled != before) return fail(kEINTR);
    if (late) return fail(kEAGAIN);
    wait_pending(t, *set | ~t.mask.load(), until);
  }
  if (info) *info = info_of(sig, p);
  return sig;
}
int AA_SYSV bi_sigwaitinfo(const SigSet* set, LinuxSiginfo* info) { return bi_sigtimedwait(set, info, nullptr); }
// sigwait: the signal through `sig`, the error returned (not errno); a handler does not end it.
int AA_SYSV bi_sigwait(const SigSet* set, int* sig) {
  const int saved = error_number();
  int r;
  do r = bi_sigtimedwait(set, nullptr, nullptr);
  while (r < 0 && error_number() == kEINTR);
  if (r < 0) return error_number();
  error_number() = saved;
  *sig = r;
  return 0;
}

// sigsuspend: the mask replaced until a handler has run, then put back; -1 with EINTR.
int AA_SYSV bi_sigsuspend(const SigSet* during) {
  if (!during) return fail(kEINVAL);
  ThreadSignals& t = self();
  const SigSet saved = t.mask.load();
  const uint64_t before = t.handled;
  t.mask.store(*during & ~kUnblockable);
  for (;;) {
    deliver_pending(t);
    if (t.handled != before) break;
    wait_pending(t, ~t.mask.load(), SignalClock::time_point::max());
  }
  t.mask.store(saved);
  return fail(kEINTR);
}

// The wait of poll, select and epoll_wait and their forms with a mask (internal.h): short looks,
// since what they wait for is no wait of this file. What is ready comes before a pending signal,
// which then stays so (do_poll, restore_saved_sigmask_unless), and before EINTR once a handler has
// run: the kernel looks again first (do_poll, do_wait), so that a child's own SIGCHLD does not hide
// its end.
int masked_wait(const SigSet* during, int64_t timeout, const std::function<int(int)>& wait) {
  if (const int ready = wait(0); ready || timeout == 0) return ready;
  ThreadSignals& t = self();
  const SigSet saved = t.mask.load();
  const uint64_t before = t.handled;
  if (during) {
    t.mask.store(*during & ~kUnblockable);
    deliver_pending(t);
  }
  const auto start = SignalClock::now();
  int result = 0;
  while (!result) {
    if (t.handled != before) {
      result = wait(0);
      if (!result) result = fail(kEINTR);
      break;
    }
    int slice = during ? 10 : 100;  // milliseconds; a mask is there to be interrupted
    if (timeout > 0) {
      const int64_t left = timeout - std::chrono::nanoseconds(SignalClock::now() - start).count();
      if (left <= 0) break;
      slice = int(std::min<int64_t>(slice, (left + 999999) / 1000000));
    }
    result = wait(slice);
  }
  if (during) {
    const int error = error_number();
    t.mask.store(saved);
    deliver_pending(t);
    set_errno(error);
  }
  return result;
}

// A sleep that a handler ends (internal.h): the wait above far from its end, a precise one near it.
int64_t sleep_through(int64_t nanos) {
  ThreadSignals& t = self();
  const uint64_t before = t.handled;
  const auto until = SignalClock::now() + std::chrono::nanoseconds(std::min<int64_t>(nanos, INT64_MAX / 4));
  for (;;) {
    deliver_pending(t);
    const int64_t left = std::chrono::nanoseconds(until - SignalClock::now()).count();
    if (t.handled != before) return std::max<int64_t>(left, 0);
    if (left <= 0) return 0;
    constexpr int64_t kNear = 20'000'000;
    if (left > kNear) {
      wait_pending(t, ~t.mask.load(), until - std::chrono::nanoseconds(kNear));
    } else if (!clock::precise_sleep(left)) {
      Sleep(DWORD((left + 999999) / 1000000));
    }
  }
}
int AA_SYSV bi_pause() {
  const SigSet mask = self().mask.load();
  return bi_sigsuspend(&mask);
}

// The System V and BSD functions of signal.h (bionic's signal.cpp): one signal's place in the
// thread's mask, or the first 32 signals as an int.
constexpr uint64_t kSigErr = ~uint64_t(0), kSigHold = 2;
int one_signal(int how, int sig, SigSet* old = nullptr) {
  if (sig < 1 || sig > kNsig) return fail(kEINVAL);
  const SigSet set = bit(sig);
  return bi_sigprocmask(how, &set, old);
}
int AA_SYSV bi_sighold(int sig) { return one_signal(0, sig); }
int AA_SYSV bi_sigrelse(int sig) { return one_signal(1, sig); }
int AA_SYSV bi_sigignore(int sig) {
  LinuxSigaction act{};
  act.handler = kSigIgn;
  return bi_sigaction(sig, &act, nullptr);
}
int AA_SYSV bi_sigpause(int sig) {
  if (sig < 1 || sig > kNsig) return fail(kEINVAL);
  const SigSet mask = self().mask.load() & ~bit(sig);
  return bi_sigsuspend(&mask);
}
uint64_t AA_SYSV bi_sigset(int sig, uint64_t disposition) {
  LinuxSigaction act{}, old{};
  act.handler = disposition;
  if (bi_sigaction(sig, disposition == kSigHold ? nullptr : &act, &old) == -1) return kSigErr;
  SigSet before = 0;
  if (one_signal(disposition == kSigHold ? 0 : 1, sig, &before) == -1) return kSigErr;
  return before & bit(sig) ? kSigHold : old.handler;
}
int AA_SYSV bi_siginterrupt(int sig, int flag) {
  LinuxSigaction act{};
  if (bi_sigaction(sig, nullptr, &act) == -1) return -1;
  act.sa_flags = flag ? act.sa_flags & ~kSaRestart : act.sa_flags | kSaRestart;
  return bi_sigaction(sig, &act, nullptr);
}
int AA_SYSV bi_sigblock(int mask) {
  const SigSet set = uint32_t(mask);
  SigSet old = 0;
  return bi_sigprocmask(0, &set, &old) == -1 ? -1 : int(old);
}
int AA_SYSV bi_sigsetmask(int mask) {
  const SigSet set = uint32_t(mask);
  SigSet old = 0;
  return bi_sigprocmask(2, &set, &old) == -1 ? -1 : int(old);
}
int AA_SYSV bi_killpg(int group, int sig) { return group < 0 ? fail(kEINVAL) : bi_kill(-group, sig); }

// sigaltstack: the thread's record, for the handlers with SA_ONSTACK that are AArch64 code. Those of x86_64 code run
// on the thread's own stack, which a fault leaves usable except when it is full (a stack overflow stays fatal).
int AA_SYSV bi_sigaltstack(const AlternateStack* ss, AlternateStack* old) {
  constexpr int32_t kOnStack = 1, kDisable = 2;
  const uint64_t sp = g_guest.stack_pointer ? g_guest.stack_pointer() : 0;  // of AArch64 code, 0 for the rest
  const uint64_t least = sp ? 5120 : 2048;                                  // MINSIGSTKSZ
  AlternateStack& mine = self().alternate;
  AlternateStack before = mine;
  const bool in_use = sp > mine.sp && sp - mine.sp <= mine.size;  // on_sig_stack
  if (in_use) before.flags = kOnStack;
  if (ss) {
    if (in_use) return fail(kEPERM);
    if (ss->flags & ~(kDisable | kOnStack)) return fail(kEINVAL);
    if (ss->flags & kDisable) {
      mine = {0, kDisable, 0, 0};
    } else if (ss->size < least) {
      return fail(kENOMEM);
    } else {
      mine = {ss->sp, 0, 0, ss->size};
    }
  }
  if (old) *old = before;
  return 0;
}

// --- Names (strsignal.cpp) -------------------------------------------------------------------------

// The real-time signals an application may use: bionic keeps the first ten (reserved_signals.h).
constexpr int kSigRtMin = 32 + 10, kSigRtMax = 64, kSigSys = 31;
int AA_SYSV bi_sigrtmin() { return kSigRtMin; }
int AA_SYSV bi_sigrtmax() { return kSigRtMax; }

const char* const kDescriptions[kNsig + 1] = {  // sys_siglist; the real-time ones are null
    nullptr, "Hangup", "Interrupt", "Quit", "Illegal instruction", "Trap", "Aborted", "Bus error",
    "Floating point exception", "Killed", "User signal 1", "Segmentation fault", "User signal 2",
    "Broken pipe", "Alarm clock", "Terminated", "Stack fault", "Child exited", "Continue",
    "Stopped (signal)", "Stopped", "Stopped (tty input)", "Stopped (tty output)",
    "Urgent I/O condition", "CPU time limit exceeded", "File size limit exceeded",
    "Virtual timer expired", "Profiling timer expired", "Window size changed", "I/O possible",
    "Power failure", "Bad system call"};
const char* const kNames[kNsig + 1] = {  // sys_signame
    nullptr, "HUP", "INT", "QUIT", "ILL", "TRAP", "ABRT", "BUS", "FPE", "KILL", "USR1", "SEGV", "USR2",
    "PIPE", "ALRM", "TERM", "STKFLT", "CHLD", "CONT", "STOP", "TSTP", "TTIN", "TTOU", "URG", "XCPU",
    "XFSZ", "VTALRM", "PROF", "WINCH", "IO", "PWR", "SYS"};

// strsignal: SIGSYS is "Unknown signal 31", as bionic's comparison has it.
std::string describe(int sig) {
  if (sig >= 1 && sig < kSigSys) return kDescriptions[sig];
  if (sig >= kSigRtMin && sig <= kSigRtMax) return "Real-time signal " + std::to_string(sig - kSigRtMin);
  return "Unknown signal " + std::to_string(sig);
}
char* AA_SYSV bi_strsignal(int sig) {
  thread_local char text[64];
  const std::string s = describe(sig);
  std::memcpy(text, s.c_str(), s.size() + 1);
  return text;
}
int AA_SYSV bi_sig2str(int sig, char* out) {
  std::string s;
  if (sig >= 1 && sig <= kSigSys) {
    s = kNames[sig];
  } else if (sig < kSigRtMin || sig > kSigRtMax) {
    return -1;
  } else if (sig == kSigRtMax) {
    s = "RTMAX";
  } else if (sig - kSigRtMin <= kSigRtMax - sig) {
    s = "RTMIN" + (sig == kSigRtMin ? "" : "+" + std::to_string(sig - kSigRtMin));
  } else {
    s = "RTMAX-" + std::to_string(kSigRtMax - sig);
  }
  std::memcpy(out, s.c_str(), s.size() + 1);
  return 0;
}
int AA_SYSV bi_str2sig(const char* s, int* out) {
  for (int i = 1; i <= kSigSys; ++i) {
    if (!std::strcmp(s, kNames[i])) return *out = i, 0;
  }
  if (!std::strcmp(s, "RTMIN")) return *out = kSigRtMin, 0;
  if (!std::strcmp(s, "RTMAX")) return *out = kSigRtMax, 0;
  int base = 0;
  if (!std::strncmp(s, "RTMIN+", 6)) {
    base = kSigRtMin;
    s += 5;
  } else if (!std::strncmp(s, "RTMAX-", 6)) {
    base = kSigRtMax;
    s += 5;
  }
  char* end = nullptr;
  set_errno(0);
  const int64_t offset = parse_integer<int64_t>(s, &end, 10);
  if (error_number() || *end) return -1;
  const int sig = int(base + offset);
  const bool regular = base == 0 && sig >= 1 && sig <= kSigSys, realtime = sig >= kSigRtMin && sig <= kSigRtMax;
  if (!regular && !realtime) return -1;
  *out = sig;
  return 0;
}
void AA_SYSV bi_psignal(int sig, const char* message) {
  complain((message && *message ? std::string(message) + ": " : std::string()) + describe(sig) + "\n");
}
void AA_SYSV bi_psiginfo(const LinuxSiginfo* info, const char* message) { bi_psignal(info->si_signo, message); }

}  // namespace

// The sleep of waits.h. No handler runs inside WaitOnAddress, whose own state a wait of the handler would disturb: the
// APC leaves the signal to this function (t_held), which handles it once out of the sleep.
SleepEnd sleep_on(std::atomic<uint32_t>& word, uint32_t value, DWORD ms) {
  const auto sleep = [&] {
    return WaitOnAddress(&word, &value, sizeof value, ms) || GetLastError() != ERROR_TIMEOUT ? SleepEnd::kWoken : SleepEnd::kTimedOut;
  };
  if (t_held) return sleep();  // no signal is handled now, nor once the thread's record is gone
  ThreadSignals& t = self();
  const uint64_t handled = t.handled, not_restarting = t.not_restarting;
  for (;;) {
    ++t_held;
    t.sleeping_on = &word;
    const bool asleep = !t.called.load();
    const SleepEnd end = asleep ? sleep() : SleepEnd::kWoken;
    t.sleeping_on = nullptr;
    --t_held;
    if (t.called.exchange(false) || t_missed) deliver_missed();
    if (t.handled != handled) return t.not_restarting == not_restarting ? SleepEnd::kRestart : SleepEnd::kInterrupted;
    if (asleep) return end;
    // Called before this sleep, for a signal handled since: not a wake.
  }
}

// pthread_kill (pthread.cpp): a signal for the thread `tid`; the error returned.
int signal_thread(uint32_t tid, int sig) { return send(DWORD(tid), sig, kSiTkill, 0); }
int signal_thread(uint32_t tid, int sig, uint64_t value) { return send(DWORD(tid), sig, kSiQueue, value); }

// abort (core.cpp): SIGABRT's handler runs first, if one is installed and the thread does not
// block it, as bionic's abort raises it before ending the process.
void raise_abort() {
  ThreadSignals& t = self();
  uint64_t handler;
  {
    Hold guard(g_lock);
    handler = g_actions[kSigAbrt].handler;
  }
  if (handler > kSigIgn && !(t.mask.load() & bit(kSigAbrt))) run_action(t, kSigAbrt, {kSiTkill, 0});
}

// setjmp.S: sigsetjmp's mask (jmp_buf word 9), put back by longjmp when word 8 says it was saved.
extern "C" AA_SYSV void aa_bionic_save_mask(uint64_t* env) { env[9] = self().mask.load(); }
extern "C" AA_SYSV void aa_bionic_restore_mask(const uint64_t* env) {
  if (!env[8]) return;
  ThreadSignals& t = self();
  t.mask.store(env[9] & ~kUnblockable);
  deliver_pending(t);
}
extern "C" void aa_bionic_setjmp();
extern "C" void aa_bionic__setjmp();
extern "C" void aa_bionic_sigsetjmp();
extern "C" void aa_bionic_longjmp();

void set_guest_signals(const GuestSignals& guest) { g_guest = guest; }
void deliver_signals() {
  if (!g_guest.running || !g_guest.running()) deliver_pending(self());
}

void watch_library_faults() {
  static std::once_flag once;
  std::call_once(once, [] { AddVectoredExceptionHandler(0, on_library_fault); });
}

bool called_by_aarch64() { return g_guest.stack_pointer && g_guest.stack_pointer() != 0; }
uintptr_t aarch64_return_address() { return g_guest.return_address ? uintptr_t(g_guest.return_address()) : 0; }

int32_t segv_code(uint64_t address) {
  MEMORY_BASIC_INFORMATION mbi{};
  const bool there = VirtualQuery(reinterpret_cast<const void*>(uintptr_t(address)), &mbi, sizeof mbi) && mbi.State == MEM_COMMIT;
  return there ? 2 : 1;  // SEGV_ACCERR (PROT_NONE too), SEGV_MAPERR
}

bool deliver_fault(const Fault& f) {
  ThreadSignals& t = self();
  LinuxSigaction action;
  if (!fault_action(t, f.sig, action)) return false;
  LinuxSiginfo info = info_of_fault(f.sig, f.code, f.address);
  LinuxUcontext u{};
  run_handler(t, action, f.sig, info, u, &f);
  return true;
}

// The lines debuggerd logs: the signal, then the registers, those that point into a library with their place.
void die_of_fault(const Fault& f, const std::vector<std::pair<const char*, uint64_t>>& registers) {
  const char* code = f.code == kSiKernel  ? "SI_KERNEL"
                     : f.sig == kSigSegv ? (f.code == 2 ? "SEGV_ACCERR" : "SEGV_MAPERR")
                     : f.sig == kSigBus ? (f.code == 1 ? "BUS_ADRALN" : "BUS_ADRERR")
                     : f.sig == kSigIll ? (f.code == 1 ? "ILL_ILLOPC" : f.code == 5 ? "ILL_PRVOPC" : "ILL_ILLOPN")
                     : f.sig == kSigTrap ? "TRAP_BRKPT"
                                         : "FPE";
  std::string text;
  char line[160];
  std::snprintf(line, sizeof line, "F/libc: Fatal signal %d (%s), code %d (%s), fault addr 0x%llx in tid %lu\n", f.sig,
                name_of(f.sig), f.code, code, static_cast<unsigned long long>(f.address), GetCurrentThreadId());
  text += line;
  const std::string at = code_place(f.pc);
  std::snprintf(line, sizeof line, "F/DEBUG:   #00 pc %016llx  ", static_cast<unsigned long long>(f.pc));
  text += line + (at.empty() ? "<unknown>" : at) + "\n";
  for (const auto& [name, value] : registers) {
    std::snprintf(line, sizeof line, "F/DEBUG:   %-3s %016llx", name, static_cast<unsigned long long>(value));
    text += line;
    if (const std::string place = code_place(value); !place.empty()) text += "  " + place;
    text += "\n";
  }
  aa::log::print_error("%s", text.c_str());
  TerminateProcess(GetCurrentProcess(), kKilledBySignal | UINT(f.sig));
  for (;;) {
  }
}

uint64_t handled_signals() { return self().handled; }
int64_t interruptible_sleep(int64_t nanos) { return sleep_through(nanos); }

// The kernel has no calling thread: a signal for the process goes to `first` if it allows it (the thread
// that set the timer, or the busiest one), else to any thread that does.
int signal_from_kernel(uint32_t tid, uint32_t first, int sig, int32_t code, uint64_t value,
                       std::shared_ptr<TimerEvent> timer, int about) {
  if (sig == kSigKill) terminate_by(sig, code);
  Pending p{code, value, std::move(timer)};
  if (about) p.id = about;
  std::shared_ptr<ThreadSignals> target;
  {
    Hold guard(g_lock);
    if (tid) {
      target = record_of(tid);
      if (!target) return kESRCH;
    } else {
      if (auto it = threads().find(first); it != threads().end() && !(it->second->mask.load() & bit(sig))) target = it->second;
      for (auto it = threads().begin(); !target && it != threads().end(); ++it) {
        if (!(it->second->mask.load() & bit(sig))) target = it->second;
      }
      if (!target) {
        add_pending(process_pending(), sig, p);
        for (auto& [id, t] : threads()) t->changed.notify_all();
      }
    }
  }
  if (target) {
    {
      Hold guard(target->lock);
      add_pending(target->pending, sig, std::move(p));
    }
    target->changed.notify_all();
    if (!(target->mask.load() & bit(sig))) {
      interrupt(target->tid);
      end_sleep(*target);
    }
  }
  pending_changed();
  return 0;
}
bool signal_ignored_by_default(int sig) { return ignored_by_default(sig); }
bool child_signal_ignored() {
  constexpr int32_t kNoZombies = 2;  // SA_NOCLDWAIT
  Hold guard(g_lock);
  return g_actions[17].handler == kSigIgn || (g_actions[17].sa_flags & kNoZombies);
}
std::vector<uint32_t> signal_threads() {
  std::vector<uint32_t> out;
  Hold guard(g_lock);
  for (const auto& [id, t] : threads()) out.push_back(id);
  return out;
}
uint32_t signal_self() { return self().tid; }
uint64_t signal_mask() { return self().mask.load(); }
void set_signal_mask(uint64_t mask) { self().mask.store(mask & ~kUnblockable); }

SignalsDeferred::SignalsDeferred() { ++t_held; }
SignalsDeferred::~SignalsDeferred() {
  if (--t_held == 0 && t_missed) {
    const int error = error_number();
    deliver_missed();
    set_errno(error);
  }
}

void watch_signals(const std::shared_ptr<SignalWatcher>& watcher) {
  Hold guard(g_lock);
  std::erase_if(watchers(), [](const auto& w) { return w.expired(); });
  watchers().push_back(watcher);
  g_watcher_count = int(watchers().size());
}
bool signal_pending(uint64_t wanted) {
  const auto any = [&](const Queue& q) {
    return std::any_of(q.begin(), q.end(), [&](const auto& e) { return (wanted & bit(e.first)) != 0; });
  };
  std::vector<std::shared_ptr<ThreadSignals>> all;
  {
    Hold guard(g_lock);
    if (any(process_pending())) return true;
    for (const auto& [id, t] : threads()) all.push_back(t);
  }
  return std::any_of(all.begin(), all.end(), [&](const auto& t) {  // g_lock released: wait_pending takes it after t->lock
    Hold own(t->lock);
    return any(t->pending);
  });
}
int take_signal(uint64_t wanted, void* info) {
  Pending p;
  const int sig = take(self(), wanted & ~kUnblockable, p);
  if (!sig) return 0;
  const LinuxSiginfo i = info_of(sig, p);
  std::memcpy(info, &i, sizeof i);
  return sig;
}
int wait_with_mask(const uint64_t* mask, int64_t timeout, const std::function<int(int)>& wait) {
  return masked_wait(mask, timeout, wait);
}

void add_signals(Table& t) {
  t["setjmp"] = reinterpret_cast<void*>(&aa_bionic_setjmp);
  t["_setjmp"] = reinterpret_cast<void*>(&aa_bionic__setjmp);
  t["sigsetjmp"] = reinterpret_cast<void*>(&aa_bionic_sigsetjmp);
  t["longjmp"] = reinterpret_cast<void*>(&aa_bionic_longjmp);
  t["_longjmp"] = reinterpret_cast<void*>(&aa_bionic_longjmp);
  t["siglongjmp"] = reinterpret_cast<void*>(&aa_bionic_longjmp);
  t["sigemptyset"] = addr(&bi_sigemptyset);
  t["sigfillset"] = addr(&bi_sigfillset);
  t["sigaddset"] = addr(&bi_sigaddset);
  t["sigdelset"] = addr(&bi_sigdelset);
  t["sigismember"] = addr(&bi_sigismember);
  t["sigemptyset64"] = addr(&bi_sigemptyset);
  t["sigfillset64"] = addr(&bi_sigfillset);
  t["sigaddset64"] = addr(&bi_sigaddset);
  t["sigdelset64"] = addr(&bi_sigdelset);
  t["sigismember64"] = addr(&bi_sigismember);
  t["pthread_sigmask"] = addr(&bi_pthread_sigmask);
  t["pthread_sigmask64"] = addr(&bi_pthread_sigmask);
  t["sigprocmask"] = addr(&bi_sigprocmask);
  t["sigprocmask64"] = addr(&bi_sigprocmask);
  t["sigaction"] = addr(&bi_sigaction);
  t["sigaction64"] = addr(&bi_sigaction);
  t["signal"] = addr(&bi_signal);
  t["bsd_signal"] = addr(&bi_signal);
  t["raise"] = addr(&bi_raise);
  t["kill"] = addr(&bi_kill);
  t["tgkill"] = addr(&bi_tgkill);
  t["tkill"] = addr(&bi_tkill);
  t["sigqueue"] = addr(&bi_sigqueue);
  t["sigpending"] = addr(&bi_sigpending);
  t["sigpending64"] = addr(&bi_sigpending);
  t["sigtimedwait"] = addr(&bi_sigtimedwait);
  t["sigtimedwait64"] = addr(&bi_sigtimedwait);
  t["sigwaitinfo"] = addr(&bi_sigwaitinfo);
  t["sigwaitinfo64"] = addr(&bi_sigwaitinfo);
  t["sigwait"] = addr(&bi_sigwait);
  t["sigwait64"] = addr(&bi_sigwait);
  t["pause"] = addr(&bi_pause);
  t["sighold"] = addr(&bi_sighold);
  t["sigrelse"] = addr(&bi_sigrelse);
  t["sigignore"] = addr(&bi_sigignore);
  t["sigpause"] = addr(&bi_sigpause);
  t["sigset"] = addr(&bi_sigset);
  t["siginterrupt"] = addr(&bi_siginterrupt);
  t["sigblock"] = addr(&bi_sigblock);
  t["sigsetmask"] = addr(&bi_sigsetmask);
  t["sigaltstack"] = addr(&bi_sigaltstack);
  t["killpg"] = addr(&bi_killpg);
  t["__libc_current_sigrtmin"] = addr(&bi_sigrtmin);
  t["__libc_current_sigrtmax"] = addr(&bi_sigrtmax);
  t["strsignal"] = addr(&bi_strsignal);
  t["sig2str"] = addr(&bi_sig2str);
  t["str2sig"] = addr(&bi_str2sig);
  t["psignal"] = addr(&bi_psignal);
  t["psiginfo"] = addr(&bi_psiginfo);
  t["sys_siglist"] = const_cast<const char**>(kDescriptions);
  t["sys_signame"] = const_cast<const char**>(kNames);
  t["sigsuspend"] = addr(&bi_sigsuspend);
  t["sigsuspend64"] = addr(&bi_sigsuspend);
}

}  // namespace aa::bionic
