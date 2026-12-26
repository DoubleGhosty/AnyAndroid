// Signals as Linux delivers them to a process of bionic (asm-generic numbers, x86_64 layouts):
// the disposition of each signal (sigaction: SA_SIGINFO, SA_RESETHAND, SA_NODEFER, the
// handler's mask), each thread's mask and pending signals, and delivery:
//  - to the calling thread at once (raise, a kill or pthread_kill of itself), before the call
//    returns, as Linux delivers on the way back to user space;
//  - to another thread asynchronously, by a special user APC (QueueUserAPC2): Windows interrupts
//    that thread wherever it runs and the handler runs there, as a signal would (a plain APC,
//    run at its next alertable wait, where special ones do not exist);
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
// leaves by siglongjmp. Without a handler, or with the signal blocked, the fault stays fatal.
// setjmp and longjmp of that code: setjmp.S, the signal mask through aa_bionic_save_mask.
// Not done: faults in the shims' own code (Linux would deliver those too), signals from other
// processes, timers delivering signals (timer_create, alarm, setitimer), sigaltstack (a stack
// overflow stays fatal).
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>

#include "common/log.h"
#include "elf/elf_tls.h"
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
constexpr int32_t kSaSiginfo = 0x4, kSaNodefer = 0x40000000, kSaResethand = 0x80000000;
constexpr uint64_t kSigDfl = 0, kSigIgn = 1;

// siginfo_t (128 bytes): signo, errno, code, then for a signal of a process its pid, uid and
// value (sigqueue).
struct LinuxSiginfo {
  int32_t si_signo, si_errno, si_code, pad;
  int32_t si_pid;
  uint32_t si_uid;
  uint64_t si_value;
  uint8_t rest[96];
};
static_assert(sizeof(LinuxSiginfo) == 128);
constexpr int32_t kSiUser = 0, kSiQueue = -1, kSiTkill = -6;

struct Pending {
  int32_t code = kSiUser;
  uint64_t value = 0;
};

// A thread's signals: its mask, those pending for it, and a wait for sigwait and sigsuspend.
struct ThreadSignals {
  DWORD tid = 0;
  std::atomic<SigSet> mask{0};
  std::mutex lock;
  std::condition_variable changed;
  std::map<int, Pending> pending;
};

std::mutex g_lock;  // the actions, the threads, the process's pending signals
LinuxSigaction g_actions[kNsig + 1] = {};
std::map<DWORD, std::shared_ptr<ThreadSignals>>& threads() {
  static auto* m = new std::map<DWORD, std::shared_ptr<ThreadSignals>>;  // never destroyed
  return *m;
}
std::map<int, Pending>& process_pending() {
  static auto* m = new std::map<int, Pending>;
  return *m;
}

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
    std::lock_guard<std::mutex> guard(g_lock);
    s = record_of(GetCurrentThreadId());
  }
  ~ThreadEntry() {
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
  TerminateProcess(GetCurrentProcess(), UINT(128 + sig));
  for (;;) {
  }
}

// Runs the action of `sig` on the calling thread (its mask allows it).
void run_action(ThreadSignals& t, int sig, const Pending& p) {
  LinuxSigaction action;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    action = g_actions[sig];
    if (action.handler > kSigIgn && (action.sa_flags & kSaResethand)) g_actions[sig].handler = kSigDfl;
  }
  if (sig == kSigKill) terminate_by(sig, p.code);
  if (action.handler == kSigIgn) return;
  if (action.handler == kSigDfl) {
    if (ignored_by_default(sig)) return;
    terminate_by(sig, p.code);
  }
  // The handler, with its mask and the signal itself blocked (SA_NODEFER: not the signal).
  SigSet saved = t.mask.load();
  SigSet during = saved | action.sa_mask | ((action.sa_flags & kSaNodefer) ? 0 : bit(sig));
  t.mask.store(during & ~kUnblockable);
  if (action.sa_flags & kSaSiginfo) {
    LinuxSiginfo info{};
    info.si_signo = sig;
    info.si_code = p.code;
    info.si_pid = int32_t(GetCurrentProcessId());
    info.si_uid = uint32_t(process().uid);
    info.si_value = p.value;
    alignas(16) static thread_local uint8_t ucontext[1024];  // ucontext_t: not filled (no fault here)
    std::memset(ucontext, 0, sizeof ucontext);
    reinterpret_cast<void(AA_SYSV*)(int, LinuxSiginfo*, void*)>(action.handler)(sig, &info, ucontext);
  } else {
    reinterpret_cast<void(AA_SYSV*)(int)>(action.handler)(sig);
  }
  t.mask.store(saved);
}

