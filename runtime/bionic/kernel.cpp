// The system calls that say little here: the memory of the process as the kernel sees it (mincore, mlockall,
// process_vm_readv, sbrk), those of the machine's administrator, and those that Android's kernel lacks.
// An application's own seccomp filter ends it (SIGSYS) at the calls of SECCOMP_BLOCKLIST_APP.TXT: acct,
// adjtimex, clock_adjtime, chroot, klogctl, init_module, delete_module, swapon, swapoff, setdomainname,
// sethostname, reboot. Here they fail with EPERM, as the kernel answers without that filter. System V's
// message queues, semaphores and shared memory are not in Android's kernel (CONFIG_SYSVIPC): ENOSYS.
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "internal.h"

namespace aa::bionic {

namespace {

constexpr size_t kPage = 4096;
constexpr int64_t kFailed = -1;
size_t pages(size_t length) { return (length + kPage - 1) / kPage; }

// --- Memory ----------------------------------------------------------------------------------------

// Whether every page of a range is there; `see` is told of each run of pages that are.
template <typename F>
bool each_region(uintptr_t from, uintptr_t to, F see) {
  while (from < to) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<void*>(from), &info, sizeof info) || info.State != MEM_COMMIT) return false;
    const uintptr_t end = std::min(to, reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize);
    see(from, end, info);
    from = end;
  }
  return true;
}
bool readable(DWORD protect) { return !(protect & (PAGE_NOACCESS | PAGE_GUARD)) && protect != PAGE_EXECUTE; }
bool writable(DWORD protect) {
  return !(protect & PAGE_GUARD) &&
         (protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

// mincore: a byte for each page, its first bit for one in memory (a committed page counts as one).
int AA_SYSV bi_mincore(void* start, size_t length, uint8_t* out) {
  const auto from = reinterpret_cast<uintptr_t>(start);
  if (from % kPage) return fail(kEINVAL);
  if (!length) return 0;
  if (from + length < from) return fail(kENOMEM);
  if (!out) return fail(kEFAULT);
  if (!each_region(from, from + pages(length) * kPage, [](uintptr_t, uintptr_t, const auto&) {})) return fail(kENOMEM);
  std::memset(out, 1, pages(length));
  return 0;
}
// Nothing of an application's is locked in memory here, and nothing has to be: the calls check what they
// are given. MLOCK_ONFAULT 1; MCL_CURRENT 1, MCL_FUTURE 2, MCL_ONFAULT 4.
int AA_SYSV bi_mlock2(const void*, size_t, int flags) { return flags & ~1 ? fail(kEINVAL) : 0; }
int AA_SYSV bi_mlockall(int flags) { return !flags || flags & ~7 || flags == 4 ? fail(kEINVAL) : 0; }
int AA_SYSV bi_munlockall() { return 0; }
// mseal came with Linux 6.10; the kernel here is 6.6 (uname).
int AA_SYSV bi_mseal(void*, size_t, unsigned long long) { return fail(kENOSYS); }

int AA_SYSV bi_posix_madvise(void* address, size_t length, int advice) {
  if (advice == 4) return 0;  // POSIX_MADV_DONTNEED: madvise's would empty the pages
  const int saved = error_number();
  const auto advise = reinterpret_cast<int(AA_SYSV*)(void*, size_t, int)>(lookup("madvise"));
  const int e = advise(address, length, advice) == 0 ? 0 : error_number();
  set_errno(saved);
  return e;
}

// brk: a heap of the program's own, apart from malloc's: 64 MiB of addresses, made of memory as it grows.
constexpr size_t kBreakSize = size_t(64) << 20;
std::mutex g_break_lock;
uintptr_t g_break_start = 0, g_break = 0;
bool set_break(uintptr_t to) {  // under g_break_lock
  if (!g_break_start) return false;
  if (to < g_break_start || to > g_break_start + kBreakSize) return false;
  const auto up = [](uintptr_t p) { return (p + kPage - 1) & ~uintptr_t(kPage - 1); };
  const uintptr_t had = up(g_break), wants = up(to);
  if (wants > had && !VirtualAlloc(reinterpret_cast<void*>(had), wants - had, MEM_COMMIT, PAGE_READWRITE)) return false;
  if (wants < had) VirtualFree(reinterpret_cast<void*>(wants), had - wants, MEM_DECOMMIT);
  g_break = to;
  return true;
}
void start_break() {
  if (!g_break_start) {
    g_break_start = g_break = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, kBreakSize, MEM_RESERVE, PAGE_NOACCESS));
  }
}
int AA_SYSV bi_brk(void* end) {
  SignalsDeferred deferred;
  std::lock_guard<std::mutex> guard(g_break_lock);
  start_break();
  return set_break(reinterpret_cast<uintptr_t>(end)) ? 0 : fail(kENOMEM);
}
void* AA_SYSV bi_sbrk(int64_t increment) {
  SignalsDeferred deferred;
  std::lock_guard<std::mutex> guard(g_break_lock);
  start_break();
  const uintptr_t before = g_break;
  if (increment == 0 && before) return reinterpret_cast<void*>(before);
  if (!before || !set_break(before + uintptr_t(increment))) return set_errno(kENOMEM), reinterpret_cast<void*>(kFailed);
  return reinterpret_cast<void*>(before);
}

