// The process and its threads as bionic reports them: ids, end of the process, prctl,
// scheduling, signal sets and masks.
//
// Signals are not delivered (G4: no signal is raised in an AnyAndroid process): a thread's
// mask is kept and read back, as sigprocmask and pthread_sigmask would. fork does not exist:
// __register_atfork accepts handlers that never run. exit and _exit end the whole process, as
// on Android, where it is the application's.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "internal.h"

namespace aa::bionic {

namespace {

// bionic x86_64: sigset_t is an unsigned long, one bit per signal 1 to 64 (bit sig - 1).
using SigSet = uint64_t;
constexpr int kNsig = 64;
thread_local SigSet t_mask = 0;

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
  *set |= SigSet(1) << (sig - 1);
  return 0;
}
int AA_SYSV bi_sigdelset(SigSet* set, int sig) {
  if (!set || sig < 1 || sig > kNsig) return fail(kEINVAL);
  *set &= ~(SigSet(1) << (sig - 1));
  return 0;
}
int AA_SYSV bi_sigismember(const SigSet* set, int sig) {
  if (!set || sig < 1 || sig > kNsig) return fail(kEINVAL);
  return (*set >> (sig - 1)) & 1 ? 1 : 0;
}
// SIG_BLOCK 0, SIG_UNBLOCK 1, SIG_SETMASK 2 (asm-generic). SIGKILL (9) and SIGSTOP (19) are never
// blocked, as the kernel ignores them in a mask.
int mask(int how, const SigSet* set, SigSet* old) {
  if (old) *old = t_mask;
  if (!set) return 0;
  SigSet unblockable = (SigSet(1) << (9 - 1)) | (SigSet(1) << (19 - 1));
  switch (how) {
    case 0: t_mask |= *set; break;
    case 1: t_mask &= ~*set; break;
    case 2: t_mask = *set; break;
    default: return kEINVAL;
  }
  t_mask &= ~unblockable;
  return 0;
}
int AA_SYSV bi_pthread_sigmask(int how, const SigSet* set, SigSet* old) { return mask(how, set, old); }

// sigaction (bionic's LP64 struct sigaction: int sa_flags, the handler, sa_mask, sa_restorer;
// 32 bytes): the disposition of each signal is kept and read back, never used, as no signal is
// delivered. SIGKILL and SIGSTOP refuse a new one (EINVAL), as the kernel does.
struct LinuxSigaction {
  int32_t sa_flags;
  int32_t padding;
  uint64_t handler;
  SigSet sa_mask;
  uint64_t sa_restorer;
};
static_assert(sizeof(LinuxSigaction) == 32);
std::mutex g_sigaction_lock;
LinuxSigaction g_actions[kNsig + 1] = {};
int AA_SYSV bi_sigaction(int sig, const LinuxSigaction* act, LinuxSigaction* old) {
  if (sig < 1 || sig > kNsig) return fail(kEINVAL);
  if (act && (sig == 9 || sig == 19)) return fail(kEINVAL);
  std::lock_guard<std::mutex> lock(g_sigaction_lock);
  if (old) *old = g_actions[sig];
  if (act) {
    g_actions[sig] = *act;
    g_actions[sig].padding = 0;
  }
  return 0;
}
int AA_SYSV bi_sigprocmask(int how, const SigSet* set, SigSet* old) {
  int e = mask(how, set, old);
  return e ? fail(e) : 0;
}

// Ends the process: _exit at once, exit after the exit handlers (__cxa_finalize) and stdio.
[[noreturn]] void AA_SYSV bi__exit(int status) {
  std::fflush(nullptr);
  TerminateProcess(GetCurrentProcess(), UINT(status & 0xff));
  for (;;) {
  }
}
[[noreturn]] void AA_SYSV bi_exit(int status) {
  run_exit_handlers();
  bi__exit(status);
}

int AA_SYSV bi_register_atfork(void(AA_SYSV*)(), void(AA_SYSV*)(), void(AA_SYSV*)(), void*) { return 0; }

// prctl (linux/prctl.h): the thread's name (PR_SET_NAME, PR_GET_NAME, 16 bytes with the NUL),
// options that only report or restrict and change nothing here; others EINVAL.
int AA_SYSV bi_prctl(int option, ...) {
  AA_SYSV_VA_START(ap, option);
  uint64_t arg2 = va_next_gp(AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  switch (option) {
    case 15: {  // PR_SET_NAME
      const char* name = reinterpret_cast<const char*>(arg2);
      if (!name) return fail(kEFAULT);
      std::string n(name, strnlen(name, 15));
      std::wstring w(n.begin(), n.end());
      SetThreadDescription(GetCurrentThread(), w.c_str());
      return 0;
    }
    case 16: {  // PR_GET_NAME
      char* out = reinterpret_cast<char*>(arg2);
      if (!out) return fail(kEFAULT);
      PWSTR w = nullptr;
      std::string n;
      if (SUCCEEDED(GetThreadDescription(GetCurrentThread(), &w)) && w) {
        for (const wchar_t* p = w; *p && n.size() < 15; ++p) n.push_back(char(*p < 0x80 ? *p : '?'));
        LocalFree(w);
      }
      std::memset(out, 0, 16);
      std::memcpy(out, n.data(), n.size());
      return 0;
    }
    case 3:  // PR_GET_DUMPABLE
      return 1;
    case 4:           // PR_SET_DUMPABLE
    case 1:           // PR_SET_PDEATHSIG
    case 29:          // PR_SET_TIMERSLACK
    case 38:          // PR_SET_NO_NEW_PRIVS
    case 0x53564d41:  // PR_SET_VMA (names of anonymous mappings)
      return 0;
    case 39:  // PR_GET_NO_NEW_PRIVS
      return 0;
    default:
      return fail(kEINVAL);
  }
}

// Scheduling: every thread is SCHED_OTHER (0) at priority 0; the real-time policies, which need
// CAP_SYS_NICE, are refused (EPERM) as for an application.
struct SchedParam {
  int sched_priority;
};
int AA_SYSV bi_pthread_getschedparam(void*, int* policy, SchedParam* param) {
  if (policy) *policy = 0;
  if (param) param->sched_priority = 0;
  return 0;
}
int AA_SYSV bi_pthread_setschedparam(void*, int policy, const SchedParam* param) {
  if (policy != 0 && policy != 3 && policy != 5) return kEPERM;  // SCHED_OTHER, BATCH, IDLE
  return param && param->sched_priority != 0 ? kEINVAL : 0;
}
int AA_SYSV bi_sched_get_priority_max(int policy) { return policy == 1 || policy == 2 ? 99 : 0; }
int AA_SYSV bi_sched_get_priority_min(int policy) { return policy == 1 || policy == 2 ? 1 : 0; }
// sched_getaffinity: every processor of the host (bit per CPU), as many as the mask holds.
int AA_SYSV bi_sched_getaffinity(int, size_t size, uint8_t* mask) {
  if (!mask) return fail(kEFAULT);
  std::memset(mask, 0, size);
  DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  for (DWORD i = 0; i < n && i / 8 < size; ++i) mask[i / 8] |= uint8_t(1u << (i % 8));
  return 0;
}

// setpriority/getpriority (PRIO_PROCESS 0, PRIO_PGRP 1, PRIO_USER 2): the nice value of each
// thread or process id is kept (-20 to 19, clamped as the kernel does) and read back; Windows'
// scheduling is not changed. Every value is accepted (no RLIMIT_NICE or CAP_SYS_NICE check).
std::mutex g_nice_lock;
std::map<std::pair<int, int>, int>& nice_values() {
  static std::map<std::pair<int, int>, int> m;
  return m;
}
int AA_SYSV bi_setpriority(int which, unsigned who, int prio) {
  if (which < 0 || which > 2) return fail(kEINVAL);
  std::lock_guard<std::mutex> lock(g_nice_lock);
  nice_values()[{which, int(who)}] = std::clamp(prio, -20, 19);
  return 0;
}
int AA_SYSV bi_getpriority(int which, unsigned who) {
  if (which < 0 || which > 2) return fail(kEINVAL);
  std::lock_guard<std::mutex> lock(g_nice_lock);
  auto it = nice_values().find({which, int(who)});
  return it == nice_values().end() ? 0 : it->second;
}

// uname: the values the libcore's Os.uname gives (framework-bridge/libcore_natives.cpp); bionic's
// struct utsname is six fields of 65 bytes. The domain name is the kernel's "(none)".
int AA_SYSV bi_uname(char (*out)[65]) {
  if (!out) return fail(kEFAULT);
  const char* fields[6] = {"Linux", "localhost", "6.6.0-anyandroid", "#1 SMP PREEMPT AnyAndroid", "x86_64", "(none)"};
  for (int i = 0; i < 6; ++i) {
    std::memset(out[i], 0, 65);
    std::memcpy(out[i], fields[i], std::strlen(fields[i]));
  }
  return 0;
}

// sched_setaffinity: a mask naming no processor of the machine is refused (EINVAL); another is
// accepted without changing Windows' scheduling.
int AA_SYSV bi_sched_setaffinity(int, size_t size, const uint8_t* mask) {
  if (!mask) return fail(kEFAULT);
  DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  for (DWORD i = 0; i < n && i / 8 < size; ++i) {
    if (mask[i / 8] & (1u << (i % 8))) return 0;
  }
  return fail(kEINVAL);
}

// fork does not exist in an AnyAndroid process (one Windows process, ADR-003): ENOSYS. waitpid
// then has no child to wait for: ECHILD.
int AA_SYSV bi_fork() { return fail(kENOSYS); }
int AA_SYSV bi_waitpid(int, int*, int) { return fail(10 /* ECHILD */); }

// The application's uid and gid (its own group), as Process::uid.
unsigned AA_SYSV bi_getuid() { return unsigned(process().uid); }
unsigned AA_SYSV bi_getgid() { return unsigned(process().uid); }

// Resource limits (struct rlimit: two 64-bit rlim_t), those of an application on Android: an
// 8 MiB main stack, 32768 descriptors, no core file, the rest unlimited. setrlimit and prlimit
// change nothing the host enforces: they are accepted as a process may lower its limits.
struct RLimit {
  uint64_t cur, max;
};
constexpr uint64_t kRlimInfinity = ~uint64_t(0);
bool limit_of(int resource, RLimit* out) {
  if (resource < 0 || resource > 15) return false;
  switch (resource) {
    case 3: *out = {8u << 20, kRlimInfinity}; break;  // RLIMIT_STACK
    case 4: *out = {0, kRlimInfinity}; break;           // RLIMIT_CORE
    case 7: *out = {32768, 32768}; break;               // RLIMIT_NOFILE
    default: *out = {kRlimInfinity, kRlimInfinity}; break;
  }
  return true;
}
int AA_SYSV bi_getrlimit(int resource, RLimit* limit) {
  if (!limit) return fail(kEFAULT);
  if (!limit_of(resource, limit)) return fail(kEINVAL);
  return 0;
}
int AA_SYSV bi_setrlimit(int resource, const RLimit* limit) {
  RLimit current;
  if (!limit) return fail(kEFAULT);
  if (!limit_of(resource, &current) || limit->cur > limit->max) return fail(kEINVAL);
  return 0;
}
int AA_SYSV bi_prlimit(int pid, int resource, const RLimit* new_limit, RLimit* old_limit) {
  if (pid != 0 && pid != int(GetCurrentProcessId())) return fail(kESRCH);
  RLimit current;
  if (!limit_of(resource, &current)) return fail(kEINVAL);
  if (new_limit && new_limit->cur > new_limit->max) return fail(kEINVAL);
  if (old_limit) *old_limit = current;
  return 0;
}

// __progname: points into a buffer the process name is copied to (bionic's argv[0] basename).
char g_progname_buffer[128] = "app_process64";
const char* g_progname = g_progname_buffer;
const char* AA_SYSV bi_getprogname() { return g_progname; }

// --- System properties (sys/system_properties.h) ------------------------------------------------
// A prop_info is opaque to callers: here the key it names, kept for the process's life (as the
// property area's entries are); its value is read when asked, from the process's properties.
struct PropInfo {
  std::string name;
};

constexpr size_t kPropValueMax = 92;  // PROP_VALUE_MAX, terminator included

std::optional<std::string> property_value(const std::string& key) {
  const auto& get = process().property;
  return get ? get(key) : std::nullopt;
}

const PropInfo* AA_SYSV bi_system_property_find(const char* name) {
  if (!name || !property_value(name)) return nullptr;
  static std::mutex lock;
  static std::vector<std::unique_ptr<PropInfo>> infos;
  std::lock_guard<std::mutex> guard(lock);
  for (const auto& i : infos) if (i->name == name) return i.get();
  infos.push_back(std::make_unique<PropInfo>(PropInfo{name}));
  return infos.back().get();
}

// The value copied into a PROP_VALUE_MAX buffer, its length returned (0: unset or empty).
int copy_value(const std::optional<std::string>& v, char* value) {
  if (!value) return 0;
  std::string text = v.value_or("");
  if (text.size() >= kPropValueMax) text.resize(kPropValueMax - 1);
  std::memcpy(value, text.c_str(), text.size() + 1);
  return int(text.size());
}

int AA_SYSV bi_system_property_get(const char* name, char* value) {
  return copy_value(name ? property_value(name) : std::nullopt, value);
}

int AA_SYSV bi_system_property_read(const PropInfo* pi, char* name, char* value) {
  if (!pi) return 0;
  if (name) {
    size_t n = std::min(pi->name.size(), size_t(31));  // PROP_NAME_MAX, terminator included
    std::memcpy(name, pi->name.c_str(), n);
    name[n] = 0;
  }
  return copy_value(property_value(pi->name), value);
}

void AA_SYSV bi_system_property_read_callback(const PropInfo* pi,
                                              void(AA_SYSV* callback)(void*, const char*, const char*, uint32_t),
                                              void* cookie) {
  if (!pi || !callback) return;
  std::string v = property_value(pi->name).value_or("");
  callback(cookie, pi->name.c_str(), v.c_str(), 0);  // serial 0: never changes
}

uint32_t AA_SYSV bi_system_property_serial(const PropInfo*) { return 0; }
uint32_t AA_SYSV bi_system_property_area_serial() { return 0; }

// __system_property_set: the properties are the process's own, read-only here, as for an
// application without the right to set them (the property service refuses: -1).
int AA_SYSV bi_system_property_set(const char*, const char*) { return -1; }

// __system_property_wait: the serial never changes here (0), so the wait lasts its timeout and
// reports none; without a timeout it never ends, as bionic's.
bool AA_SYSV bi_system_property_wait(const PropInfo*, uint32_t, uint32_t* new_serial, const int64_t* timeout) {
  if (!timeout) {
    for (;;) Sleep(INFINITE);
  }
  int64_t ms = timeout[0] * 1000 + timeout[1] / 1000000;
  if (ms > 0) Sleep(DWORD(std::min<int64_t>(ms, 0x7fffffff)));
  if (new_serial) *new_serial = 0;
  return false;
}

// setsid: no sessions here: the process already leads its own (its pid).
int AA_SYSV bi_setsid() { return int(GetCurrentProcessId()); }

// posix_spawn: no process of the application's own making (fork, exec): ENOSYS, returned as
// the error (not -1); the file actions are kept nowhere.
int AA_SYSV bi_posix_spawn(int*, const char*, const void*, const void*, char* const*, char* const*) { return 38; }
int AA_SYSV bi_spawn_file_actions_init(void*) { return 0; }
int AA_SYSV bi_spawn_file_actions_destroy(void*) { return 0; }
int AA_SYSV bi_spawn_file_actions_addclose(void*, int) { return 0; }

}  // namespace

void set_program_name(std::string_view name) {
  size_t n = std::min(name.size(), sizeof(g_progname_buffer) - 1);
  std::memcpy(g_progname_buffer, name.data(), n);
  g_progname_buffer[n] = 0;
}

void add_process(Table& t) {
  t["__system_property_set"] = addr(&bi_system_property_set);
  t["__system_property_wait"] = addr(&bi_system_property_wait);
  t["setsid"] = addr(&bi_setsid);
  t["posix_spawn"] = addr(&bi_posix_spawn);
  t["posix_spawnp"] = addr(&bi_posix_spawn);
  t["posix_spawn_file_actions_init"] = addr(&bi_spawn_file_actions_init);
  t["posix_spawn_file_actions_destroy"] = addr(&bi_spawn_file_actions_destroy);
  t["posix_spawn_file_actions_addclose"] = addr(&bi_spawn_file_actions_addclose);
  t["__system_property_find"] = addr(&bi_system_property_find);
  t["__system_property_get"] = addr(&bi_system_property_get);
  t["__system_property_read"] = addr(&bi_system_property_read);
  t["__system_property_read_callback"] = addr(&bi_system_property_read_callback);
  t["__system_property_serial"] = addr(&bi_system_property_serial);
  t["__system_property_area_serial"] = addr(&bi_system_property_area_serial);
  t["__progname"] = &g_progname;
  t["getprogname"] = addr(&bi_getprogname);
  t["getrlimit"] = addr(&bi_getrlimit);
  t["getrlimit64"] = addr(&bi_getrlimit);
  t["setrlimit"] = addr(&bi_setrlimit);
  t["setrlimit64"] = addr(&bi_setrlimit);
  t["prlimit"] = addr(&bi_prlimit);
  t["prlimit64"] = addr(&bi_prlimit);
  t["sigemptyset"] = addr(&bi_sigemptyset);
  t["sigfillset"] = addr(&bi_sigfillset);
  t["sigaddset"] = addr(&bi_sigaddset);
  t["sigdelset"] = addr(&bi_sigdelset);
  t["sigismember"] = addr(&bi_sigismember);
  t["pthread_sigmask"] = addr(&bi_pthread_sigmask);
  t["sigprocmask"] = addr(&bi_sigprocmask);
  t["sigaction"] = addr(&bi_sigaction);
  t["sigaction64"] = addr(&bi_sigaction);
  t["setpriority"] = addr(&bi_setpriority);
  t["uname"] = addr(&bi_uname);
  t["sched_setaffinity"] = addr(&bi_sched_setaffinity);
  t["fork"] = addr(&bi_fork);
  t["vfork"] = addr(&bi_fork);
  t["waitpid"] = addr(&bi_waitpid);
  t["getpriority"] = addr(&bi_getpriority);
  t["_exit"] = addr(&bi__exit);
  t["_Exit"] = addr(&bi__exit);
  t["exit"] = addr(&bi_exit);
  t["__register_atfork"] = addr(&bi_register_atfork);
  t["prctl"] = addr(&bi_prctl);
  t["pthread_getschedparam"] = addr(&bi_pthread_getschedparam);
  t["pthread_setschedparam"] = addr(&bi_pthread_setschedparam);
  t["sched_get_priority_max"] = addr(&bi_sched_get_priority_max);
  t["sched_get_priority_min"] = addr(&bi_sched_get_priority_min);
  t["sched_getaffinity"] = addr(&bi_sched_getaffinity);
  t["getuid"] = addr(&bi_getuid);
  t["geteuid"] = addr(&bi_getuid);
  t["getgid"] = addr(&bi_getgid);
  t["getegid"] = addr(&bi_getgid);
}

}  // namespace aa::bionic