// Delivers the signals pending for the calling thread (or its process) that it does not block.
void deliver_pending(ThreadSignals& t) {
  for (;;) {
    int sig = 0;
    Pending p;
    SigSet allowed = ~t.mask.load();
    {
      std::lock_guard<std::mutex> guard(t.lock);
      for (auto it = t.pending.begin(); it != t.pending.end(); ++it) {
        if (allowed & bit(it->first)) {
          sig = it->first;
          p = it->second;
          t.pending.erase(it);
          break;
        }
      }
    }
    if (!sig) {
      std::lock_guard<std::mutex> guard(g_lock);
      auto& pp = process_pending();
      for (auto it = pp.begin(); it != pp.end(); ++it) {
        if (allowed & bit(it->first)) {
          sig = it->first;
          p = it->second;
          pp.erase(it);
          break;
        }
      }
    }
    if (!sig) return;
    run_action(t, sig, p);
  }
}

// The special user APC that interrupts another thread: its pending signals, there.
void CALLBACK deliver_apc(ULONG_PTR) { deliver_pending(self()); }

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

// A signal for thread `tid` (0: the process). SIGKILL ends the process at once.
int send(DWORD tid, int sig, int32_t code, uint64_t value) {
  if (sig < 0 || sig > kNsig) return kEINVAL;
  if (sig == 0) return 0;  // the existence check of kill(pid, 0)
  if (sig == kSigKill) terminate_by(sig, code);
  ThreadSignals& me = self();
  std::shared_ptr<ThreadSignals> target;
  {
    std::lock_guard<std::mutex> guard(g_lock);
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
        process_pending()[sig] = {code, value};  // one pending instance per signal
        return 0;
      }
    } else {
      target = record_of(tid);
      if (!target) return 3;  // ESRCH
    }
  }
  {
    std::lock_guard<std::mutex> guard(target->lock);
    target->pending[sig] = {code, value};
  }
  target->changed.notify_all();
  if (target.get() == &me) {
    deliver_pending(me);
  } else if (!(target->mask.load() & bit(sig))) {
    interrupt(target->tid);
  }
  return 0;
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
      // SEGV_ACCERR for a page that exists but forbids the access (write, execute), SEGV_MAPERR
      // otherwise.
      if (r.NumberParameters >= 2) {
        address = uint64_t(r.ExceptionInformation[1]);
        MEMORY_BASIC_INFORMATION mbi{};
        bool mapped = VirtualQuery(reinterpret_cast<const void*>(uintptr_t(address)), &mbi, sizeof mbi) &&
                      mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_NOACCESS);
        code = mapped ? 2 : 1;
      } else {
        code = 1;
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

// Last of the vectored handlers (the %fs patcher and the AArch64 translator come first): a fault
// at an instruction of a library, whose signal has a handler the thread does not block.
LONG CALLBACK on_library_fault(EXCEPTION_POINTERS* e) {
  int sig = 0;
  int32_t code = 0;
  uint64_t address = 0;
  if (!signal_of(*e->ExceptionRecord, sig, code, address)) return EXCEPTION_CONTINUE_SEARCH;
  CONTEXT& context = *e->ContextRecord;
  if (!elf::is_library_code(uintptr_t(context.Rip))) return EXCEPTION_CONTINUE_SEARCH;
  LinuxSigaction action;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    action = g_actions[sig];
    if (action.handler <= kSigIgn) return EXCEPTION_CONTINUE_SEARCH;  // default or ignored: fatal
    if (action.sa_flags & kSaResethand) g_actions[sig].handler = kSigDfl;
  }
  ThreadSignals& t = self();
  SigSet saved = t.mask.load();
  if (saved & bit(sig)) return EXCEPTION_CONTINUE_SEARCH;  // a blocked synchronous fault kills
  // int3 has executed: Linux reports the address after it, in RIP.
  alignas(16) LinuxUcontext u{};
  to_linux(context, u);
  u.gregs[kTrapno] = sig == kSigSegv ? 14 : sig == kSigFpe ? 0 : sig == kSigIll ? 6 : sig == kSigTrap ? 3 : 0;
  if (sig == kSigSegv) u.gregs[kCr2] = int64_t(address);
  if (sig == kSigTrap) u.gregs[kRip] = int64_t(context.Rip) + 1;
  u.uc_sigmask = saved;
  LinuxSiginfo info{};
  info.si_signo = sig;
  info.si_code = code;
  std::memcpy(&info.si_pid, &address, 8);  // si_addr: the union's first field, at offset 16
  t.mask.store((saved | action.sa_mask | ((action.sa_flags & kSaNodefer) ? 0 : bit(sig))) & ~kUnblockable);
  elf::attach_thread();
  if (action.sa_flags & kSaSiginfo) {
    reinterpret_cast<void(AA_SYSV*)(int, LinuxSiginfo*, void*)>(action.handler)(sig, &info, &u);
  } else {
    reinterpret_cast<void(AA_SYSV*)(int)>(action.handler)(sig);
  }
  // rt_sigreturn: the mask and the registers the handler leaves.
  t.mask.store(u.uc_sigmask & ~kUnblockable);
  from_linux(u, context);
  return EXCEPTION_CONTINUE_EXECUTION;
}