struct IoVec {
  uint8_t* base;
  size_t length;
};
bool ours(int pid) { return pid == int(GetCurrentProcessId()); }
bool good(const IoVec* v, size_t count) {
  size_t total = 0;
  for (size_t i = 0; i < count; ++i) {
    if (v[i].length > size_t(INT64_MAX) - total) return false;
    total += v[i].length;
  }
  return true;
}
// process_vm_readv and _writev between two parts of this process: up to the first range that is not all
// there with the access it takes. Another process of the application's: ESRCH, as one that is gone.
int64_t move(int pid, const IoVec* local, size_t locals, const IoVec* remote, size_t remotes, uint64_t flags, bool write) {
  if (flags || locals > 1024 || remotes > 1024 || !good(local, locals) || !good(remote, remotes)) return fail(kEINVAL);
  if (!ours(pid)) return fail(kESRCH);
  int64_t done = 0;
  size_t l = 0, at = 0;
  for (size_t r = 0; r < remotes; ++r) {
    const auto from = reinterpret_cast<uintptr_t>(remote[r].base);
    size_t there = 0;
    each_region(from, from + remote[r].length, [&](uintptr_t a, uintptr_t b, const MEMORY_BASIC_INFORMATION& info) {
      if (there == a - from && (write ? writable(info.Protect) : readable(info.Protect))) there = b - from;
    });
    for (size_t offset = 0; offset < there;) {
      while (l < locals && at == local[l].length) ++l, at = 0;
      if (l == locals) return done;
      const size_t n = std::min(there - offset, local[l].length - at);
      if (write) std::memmove(remote[r].base + offset, local[l].base + at, n);
      else std::memmove(local[l].base + at, remote[r].base + offset, n);
      offset += n, at += n, done += int64_t(n);
    }
    if (there < remote[r].length) return done ? done : fail(kEFAULT);
  }
  return done;
}
int64_t AA_SYSV bi_process_vm_readv(int pid, const IoVec* l, uint64_t ln, const IoVec* r, uint64_t rn, uint64_t flags) {
  return move(pid, l, ln, r, rn, flags, false);
}
int64_t AA_SYSV bi_process_vm_writev(int pid, const IoVec* l, uint64_t ln, const IoVec* r, uint64_t rn, uint64_t flags) {
  return move(pid, l, ln, r, rn, flags, true);
}

// process_madvise: for an application, only its errors before the capability it lacks (CAP_SYS_NICE).
int64_t AA_SYSV bi_process_madvise(int pidfd, const IoVec* v, uint64_t count, int advice, unsigned flags) {
  if (flags || count > 1024 || !good(v, count)) return fail(kEINVAL);
  if (process_of_pidfd(pidfd) < 0) return fail(kEBADF);
  const bool known = advice == 3 || advice == 20 || advice == 21 || advice == 25;  // WILLNEED, COLD, PAGEOUT, COLLAPSE
  return fail(known ? kEPERM : kEINVAL);
}

// --- Processes ---------------------------------------------------------------------------------------

// There is no second process to make (fork: ENOSYS): the arguments are checked as clone.cpp does.
int AA_SYSV bi_clone(int(AA_SYSV* fn)(void*), void* stack, int, void*, ...) { return fail(fn && !stack ? kEINVAL : kENOSYS); }
int AA_SYSV bi_clone3(const uint64_t* args, size_t, int(AA_SYSV* fn)(void*), void*) {
  if (!args) return fail(kEINVAL);
  const uint64_t flags = args[0], stack = args[5];  // struct clone_args
  return fail((flags & 0x100 /* CLONE_VM */ && !fn) || !fn != !stack ? kEINVAL : kENOSYS);
}
int AA_SYSV bi_no_fork() { return fail(kENOSYS); }
int AA_SYSV bi_daemon(int, int) { return fail(kENOSYS); }  // daemon.c: fork's failure

// unshare: what threads share here stays shared; the namespaces are the administrator's, and those of
// users and process ids are not in Android's kernel.
int AA_SYSV bi_unshare(int flags) {
  constexpr int kFs = 0x200, kFiles = 0x400, kNewNs = 0x20000, kSysvSem = 0x40000, kNewCgroup = 0x2000000,
                kNewUts = 0x4000000, kNewIpc = 0x8000000, kNewUser = 0x10000000, kNewPid = 0x20000000,
                kNewNet = 0x40000000;
  constexpr int kNamespaces = kNewNs | kNewCgroup | kNewUts | kNewNet;
  if (flags & ~(kFs | kFiles | kSysvSem | kNamespaces) || flags & (kNewIpc | kNewUser | kNewPid)) return fail(kEINVAL);
  return flags & kNamespaces ? fail(kEPERM) : flags & kFiles ? fail(kENOMEM) : 0;
}
int AA_SYSV bi_setns(int fd, int) {
  return on_vfs(-1, [&](vfs::Vfs& v) -> int {
    if (fd > 2) (void)v.open_file(fd);  // EBADF
    throw vfs::VfsError{kEINVAL, "setns"};
  });
}

