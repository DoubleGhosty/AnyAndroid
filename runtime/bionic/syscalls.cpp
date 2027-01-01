// System calls made without their libc function: syscall(), and SVC #0 of the AArch64 code
// (arm64/guest_abi.cpp). Most of libc's functions are the bare call (libc/SYSCALLS.TXT at
// android-17.0.0_r1, which says which): the table gives their numbers on both architectures. The others,
// whose form differs from libc's, are below it. Not there: ENOSYS, as a kernel without that call answers
// (clone, exit of one thread, getdents64, kernel timers, membarrier, rseq, io_uring...).
#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string_view>
#include <utility>

#include "bionic/bionic.h"
#include "bionic/internal.h"
#include "bionic/waits.h"
#include "common/clock.h"

namespace aa::bionic {

namespace {

enum class Result : uint8_t { kInt, kLong, kNone };
struct Call {
  const char* function;
  int16_t x86_64, arm64;  // -1: no such call
  Result result = Result::kInt;
};
constexpr Result kLong = Result::kLong, kNone = Result::kNone;

constexpr Call kCalls[] = {
    // Files.
    {"read", 0, 63, kLong}, {"write", 1, 64, kLong}, {"open", 2, -1}, {"close", 3, 57}, {"stat64", 4, -1}, {"fstat64", 5, 80},
    {"lstat64", 6, -1}, {"lseek", 8, 62, kLong}, {"ioctl", 16, 29}, {"pread64", 17, 67, kLong}, {"pwrite64", 18, 68, kLong},
    {"readv", 19, 65, kLong}, {"writev", 20, 66, kLong}, {"access", 21, -1}, {"pipe", 22, -1}, {"dup", 32, 23}, {"dup2", 33, -1},
    {"sendfile", 40, 71, kLong}, {"fcntl", 72, 25}, {"flock", 73, 32}, {"fsync", 74, 82}, {"fdatasync", 75, 83},
    {"truncate", 76, 45}, {"ftruncate", 77, 46}, {"chdir", 80, 49}, {"fchdir", 81, 50}, {"rename", 82, -1}, {"mkdir", 83, -1},
    {"rmdir", 84, -1}, {"creat", 85, -1}, {"link", 86, -1}, {"unlink", 87, -1}, {"symlink", 88, -1}, {"readlink", 89, -1, kLong},
    {"chmod", 90, -1}, {"fchmod", 91, 52}, {"chown", 92, -1}, {"fchown", 93, 55}, {"lchown", 94, -1}, {"umask", 95, 166},
    {"utime", 132, -1}, {"mknod", 133, -1}, {"statfs", 137, 43}, {"fstatfs", 138, 44}, {"sync", 162, 81, kNone},
    {"mount", 165, 40}, {"umount2", 166, 39}, {"readahead", 187, 213, kLong}, {"setxattr", 188, 5}, {"lsetxattr", 189, 6},
    {"fsetxattr", 190, 7}, {"getxattr", 191, 8, kLong}, {"lgetxattr", 192, 9, kLong}, {"fgetxattr", 193, 10, kLong},
    {"listxattr", 194, 11, kLong}, {"llistxattr", 195, 12, kLong}, {"flistxattr", 196, 13, kLong}, {"removexattr", 197, 14},
    {"lremovexattr", 198, 15}, {"fremovexattr", 199, 16}, {"utimes", 235, -1}, {"openat", 257, 56}, {"mkdirat", 258, 34},
    {"mknodat", 259, 33}, {"fchownat", 260, 54}, {"futimesat", 261, -1}, {"fstatat64", 262, 79}, {"unlinkat", 263, 35},
    {"linkat", 265, 37}, {"symlinkat", 266, 36}, {"readlinkat", 267, 78, kLong}, {"splice", 275, 76, kLong},
    {"tee", 276, 77, kLong}, {"vmsplice", 278, 75, kLong}, {"utimensat", 280, 88}, {"fallocate", 285, 47}, {"dup3", 292, 24},
    {"pipe2", 293, 59}, {"syncfs", 306, 267}, {"renameat2", 316, 276}, {"memfd_create", 319, 279},
    {"copy_file_range", 326, 285, kLong}, {"statx", 332, 291}, {"close_range", 436, 436},
    // Memory.
    {"mmap", 9, 222, kLong}, {"mprotect", 10, 226}, {"munmap", 11, 215}, {"mremap", 25, 216, kLong}, {"msync", 26, 227},
    {"mincore", 27, 232}, {"madvise", 28, 233}, {"mlock", 149, 228}, {"munlock", 150, 229}, {"mlockall", 151, 230},
    {"munlockall", 152, 231}, {"process_vm_readv", 310, 270, kLong}, {"process_vm_writev", 311, 271, kLong}, {"mlock2", 325, 284},
    {"process_madvise", 440, 440, kLong}, {"mseal", 462, 462},
    // Waits.
    {"poll", 7, -1}, {"select", 23, -1}, {"epoll_create", 213, -1}, {"epoll_wait", 232, -1}, {"epoll_ctl", 233, 21},
    {"inotify_init", 253, -1}, {"inotify_add_watch", 254, 27}, {"inotify_rm_watch", 255, 28}, {"ppoll64", 271, 73},
    {"epoll_pwait64", 281, 22}, {"timerfd_create", 283, 85}, {"eventfd", 284, -1}, {"timerfd_settime", 286, 86},
    {"timerfd_gettime", 287, 87}, {"eventfd", 290, 19}, {"epoll_create1", 291, 20}, {"inotify_init1", 294, 26},
    {"epoll_pwait2_64", 441, 441},
    // Sockets.
    {"socket", 41, 198}, {"connect", 42, 203}, {"accept", 43, 202}, {"sendto", 44, 206, kLong}, {"recvfrom", 45, 207, kLong},
    {"sendmsg", 46, 211, kLong}, {"recvmsg", 47, 212, kLong}, {"shutdown", 48, 210}, {"bind", 49, 200}, {"listen", 50, 201},
    {"getsockname", 51, 204}, {"getpeername", 52, 205}, {"socketpair", 53, 199}, {"setsockopt", 54, 208},
    {"getsockopt", 55, 209}, {"accept4", 288, 242}, {"recvmmsg", 299, 243}, {"sendmmsg", 307, 269},
    // Time.
    {"nanosleep", 35, 101}, {"getitimer", 36, 102}, {"alarm", 37, -1}, {"setitimer", 38, 103}, {"gettimeofday", 96, 169},
    {"times", 100, 153, kLong}, {"settimeofday", 164, 170}, {"time", 201, -1, kLong}, {"clock_settime", 227, 112},
    {"clock_gettime", 228, 113}, {"clock_getres", 229, 114},
    // Signals and processes.
    {"sigprocmask64", 14, 135}, {"pause", 34, -1}, {"getpid", 39, 172}, {"execve", 59, 221}, {"wait4", 61, 260},
    {"kill", 62, 129}, {"uname", 63, 160}, {"getrlimit", 97, 163}, {"getrusage", 98, 165}, {"sysinfo", 99, 179},
    {"getuid", 102, 174}, {"getgid", 104, 176}, {"setuid", 105, 146}, {"setgid", 106, 144}, {"geteuid", 107, 175},
    {"getegid", 108, 177}, {"setpgid", 109, 154}, {"getppid", 110, 173}, {"getpgrp", 111, -1}, {"setsid", 112, 157},
    {"setreuid", 113, 145}, {"setregid", 114, 143}, {"getgroups", 115, 158}, {"setgroups", 116, 159}, {"setresuid", 117, 147},
    {"getresuid", 118, 148}, {"setresgid", 119, 149}, {"getresgid", 120, 150}, {"getpgid", 121, 155}, {"setfsuid", 122, 151},
    {"setfsgid", 123, 152}, {"getsid", 124, 156}, {"capget", 125, 90}, {"capset", 126, 91}, {"sigpending64", 127, 136},
    {"sigtimedwait64", 128, 137}, {"sigsuspend64", 130, 133}, {"sigaltstack", 131, 132}, {"personality", 135, 92},
    {"setpriority", 141, 140}, {"sched_setparam", 142, 118}, {"sched_getparam", 143, 121}, {"sched_setscheduler", 144, 119},
    {"sched_getscheduler", 145, 120}, {"sched_get_priority_max", 146, 125}, {"sched_get_priority_min", 147, 126},
    {"sched_rr_get_interval", 148, 127}, {"prctl", 157, 167}, {"setrlimit", 160, 164}, {"gettid", 186, 178}, {"tkill", 200, 130},
    {"sched_setaffinity", 203, 122}, {"_exit", 231, 94, kNone}, {"tgkill", 234, 131}, {"waitid", 247, 95}, {"unshare", 272, 97},
    {"prlimit64", 302, 261}, {"setns", 308, 268}, {"sched_setattr", 314, 274}, {"sched_getattr", 315, 275},
    {"getrandom", 318, 278, kLong}, {"pidfd_send_signal", 424, 424}, {"pidfd_open", 434, 434}, {"pidfd_getfd", 438, 438},
    {"sched_yield", 24, 124},
};

const Call* find_call(int64_t number, bool arm64) {
  static const auto calls = [] {
    std::map<std::pair<bool, int64_t>, const Call*> m;
    for (const Call& c : kCalls) {
      if (c.x86_64 >= 0) m[{false, c.x86_64}] = &c;
      if (c.arm64 >= 0) m[{true, c.arm64}] = &c;
    }
    return m;
  }();
  const auto it = calls.find({arm64, number});
  return it == calls.end() ? nullptr : it->second;
}

// futex: FUTEX_WAIT and FUTEX_WAKE, private or not, with a relative timeout; FUTEX_WAIT_BITSET and
// FUTEX_WAKE_BITSET with an absolute one on CLOCK_MONOTONIC, or CLOCK_REALTIME with FUTEX_CLOCK_REALTIME
// (the mask is taken as FUTEX_BITSET_MATCH_ANY).
int64_t futex(uint32_t* word, int raw_op, uint32_t value, const Timespec* timeout) {
  const int op = raw_op & 0x7f;  // without FUTEX_PRIVATE_FLAG (128) and FUTEX_CLOCK_REALTIME (256)
  if (op == 0 || op == 9) {      // FUTEX_WAIT, FUTEX_WAIT_BITSET
    auto& at = *reinterpret_cast<std::atomic<uint32_t>*>(word);
    if (at.load() != value) return -kEAGAIN;
    if (check_timespec(timeout)) return -kEINVAL;
    Timespec due{};
    if (timeout && op == 0) {  // a duration
      const int64_t now = clock::monotonic_nanos();
      due = {now / 1000000000 + timeout->tv_sec, now % 1000000000 + timeout->tv_nsec};
      timeout = &due;
    }
    switch (wait_until(at, value, timeout, op == 9 && (raw_op & 256), true)) {
      case Wait::kWoken: return 0;
      case Wait::kTimedOut: return -kETIMEDOUT;
      case Wait::kInterrupted: break;
    }
    if (at.load() != value) return 0;
    WakeByAddressSingle(word);  // a wake that came to this thread meanwhile goes to the next one
    return -kEINTR;
  }
  if (op == 1 || op == 10) {  // FUTEX_WAKE, FUTEX_WAKE_BITSET: how many were woken is not known
    if (value == 1) WakeByAddressSingle(word);
    else WakeByAddressAll(word);
    return 0;
  }
  return -kENOSYS;
}

// The kernel's struct sigaction, in another order than libc's.
struct KernelSigaction {
  uint64_t handler, flags, restorer, mask;
};
struct LibcSigaction {
  int32_t flags, padding;
  uint64_t handler, mask, restorer;
};

}  // namespace

int64_t system_call(int64_t number, const uint64_t a[6], bool arm64, uintptr_t (*function)(std::string_view)) {
  int& error = error_number();
  const int saved = error;
  // The libc function `name`, as the caller's architecture has it: its result, the errno it left (0: none).
  const auto invoke = [&](const char* name, int& e, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                          uint64_t a5) -> int64_t {
    const uintptr_t f = function(name);
    if (!f) return e = kENOSYS, -1;
    error = 0;
    const int64_t r = reinterpret_cast<int64_t(AA_SYSV*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t)>(f)(a0, a1, a2, a3, a4, a5);
    e = error;
    error = saved;
    return r;
  };
  // The same, -errno when it fails.
  const auto call = [&](const char* name, Result result, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                        uint64_t a5) -> int64_t {
    int e = 0;
    const int64_t r = invoke(name, e, a0, a1, a2, a3, a4, a5);
    if (result == Result::kNone) return 0;
    const int64_t value = result == Result::kInt ? int64_t(int32_t(r)) : r;
    return value == -1 && e ? -int64_t(e) : value;
  };
  const auto number_is = [&](int x86_64, int aarch64) { return number == (arm64 ? aarch64 : x86_64); };
  const auto pointer = [](uint64_t v) { return reinterpret_cast<void*>(uintptr_t(v)); };
  const auto word = [](const void* p) { return uint64_t(reinterpret_cast<uintptr_t>(p)); };

  if (const Call* c = find_call(number, arm64)) return call(c->function, c->result, a[0], a[1], a[2], a[3], a[4], a[5]);
  if (number_is(202, 98)) {
    return futex(static_cast<uint32_t*>(pointer(a[0])), int(a[1]), uint32_t(a[2]), static_cast<const Timespec*>(pointer(a[3])));
  }
  if (number_is(13, 134)) {  // rt_sigaction
    const auto* act = static_cast<const KernelSigaction*>(pointer(a[1]));
    auto* old = static_cast<KernelSigaction*>(pointer(a[2]));
    if (a[3] != 8) return -kEINVAL;
    LibcSigaction given{}, before{};
    if (act) given = {int32_t(act->flags), 0, act->handler, act->mask, act->restorer};
    const int64_t r = call("sigaction64", Result::kInt, a[0], act ? word(&given) : 0, word(&before), 0, 0, 0);
    if (r == 0 && old) *old = {before.handler, uint64_t(uint32_t(before.flags)), before.restorer, before.mask};
    return r;
  }
  if (number_is(79, 17)) {  // getcwd: the length, the end included
    int e = 0;
    if (!a[0]) return -kEFAULT;  // libc would allocate one
    if (!invoke("getcwd", e, a[0], a[1], 0, 0, 0, 0)) return -int64_t(e == kEINVAL ? kERANGE : e);
    return int64_t(std::strlen(static_cast<const char*>(pointer(a[0]))) + 1);
  }
  // Those that return the error itself.
  if (number_is(230, 115)) return -call("clock_nanosleep", Result::kInt, a[0], a[1], a[2], a[3], 0, 0);
  if (number_is(221, 223)) return -call("posix_fadvise64", Result::kInt, a[0], a[1], a[2], a[3], 0, 0);
  if (number_is(140, 141)) {  // getpriority: 20 - the nice value
    int e = 0;
    const int nice = int(invoke("getpriority", e, a[0], a[1], 0, 0, 0, 0));
    return e ? -int64_t(e) : 20 - nice;
  }
  if (number_is(204, 123)) {  // sched_getaffinity: the size of the kernel's set
    if (a[1] < 8 || a[1] % 8) return -kEINVAL;
    const int64_t r = call("sched_getaffinity", Result::kInt, a[0], a[1], a[2], 0, 0, 0);
    return r ? r : 8;
  }
  if (number_is(218, 96)) return call("gettid", Result::kInt, 0, 0, 0, 0, 0, 0);  // set_tid_address
  if (number_is(309, 168)) {                                                       // getcpu
    if (a[0]) *static_cast<unsigned*>(pointer(a[0])) = GetCurrentProcessorNumber();
    if (a[1]) *static_cast<unsigned*>(pointer(a[1])) = 0;
    return 0;
  }
  if (number_is(289, 74)) return call("signalfd64", Result::kInt, a[0], a[1], a[3], 0, 0, 0);
  if (number_is(282, -1)) return call("signalfd64", Result::kInt, a[0], a[1], 0, 0, 0, 0);
  if (number_is(270, 72)) {  // pselect6: the mask and its size behind a pointer
    const auto* set = static_cast<const uint64_t*>(pointer(a[5]));
    return call("pselect64", Result::kInt, a[0], a[1], a[2], a[3], a[4], set ? set[0] : 0);
  }
  if (number_is(269, 48)) return call("faccessat", Result::kInt, a[0], a[1], a[2], 0, 0, 0);  // without flags
  if (number_is(268, 53)) return call("fchmodat", Result::kInt, a[0], a[1], a[2], 0, 0, 0);
  if (number_is(264, 38)) return call("renameat2", Result::kInt, a[0], a[1], a[2], a[3], 0, 0);
  // Offsets in two halves, the second unused on 64 bits.
  if (number_is(295, 69)) return call("preadv64", kLong, a[0], a[1], a[2], a[3], 0, 0);
  if (number_is(296, 70)) return call("pwritev64", kLong, a[0], a[1], a[2], a[3], 0, 0);
  if (number_is(327, 286)) return call("preadv64v2", kLong, a[0], a[1], a[2], a[3], a[5], 0);
  if (number_is(328, 287)) return call("pwritev64v2", kLong, a[0], a[1], a[2], a[3], a[5], 0);
  return -kENOSYS;
}

namespace {

int64_t AA_SYSV bi_syscall(int64_t number, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
  const uint64_t args[6] = {a0, a1, a2, a3, a4, a5};
  const int64_t r = system_call(number, args, false, [](std::string_view name) { return reinterpret_cast<uintptr_t>(lookup(name)); });
  return r < 0 && r >= -4095 ? fail(int(-r)) : r;
}

}  // namespace

void add_syscalls(Table& t) { t["syscall"] = addr(&bi_syscall); }

}  // namespace aa::bionic
