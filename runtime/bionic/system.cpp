// What a program asks about the machine and its own process: sys/sysinfo.h, sys/auxv.h, sys/times.h,
// sys/resource.h's getrusage, and unistd.h's process, group and user identities. The machine is the
// host; the identities are those of an application of Android (UserHandle's gids).
#include <windows.h>
// GetProcessMemoryInfo as kernel32's K32GetProcessMemoryInfo (no psapi.lib); after windows.h.
#define PSAPI_VERSION 2
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cpuid.h>
#include <cstdint>
#include <cstring>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

// --- the machine ---------------------------------------------------------------------------------

MEMORYSTATUSEX memory_status() {
  MEMORYSTATUSEX m{};
  m.dwLength = sizeof m;
  GlobalMemoryStatusEx(&m);
  return m;
}

struct Sysinfo {  // struct sysinfo (linux/sysinfo.h)
  int64_t uptime;
  uint64_t loads[3];
  uint64_t totalram, freeram, sharedram, bufferram, totalswap, freeswap;
  uint16_t procs, pad;
  uint64_t totalhigh, freehigh;
  uint32_t mem_unit;
};
static_assert(sizeof(Sysinfo) == 112);
// The page file beyond the physical memory stands for the swap, as Debug.getMemInfo has it; Windows
// keeps no load average: 0. `procs` counts the threads, as the kernel does.
int AA_SYSV bi_sysinfo(Sysinfo* out) {
  if (!out) return fail(kEFAULT);
  const MEMORYSTATUSEX m = memory_status();
  Sysinfo s{};
  s.uptime = int64_t((GetTickCount64() + 999) / 1000);
  s.totalram = m.ullTotalPhys;
  s.freeram = m.ullAvailPhys;
  s.totalswap = m.ullTotalPageFile > m.ullTotalPhys ? m.ullTotalPageFile - m.ullTotalPhys : 0;
  s.freeswap = std::min(s.totalswap, m.ullAvailPageFile > m.ullAvailPhys ? m.ullAvailPageFile - m.ullAvailPhys : 0);
  PERFORMANCE_INFORMATION p{};
  if (GetPerformanceInfo(&p, sizeof p)) s.procs = uint16_t(p.ThreadCount);
  s.mem_unit = 1;
  *out = s;
  return 0;
}
int AA_SYSV bi_getloadavg(double* averages, int n) {
  if (n < 0) return -1;
  n = std::min(n, 3);
  std::fill_n(averages, n, 0.0);
  return n;
}
int AA_SYSV bi_get_nprocs() { return int(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)); }
int64_t AA_SYSV bi_get_phys_pages() { return int64_t(memory_status().ullTotalPhys / 4096); }
int64_t AA_SYSV bi_get_avphys_pages() { return int64_t(memory_status().ullAvailPhys / 4096); }

// The auxiliary vector of an x86_64 process (arm64's: runtime/arm64/guest_abi.cpp); another entry is
// absent, ENOENT.
uint64_t AA_SYSV bi_getauxval(uint64_t type) {
  unsigned a = 0, b = 0, c = 0, d = 0;
  switch (type) {
    case 6: return 4096;  // AT_PAGESZ
    case 8: return 0;     // AT_FLAGS
    case 11: case 12: case 13: case 14: return uint64_t(process().uid);  // AT_UID, AT_EUID, AT_GID, AT_EGID
    case 15: return reinterpret_cast<uintptr_t>("x86_64");               // AT_PLATFORM
    case 16:  // AT_HWCAP: CPUID leaf 1's EDX
      __get_cpuid(1, &a, &b, &c, &d);
      return d;
    case 17: return 100;  // AT_CLKTCK
    case 23: return 0;    // AT_SECURE
    case 25: {            // AT_RANDOM: 16 bytes of the process
      static const auto* const bytes = [] {
        static uint8_t r[16];
        reinterpret_cast<int(AA_SYSV*)(void*, size_t)>(lookup("getentropy"))(r, sizeof r);
        return r;
      }();
      return reinterpret_cast<uintptr_t>(bytes);
    }
    case 26:  // AT_HWCAP2: user code may read %fs and %gs (FSGSBASE)
      return __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & 1) ? 2 : 0;
    case 31: return reinterpret_cast<uintptr_t>("/system/bin/app_process64");  // AT_EXECFN
    default: return set_errno(kENOENT), 0;
  }
}