// The capabilities of an application: none (struct __user_cap_header_struct: version, pid; the data: an
// effective, a permitted and an inheritable set, twice from version 2 on).
constexpr uint32_t kCap1 = 0x19980330, kCap2 = 0x20071026, kCap3 = 0x20080522;
int cap_sets(uint32_t* header) {
  if (*header == kCap1) return 1;
  if (*header == kCap2 || *header == kCap3) return 2;
  *header = kCap3;
  return 0;
}
int AA_SYSV bi_capget(uint32_t* header, uint32_t* data) {
  if (!header) return fail(kEFAULT);
  const int sets = cap_sets(header);
  if (!sets) return data ? fail(kEINVAL) : 0;
  const int pid = int(header[1]);
  if (pid < 0) return fail(kEINVAL);
  if (pid != 0 && !ours(pid) && cpu_clock_nanos(int(~uint32_t(pid) << 3 | 6)) < 0) return fail(kESRCH);
  if (data) std::memset(data, 0, size_t(sets) * 12);
  return 0;
}
int AA_SYSV bi_capset(uint32_t* header, const uint32_t* data) {
  if (!header) return fail(kEFAULT);
  const int sets = cap_sets(header);
  if (!sets) return fail(kEINVAL);
  if (header[1] != 0 && !ours(int(header[1])) && header[1] != GetCurrentThreadId()) return fail(kEPERM);
  if (!data) return fail(kEFAULT);
  return std::any_of(data, data + sets * 3, [](uint32_t bits) { return bits != 0; }) ? fail(kEPERM) : 0;
}

// ptrace: PTRACE_TRACEME (0) would make zygote the tracer, which Android's policy refuses (no process
// ptrace from zygote to appdomain in plat_sepolicy.cil); a thread cannot attach to its own process, and
// nothing else is there to be traced.
int64_t AA_SYSV bi_ptrace(int request, int pid, ...) {
  if (request == 0) return fail(kEACCES);
  const bool attach = request == 16 || request == 0x4206;  // PTRACE_ATTACH, PTRACE_SEIZE
  return fail(attach && (ours(pid) || cpu_clock_nanos(int(~uint32_t(pid) << 3 | 6)) >= 0) ? kEPERM : kESRCH);
}

// --- The machine ---------------------------------------------------------------------------------------

// Every argument is an integer or a pointer, and none is looked at.
int AA_SYSV bi_not_permitted() { return fail(kEPERM); }
int64_t AA_SYSV bi_no_system_v() { return fail(kENOSYS); }

int AA_SYSV bi_getdomainname(char* name, size_t length) {  // getdomainname.cpp, of uname's domainname
  static constexpr char kNone[] = "(none)";
  if (length < sizeof kNone) return fail(kEINVAL);
  std::memcpy(name, kNone, sizeof kNone);
  return 0;
}

}  // namespace

void add_kernel(Table& t) {
  t["mincore"] = addr(&bi_mincore);
  t["mlock2"] = addr(&bi_mlock2);
  t["mlockall"] = addr(&bi_mlockall);
  t["munlockall"] = addr(&bi_munlockall);
  t["mseal"] = addr(&bi_mseal);
  t["posix_madvise"] = addr(&bi_posix_madvise);
  t["brk"] = addr(&bi_brk);
  t["sbrk"] = addr(&bi_sbrk);
  t["process_vm_readv"] = addr(&bi_process_vm_readv);
  t["process_vm_writev"] = addr(&bi_process_vm_writev);
  t["process_madvise"] = addr(&bi_process_madvise);
  t["clone"] = addr(&bi_clone);
  t["clone3"] = addr(&bi_clone3);
  t["_Fork"] = addr(&bi_no_fork);
  t["daemon"] = addr(&bi_daemon);
  t["unshare"] = addr(&bi_unshare);
  t["setns"] = addr(&bi_setns);
  t["capget"] = addr(&bi_capget);
  t["capset"] = addr(&bi_capset);
  t["ptrace"] = addr(&bi_ptrace);
  t["getdomainname"] = addr(&bi_getdomainname);
  for (const char* name : {"acct", "adjtimex", "clock_adjtime", "chroot", "klogctl", "init_module", "delete_module", "swapon",
                           "swapoff", "setdomainname", "sethostname", "reboot", "quotactl"}) {
    t[name] = addr(&bi_not_permitted);
  }
  for (const char* name : {"msgctl", "msgget", "msgrcv", "msgsnd", "semctl", "semget", "semop", "semtimedop", "shmat",
                           "shmctl", "shmdt", "shmget"}) {
    t[name] = addr(&bi_no_system_v);
  }
}

}  // namespace aa::bionic