void watch_library_faults() {
  static std::once_flag once;
  std::call_once(once, [] { AddVectoredExceptionHandler(0, on_library_fault); });
}

// sigaction: SIGKILL and SIGSTOP refuse a new action (EINVAL), as the kernel does.
int AA_SYSV bi_sigaction(int sig, const LinuxSigaction* act, LinuxSigaction* old) {
  if (sig < 1 || sig > kNsig) return fail(kEINVAL);
  if (act && (sig == kSigKill || sig == kSigStop)) return fail(kEINVAL);
  std::lock_guard<std::mutex> lock(g_lock);
  if (old) *old = g_actions[sig];
  if (act) {
    g_actions[sig] = *act;
    g_actions[sig].padding = 0;
    if (sig == kSigSegv || sig == kSigBus || sig == kSigFpe || sig == kSigIll || sig == kSigTrap) watch_library_faults();
  }
  return 0;
}
// signal (bsd_signal): sigaction with SA_RESTART, the previous handler returned (SIG_ERR -1).
uint64_t AA_SYSV bi_signal(int sig, uint64_t handler) {
  LinuxSigaction act{}, old{};
  act.handler = handler;
  act.sa_flags = 0x10000000;  // SA_RESTART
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
    return fail(1);  // EPERM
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
    std::lock_guard<std::mutex> guard(t.lock);
    for (auto& [sig, p] : t.pending) s |= bit(sig);
  }
  {
    std::lock_guard<std::mutex> guard(g_lock);
    for (auto& [sig, p] : process_pending()) s |= bit(sig);
  }
  *set = s;
  return 0;
}