// --- times ---------------------------------------------------------------------------------------

struct Usage {
  uint64_t user = 0, kernel = 0;  // in 100 ns
};
uint64_t value_of(const FILETIME& t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; }
Usage usage(bool thread) {
  FILETIME created, ended, kernel, user;
  const BOOL ok = thread ? GetThreadTimes(GetCurrentThread(), &created, &ended, &kernel, &user)
                         : GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user);
  return ok ? Usage{value_of(user), value_of(kernel)} : Usage{};
}

struct Tms {  // struct tms, in ticks of 10 ms
  int64_t user, system, children_user, children_system;
};
int64_t AA_SYSV bi_times(Tms* out) {
  if (out) {
    const Usage u = usage(false);
    *out = {int64_t(u.user / 100000), int64_t(u.kernel / 100000), 0, 0};
  }
  return int64_t(GetTickCount64() / 10);
}

struct Rusage {  // struct rusage
  int64_t user[2], system[2];  // timevals
  int64_t maxrss, ixrss, idrss, isrss, minflt, majflt, nswap, inblock, oublock, msgsnd, msgrcv, nsignals, nvcsw, nivcsw;
};
static_assert(sizeof(Rusage) == 144);
// Of the process, its children (none here) or the thread. What Windows counts: the times, the largest
// working set (in kB) and the page faults, all of them as minor ones.
int AA_SYSV bi_getrusage(int who, Rusage* out) {
  constexpr int kSelf = 0, kChildren = -1, kThread = 1;
  if (who != kSelf && who != kChildren && who != kThread) return fail(kEINVAL);
  if (!out) return fail(kEFAULT);
  *out = {};
  if (who == kChildren) return 0;
  const Usage u = usage(who == kThread);
  out->user[0] = int64_t(u.user / 10000000);
  out->user[1] = int64_t(u.user % 10000000 / 10);
  out->system[0] = int64_t(u.kernel / 10000000);
  out->system[1] = int64_t(u.kernel % 10000000 / 10);
  PROCESS_MEMORY_COUNTERS m{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m)) {
    out->maxrss = int64_t(m.PeakWorkingSetSize / 1024);
    out->minflt = int64_t(m.PageFaultCount);
  }
  return 0;
}

// --- identities ----------------------------------------------------------------------------------

int own_pid() { return int(GetCurrentProcessId()); }
// The process that started this one (on Android, the zygote).
int AA_SYSV bi_getppid() {
  static const int parent = [] {
    int found = 1;
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) return found;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    for (BOOL more = Process32FirstW(all, &e); more; more = Process32NextW(all, &e)) {
      if (e.th32ProcessID == GetCurrentProcessId()) found = int(e.th32ParentProcessID);
    }
    CloseHandle(all);
    return found;
  }();
  return parent;
}
// The process leads its group and its session, as libcore's Os.getpgid has it (on Android they are the
// zygote's).
int group_of(int pid) {
  if (pid < 0) return fail(kEINVAL);
  return pid == 0 || pid == own_pid() ? own_pid() : fail(kESRCH);
}
int AA_SYSV bi_getpgid(int pid) { return group_of(pid); }
int AA_SYSV bi_getpgrp() { return own_pid(); }
int AA_SYSV bi_setpgid(int pid, int group) {
  if (pid < 0 || group < 0) return fail(kEINVAL);
  if (pid != 0 && pid != own_pid()) return fail(kESRCH);
  return group == 0 || group == own_pid() ? 0 : fail(kEPERM);
}
int AA_SYSV bi_setpgrp() { return bi_setpgid(0, 0); }

