// The process and its threads as bionic reports them: ids, end of the process, prctl,
// scheduling (signals: signals.cpp). fork does not exist:
// __register_atfork accepts handlers that never run. exit and _exit end the whole process, as
// on Android, where it is the application's.
#include <windows.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "internal.h"

namespace aa::bionic {

std::optional<std::string> property_value(const std::string& key) {
  const auto& get = process().property;
  return get ? get(key) : std::nullopt;
}

// As the kernel checks a policy and its priority for an application.
int scheduling_error(int policy, int priority) {
  const bool real_time = policy == 1 || policy == 2;  // SCHED_FIFO, SCHED_RR
  if (!real_time && policy != 0 && policy != 3 && policy != 5) return kEINVAL;
  if (real_time ? priority < 1 || priority > 99 : priority != 0) return kEINVAL;
  return real_time ? kEPERM : 0;
}

namespace {

// Ends the process: _exit at once, exit after the exit handlers (__cxa_finalize) and stdio.
[[noreturn]] void AA_SYSV bi__exit(int status) {
  std::fflush(nullptr);
  TerminateProcess(GetCurrentProcess(), UINT(status & 0xff));
  for (;;) {
  }
}
[[noreturn]] void AA_SYSV bi_exit(int status) {
  run_exit_handlers();
  flush_streams();
  bi__exit(status);
}

// The arguments of a program the process runs (set_main_arguments), kept for its whole life.
std::vector<std::string>& main_arguments() {
  static auto* v = new std::vector<std::string>();
  return *v;
}

// __libc_fini (libc_init_common.cpp): the executable's DT_FINI_ARRAY as crtbegin hands it over,
// -1 first and a null terminator, its destructors called last to first.
void AA_SYSV bi_libc_fini(void* array) {
  using Dtor = void(AA_SYSV*)();
  auto* fini = static_cast<Dtor*>(array);
  const auto minus1 = reinterpret_cast<Dtor>(~uintptr_t(0));
  if (!fini || fini[0] != minus1) return;
  ++fini;
  size_t count = 0;
  while (fini[count]) ++count;
  while (count > 0) {
    Dtor d = fini[--count];
    if (d != minus1 && d) d();
  }
}

// __libc_init of a dynamic executable (libc_init_dynamic.cpp at android-17.0.0_r1), called by
// crtbegin's _start_main once the linker has run the executable's constructors: the destructors
// registered, then exit(main(argc, argv, envp)). The arguments are those set_main_arguments gave,
// not the kernel's block at `raw_args` (the host started the program, not execve), and envp is
// environ. structors: {preinit_array, init_array, fini_array}.
[[noreturn]] void AA_SYSV bi_libc_init(void*, void(AA_SYSV*)(), int(AA_SYSV* slingshot)(int, char**, char**),
                                       void* const* structors) {
  static std::vector<char*> argv;
  argv.clear();
  for (std::string& a : main_arguments()) argv.push_back(a.data());
  argv.push_back(nullptr);
  if (structors && structors[2]) add_exit_handler(&bi_libc_fini, structors[2]);
  bi_exit(slingshot(int(argv.size() - 1), argv.data(), current_environ()));
}

int AA_SYSV bi_register_atfork(void(AA_SYSV*)(), void(AA_SYSV*)(), void(AA_SYSV*)(), void*) { return 0; }
int AA_SYSV bi_pthread_atfork(void(AA_SYSV*)(), void(AA_SYSV*)(), void(AA_SYSV*)()) { return 0; }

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
int AA_SYSV bi_pthread_setschedprio(void*, int priority) { return priority == 0 ? 0 : kEINVAL; }
// The same for sched_setscheduler and its kin, by thread id (0: the caller).
int AA_SYSV bi_sched_setscheduler(int tid, int policy, const SchedParam* param) {
  if (tid < 0 || !param) return fail(kEINVAL);
  const int e = scheduling_error(policy & ~0x40000000 /* SCHED_RESET_ON_FORK */, param->sched_priority);
  return e ? fail(e) : 0;
}
int AA_SYSV bi_sched_getscheduler(int tid) { return tid < 0 ? fail(kEINVAL) : 0; }
int AA_SYSV bi_sched_setparam(int tid, const SchedParam* param) {
  return tid < 0 || !param || param->sched_priority != 0 ? fail(kEINVAL) : 0;
}
int AA_SYSV bi_sched_getparam(int tid, SchedParam* param) {
  if (tid < 0 || !param) return fail(kEINVAL);
  param->sched_priority = 0;
  return 0;
}
int AA_SYSV bi_sched_rr_get_interval(int tid, int64_t* interval) {  // a struct timespec
  if (tid < 0) return fail(kEINVAL);
  interval[0] = 0, interval[1] = 4000000;  // a tick of 250 Hz
  return 0;
}
// sched_getattr and sched_setattr: the same with the nice value, kept as setpriority's.
struct SchedAttr {
  uint32_t size, sched_policy;
  uint64_t sched_flags;
  int32_t sched_nice;
  uint32_t sched_priority;
  uint64_t sched_runtime, sched_deadline, sched_period;
  uint32_t sched_util_min, sched_util_max;
};
static_assert(sizeof(SchedAttr) == 56);
constexpr uint32_t kSchedAttrFirst = 48, kPageSize = 4096;  // SCHED_ATTR_SIZE_VER0
int AA_SYSV bi_getpriority(int which, unsigned who);
int AA_SYSV bi_setpriority(int which, unsigned who, int prio);
int AA_SYSV bi_sched_getattr(int tid, SchedAttr* out, unsigned size, unsigned flags) {
  if (!out || tid < 0 || size > kPageSize || size < kSchedAttrFirst || flags) return fail(kEINVAL);
  SchedAttr a{};
  a.size = std::min<uint32_t>(size, sizeof a);
  a.sched_nice = bi_getpriority(0, unsigned(tid));
  a.sched_util_max = 1024;
  std::memset(out, 0, size);
  std::memcpy(out, &a, a.size);
  return 0;
}
int AA_SYSV bi_sched_setattr(int tid, SchedAttr* in, unsigned flags) {
  if (!in || tid < 0 || flags) return fail(kEINVAL);
  const uint32_t size = in->size ? in->size : kSchedAttrFirst;
  const auto* bytes = reinterpret_cast<const uint8_t*>(in);
  if (size < kSchedAttrFirst || size > kPageSize ||
      std::any_of(bytes + std::min<size_t>(size, sizeof *in), bytes + size, [](uint8_t b) { return b != 0; })) {
    in->size = sizeof(SchedAttr);
    return fail(7);  // E2BIG
  }
  SchedAttr a{};
  std::memcpy(&a, in, std::min<size_t>(size, sizeof a));
  constexpr uint64_t kKeepPolicy = 8, kKeepParams = 0x10, kClampMin = 0x20, kClampMax = 0x40, kAll = 0x7f;
  if (a.sched_flags & ~kAll) return fail(kEINVAL);
  if ((a.sched_flags & (kClampMin | kClampMax)) && size < sizeof a) return fail(kEINVAL);
  if ((a.sched_flags & kClampMin && a.sched_util_min > 1024) || (a.sched_flags & kClampMax && a.sched_util_max > 1024)) {
    return fail(kEINVAL);
  }
  if (a.sched_flags & kKeepPolicy) a.sched_policy = 0;
  if (a.sched_policy == 6) return fail(kEPERM);  // SCHED_DEADLINE
  if (const int e = scheduling_error(int(a.sched_policy), int(a.sched_priority))) return fail(e);
  return a.sched_flags & kKeepParams ? 0 : bi_setpriority(0, unsigned(tid), a.sched_nice);
}
int AA_SYSV bi_sched_getcpu() { return int(GetCurrentProcessorNumber()); }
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
// nice: the caller's value changed by `increment`, and the new one.
int AA_SYSV bi_nice(int increment) {
  bi_setpriority(0, 0, std::clamp(increment, -40, 40) + bi_getpriority(0, 0));
  return bi_getpriority(0, 0);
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

int AA_SYSV bi_pthread_getaffinity_np(void* thread, size_t size, uint8_t* mask) {
  if (!thread) return kESRCH;
  if (!mask) return kEFAULT;
  return bi_sched_getaffinity(0, size, mask);
}
int AA_SYSV bi_pthread_setaffinity_np(void* thread, size_t size, const uint8_t* mask) {
  if (!thread) return kESRCH;
  if (!mask) return kEFAULT;
  return bi_sched_setaffinity(0, size, mask) ? kEINVAL : 0;
}
// CPU_ALLOC, CPU_FREE and CPU_COUNT: sets of 64-bit words.
void* AA_SYSV bi_sched_cpualloc(size_t count) { return allocate((count + 63) / 64 * 8); }
void AA_SYSV bi_sched_cpufree(void* set) { std::free(set); }
int AA_SYSV bi_sched_cpucount(size_t size, const uint64_t* set) {
  int count = 0;
  for (size_t i = 0; i < size / sizeof(*set); ++i) count += std::popcount(set[i]);
  return count;
}

// fork does not exist in an AnyAndroid process (one Windows process, ADR-003): ENOSYS. A process has
// children by posix_spawn (children.cpp).
int AA_SYSV bi_fork() { return fail(kENOSYS); }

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

const PropInfo* property_info(const std::string& name) {
  static std::mutex lock;
  static std::vector<std::unique_ptr<PropInfo>> infos;
  std::lock_guard<std::mutex> guard(lock);
  for (const auto& i : infos) if (i->name == name) return i.get();
  infos.push_back(std::make_unique<PropInfo>(PropInfo{name}));
  return infos.back().get();
}
const PropInfo* AA_SYSV bi_system_property_find(const char* name) {
  return name && property_value(name) ? property_info(name) : nullptr;
}
int AA_SYSV bi_system_property_foreach(void(AA_SYSV* callback)(const PropInfo*, void*), void* cookie) {
  if (!process().property_names) return 0;
  for (const std::string& name : process().property_names()) callback(property_info(name), cookie);
  return 0;
}
const PropInfo* AA_SYSV bi_system_property_find_nth(unsigned n) {
  if (!process().property_names) return nullptr;
  const std::vector<std::string> names = process().property_names();
  return n < names.size() ? property_info(names[n]) : nullptr;
}
int AA_SYSV bi_system_properties_init() { return 0; }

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
// reports none; without a timeout it never ends, as bionic's. Another serial is an old one: no wait.
bool AA_SYSV bi_system_property_wait(const PropInfo*, uint32_t old_serial, uint32_t* new_serial, const int64_t* timeout) {
  if (old_serial) {
    if (new_serial) *new_serial = 0;
    return true;
  }
  if (!timeout) {
    for (;;) Sleep(INFINITE);
  }
  int64_t ms = timeout[0] * 1000 + timeout[1] / 1000000;
  if (ms > 0) Sleep(DWORD(std::min<int64_t>(ms, 0x7fffffff)));
  if (new_serial) *new_serial = 0;
  return false;
}

uint32_t AA_SYSV bi_system_property_wait_any(uint32_t old_serial) {
  uint32_t serial = 0;
  bi_system_property_wait(nullptr, old_serial, &serial, nullptr);
  return serial;
}

// The name itself is kept, not a copy.
void AA_SYSV bi_setprogname(const char* name) {
  const char* slash = std::strrchr(name, '/');
  g_progname = slash ? slash + 1 : name;
}

int AA_SYSV bi_device_api_level() {
  const int level = std::atoi(property_value("ro.build.version.sdk").value_or("").c_str());
  return level > 0 ? level : -1;
}

// setsid: no sessions here: the process already leads its own (its pid).
int AA_SYSV bi_setsid() { return int(GetCurrentProcessId()); }

}  // namespace

void set_main_arguments(std::vector<std::string> argv) {
  main_arguments() = std::move(argv);
  if (!main_arguments().empty()) {
    const std::string& a0 = main_arguments()[0];
    set_program_name(std::string_view(a0).substr(a0.rfind('/') + 1));
  }
}

void set_program_name(std::string_view name) {
  size_t n = std::min(name.size(), sizeof(g_progname_buffer) - 1);
  std::memcpy(g_progname_buffer, name.data(), n);
  g_progname_buffer[n] = 0;
}

void exit_process(int status) { bi_exit(status); }
void end_process(int status) { bi__exit(status); }
const char* program_name() { return g_progname; }

void add_process(Table& t) {
  t["__system_property_set"] = addr(&bi_system_property_set);
  t["__system_property_wait"] = addr(&bi_system_property_wait);
  t["setsid"] = addr(&bi_setsid);
  t["sched_getattr"] = addr(&bi_sched_getattr);
  t["sched_setattr"] = addr(&bi_sched_setattr);
  t["__system_property_foreach"] = addr(&bi_system_property_foreach);
  t["__system_property_find_nth"] = addr(&bi_system_property_find_nth);
  t["__system_property_wait_any"] = addr(&bi_system_property_wait_any);
  t["__system_properties_init"] = t["__system_properties_zygote_reload"] = addr(&bi_system_properties_init);
  t["setprogname"] = addr(&bi_setprogname);
  t["android_get_device_api_level"] = addr(&bi_device_api_level);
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
  t["setpriority"] = addr(&bi_setpriority);
  t["uname"] = addr(&bi_uname);
  t["sched_setaffinity"] = addr(&bi_sched_setaffinity);
  t["fork"] = addr(&bi_fork);
  t["vfork"] = addr(&bi_fork);
  t["getpriority"] = addr(&bi_getpriority);
  t["nice"] = addr(&bi_nice);
  t["_exit"] = addr(&bi__exit);
  t["_Exit"] = addr(&bi__exit);
  t["exit"] = addr(&bi_exit);
  t["__libc_init"] = addr(&bi_libc_init);
  t["__register_atfork"] = addr(&bi_register_atfork);
  t["pthread_atfork"] = addr(&bi_pthread_atfork);
  t["prctl"] = addr(&bi_prctl);
  t["pthread_getschedparam"] = addr(&bi_pthread_getschedparam);
  t["pthread_setschedparam"] = addr(&bi_pthread_setschedparam);
  t["pthread_setschedprio"] = addr(&bi_pthread_setschedprio);
  t["pthread_getaffinity_np"] = addr(&bi_pthread_getaffinity_np);
  t["pthread_setaffinity_np"] = addr(&bi_pthread_setaffinity_np);
  t["sched_setscheduler"] = addr(&bi_sched_setscheduler);
  t["sched_getscheduler"] = addr(&bi_sched_getscheduler);
  t["sched_setparam"] = addr(&bi_sched_setparam);
  t["sched_getparam"] = addr(&bi_sched_getparam);
  t["sched_rr_get_interval"] = addr(&bi_sched_rr_get_interval);
  t["sched_getcpu"] = addr(&bi_sched_getcpu);
  t["__sched_cpualloc"] = addr(&bi_sched_cpualloc);
  t["__sched_cpufree"] = addr(&bi_sched_cpufree);
  t["__sched_cpucount"] = addr(&bi_sched_cpucount);
  t["sched_get_priority_max"] = addr(&bi_sched_get_priority_max);
  t["sched_get_priority_min"] = addr(&bi_sched_get_priority_min);
  t["sched_getaffinity"] = addr(&bi_sched_getaffinity);
  t["getuid"] = addr(&bi_getuid);
  t["geteuid"] = addr(&bi_getuid);
  t["getgid"] = addr(&bi_getgid);
  t["getegid"] = addr(&bi_getgid);
}

}  // namespace aa::bionic