// sigtimedwait: a pending signal of `set` taken (not handled) and returned, or EAGAIN at the
// timeout (null: no timeout).
int AA_SYSV bi_sigtimedwait(const SigSet* set, LinuxSiginfo* info, const int64_t* timeout) {
  if (!set) return fail(kEINVAL);
  ThreadSignals& t = self();
  auto take = [&](int& sig, Pending& p) {
    for (auto it = t.pending.begin(); it != t.pending.end(); ++it) {
      if (*set & bit(it->first)) {
        sig = it->first;
        p = it->second;
        t.pending.erase(it);
        return true;
      }
    }
    std::lock_guard<std::mutex> guard(g_lock);
    for (auto it = process_pending().begin(); it != process_pending().end(); ++it) {
      if (*set & bit(it->first)) {
        sig = it->first;
        p = it->second;
        process_pending().erase(it);
        return true;
      }
    }
    return false;
  };
  int sig = 0;
  Pending p;
  {
    std::unique_lock<std::mutex> guard(t.lock);
    if (timeout) {
      auto until = std::chrono::steady_clock::now() + std::chrono::seconds(timeout[0]) +
                   std::chrono::nanoseconds(timeout[1]);
      while (!take(sig, p)) {
        if (t.changed.wait_until(guard, until) == std::cv_status::timeout && !take(sig, p)) return fail(kEAGAIN);
        if (sig) break;
      }
    } else {
      while (!take(sig, p)) t.changed.wait_for(guard, std::chrono::milliseconds(50));
    }
  }
  if (info) {
    std::memset(info, 0, sizeof *info);
    info->si_signo = sig;
    info->si_code = p.code;
    info->si_pid = int32_t(GetCurrentProcessId());
    info->si_uid = uint32_t(process().uid);
    info->si_value = p.value;
  }
  return sig;
}
int AA_SYSV bi_sigwaitinfo(const SigSet* set, LinuxSiginfo* info) { return bi_sigtimedwait(set, info, nullptr); }
// sigwait: the signal through `sig`, the error returned (not errno).
int AA_SYSV bi_sigwait(const SigSet* set, int* sig) {
  int r = bi_sigtimedwait(set, nullptr, nullptr);
  if (r < 0) return error_number();
  *sig = r;
  return 0;
}

// sigsuspend: the mask replaced until a signal is handled, then restored; -1 with EINTR.
int AA_SYSV bi_sigsuspend(const SigSet* during) {
  if (!during) return fail(kEINVAL);
  ThreadSignals& t = self();
  SigSet saved = t.mask.load();
  t.mask.store(*during & ~kUnblockable);
  for (;;) {
    bool ready;
    {
      std::unique_lock<std::mutex> guard(t.lock);
      SigSet allowed = ~t.mask.load();
      auto any = [&] {
        for (auto& [sig, p] : t.pending) {
          if (allowed & bit(sig)) return true;
        }
        std::lock_guard<std::mutex> g(g_lock);
        for (auto& [sig, p] : process_pending()) {
          if (allowed & bit(sig)) return true;
        }
        return false;
      };
      ready = any();
      if (!ready) t.changed.wait_for(guard, std::chrono::milliseconds(50));
    }
    if (ready) break;
  }
  deliver_pending(t);
  t.mask.store(saved);
  return fail(kEINTR);
}

}  // namespace

// pthread_kill (pthread.cpp): a signal for the thread `tid`; the error returned.
int signal_thread(uint32_t tid, int sig) { return send(DWORD(tid), sig, kSiTkill, 0); }
int signal_thread(uint32_t tid, int sig, uint64_t value) { return send(DWORD(tid), sig, kSiQueue, value); }

// abort (core.cpp): SIGABRT's handler runs first, if one is installed and the thread does not
// block it, as bionic's abort raises it before ending the process.
void raise_abort() {
  ThreadSignals& t = self();
  uint64_t handler;
  {
    std::lock_guard<std::mutex> guard(g_lock);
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
  t["sigsuspend"] = addr(&bi_sigsuspend);
  t["sigsuspend64"] = addr(&bi_sigsuspend);
}

}  // namespace aa::bionic