unsigned uid() { return unsigned(process().uid); }
int AA_SYSV bi_getresid(unsigned* real, unsigned* effective, unsigned* saved) {
  *real = *effective = *saved = uid();
  return 0;
}
// An application may take no other identity than its own (EPERM; Android's seccomp filter ends the
// process that tries, even with its own).
constexpr unsigned kSame = ~0u;  // -1: unchanged
bool own(unsigned id) { return id == kSame || id == uid(); }
int AA_SYSV bi_setid(unsigned id) { return id == uid() ? 0 : fail(id == kSame ? kEINVAL : kEPERM); }
int AA_SYSV bi_seteid(unsigned id) { return own(id) ? 0 : fail(kEPERM); }
int AA_SYSV bi_setreid(unsigned r, unsigned e) { return own(r) && own(e) ? 0 : fail(kEPERM); }
int AA_SYSV bi_setresid(unsigned r, unsigned e, unsigned s) { return own(r) && own(e) && own(s) ? 0 : fail(kEPERM); }
int AA_SYSV bi_setfsid(unsigned) { return int(uid()); }  // the previous one, whatever the outcome

// The supplementary groups the system gives an application with the INTERNET permission: inet,
// everybody, its cache's group and the one all users' copies share (UserHandle.getCacheAppGid,
// getSharedAppGid).
int AA_SYSV bi_getgroups(int size, unsigned* list) {
  constexpr unsigned kInet = 3003, kEverybody = 9997, kPerUser = 100000, kFirstApp = 10000, kLastApp = 19999;
  unsigned groups[4] = {kInet, kEverybody};
  int count = 2;
  const unsigned app = uid() % kPerUser;
  if (app >= kFirstApp && app <= kLastApp) {
    groups[count++] = uid() - kFirstApp + 20000;
    groups[count++] = app - kFirstApp + 50000;
  }
  if (size < 0 || (size > 0 && size < count)) return fail(kEINVAL);
  if (size > 0) std::copy_n(groups, count, list);
  return count;
}
int AA_SYSV bi_setgroups(size_t, const unsigned*) { return fail(kEPERM); }
int AA_SYSV bi_initgroups(const char*, unsigned) { return fail(kEPERM); }
// bionic knows no group of a user but the one given.
int AA_SYSV bi_getgrouplist(const char*, unsigned group, unsigned* groups, int* count) {
  if (*count < 1) {
    *count = 1;
    return -1;
  }
  groups[0] = group;
  return *count = 1;
}

int AA_SYSV bi_personality(uint64_t) { return 0; }  // PER_LINUX, the only one

}  // namespace

void add_system(Table& t) {
  t["sysinfo"] = addr(&bi_sysinfo);
  t["getloadavg"] = addr(&bi_getloadavg);
  t["get_nprocs"] = addr(&bi_get_nprocs);
  t["get_nprocs_conf"] = addr(&bi_get_nprocs);
  t["get_phys_pages"] = addr(&bi_get_phys_pages);
  t["get_avphys_pages"] = addr(&bi_get_avphys_pages);
  t["getauxval"] = addr(&bi_getauxval);
  t["times"] = addr(&bi_times);
  t["getrusage"] = addr(&bi_getrusage);
  t["getppid"] = addr(&bi_getppid);
  t["getpgid"] = addr(&bi_getpgid);
  t["getsid"] = addr(&bi_getpgid);
  t["getpgrp"] = addr(&bi_getpgrp);
  t["setpgid"] = addr(&bi_setpgid);
  t["setpgrp"] = addr(&bi_setpgrp);
  t["getresuid"] = addr(&bi_getresid);
  t["getresgid"] = addr(&bi_getresid);
  t["setuid"] = addr(&bi_setid);
  t["setgid"] = addr(&bi_setid);
  t["seteuid"] = addr(&bi_seteid);
  t["setegid"] = addr(&bi_seteid);
  t["setreuid"] = addr(&bi_setreid);
  t["setregid"] = addr(&bi_setreid);
  t["setresuid"] = addr(&bi_setresid);
  t["setresgid"] = addr(&bi_setresid);
  t["setfsuid"] = addr(&bi_setfsid);
  t["setfsgid"] = addr(&bi_setfsid);
  t["getgroups"] = addr(&bi_getgroups);
  t["setgroups"] = addr(&bi_setgroups);
  t["initgroups"] = addr(&bi_initgroups);
  t["getgrouplist"] = addr(&bi_getgrouplist);
  t["personality"] = addr(&bi_personality);
}

}  // namespace aa::bionic
