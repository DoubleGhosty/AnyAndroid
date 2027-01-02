// /proc as an application sees it: the processor and the memory of the machine, and its own process alone (hidepid=2),
// whose threads have the numbers gettid() gives. Formats: fs/proc of Linux 6.12. What the kernel has and SELinux keeps
// from an application (untrusted_app, android-17.0.0_r1) is refused, EACCES; what neither Windows nor the runtime can
// tell is left out.

#include "vfs/vfs.h"

#include <windows.h>
// GetProcessMemoryInfo as kernel32's K32GetProcessMemoryInfo (no psapi.lib); after windows.h.
#define PSAPI_VERSION 2
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <charconv>
#include <cstdio>
#include <mutex>
#include <set>
#include <string_view>

#include "common/clock.h"
#include "common/thread_name.h"
#include "vfs/cpu_info.h"
#include "vfs/host_threads.h"
#include "vfs/memory_map.h"
#include "vfs/process_view.h"
#include "vfs/text_file.h"

namespace aa::vfs {

namespace {

constexpr const char* kZygoteProgram = "/system/bin/app_process64";

std::mutex g_name_lock;
std::string g_name;  // the process's, whole; guarded by g_name_lock
std::atomic<int32_t> g_oom_score_adj{0};

uint32_t own_pid() { return uint32_t(GetCurrentProcessId()); }

std::string process_name() {
  std::lock_guard<std::mutex> guard(g_name_lock);
  return g_name;
}

std::vector<std::string> arguments() {
  const ProcessView& view = process_view();
  return view.arguments ? view.arguments() : std::vector<std::string>();
}

template <class... A>
std::string format(const char* pattern, A... values) {
  char text[256];
  std::snprintf(text, sizeof text, pattern, values...);
  return text;
}
std::string kilobytes(const char* key, uint64_t kb) { return format("%s%8llu kB\n", key, static_cast<unsigned long long>(kb)); }

// A thread as one of /proc's directories shows it. `id`: its number there, the process's for /proc/self.
struct Task {
  uint32_t id = 0, tid = 0;
  bool whole = false;  // /proc/<pid>: the figures of all the threads
};

// task_struct::comm. A thread the host started without naming it has its creator's, as by clone(2).
std::string comm_of(uint32_t tid) {
  std::string name = thread_name(tid);
  if (name.empty() && tid != leader_thread()) name = thread_name(leader_thread());
  return name.empty() ? "main" : name;
}

uint64_t ticks_of(const FILETIME& t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; }
struct Times {  // in 100 ns; `start`: since the machine's start, as CLOCK_BOOTTIME
  uint64_t start = 0, user = 0, kernel = 0;
};
Times times_of(const Task& task) {
  FILETIME created{}, ended{}, kernel{}, user{}, now{};
  if (task.whole) {
    GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user);
  } else if (const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, task.tid)) {
    GetThreadTimes(thread, &created, &ended, &kernel, &user);
    CloseHandle(thread);
  }
  GetSystemTimePreciseAsFileTime(&now);
  const int64_t age = int64_t(ticks_of(now) - ticks_of(created)), up = clock::monotonic_nanos() / 100;
  return {uint64_t(std::max<int64_t>(up - age, 0)), ticks_of(user), ticks_of(kernel)};
}

char state_of(const Task& task) { return task.tid == GetCurrentThreadId() ? 'R' : 'S'; }

PROCESS_MEMORY_COUNTERS_EX memory_counters() {
  PROCESS_MEMORY_COUNTERS_EX m{};
  m.cb = sizeof m;
  GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m);
  return m;
}

// What the kernel adds up of the mappings (vm_stat_account), in bytes.
struct VirtualMemory {
  uint64_t size = 0, data = 0, executable = 0, stack = 0;
};
VirtualMemory virtual_memory() {
  VirtualMemory v;
  for (const MemoryRegion& r : memory_map()) {
    const uint64_t n = r.end - r.begin;
    v.size += n;
    if (r.name == "[stack]") v.stack += n;
    else if (r.execute && !r.write) v.executable += n;
    else if (r.write && !r.shared) v.data += n;
  }
  return v;
}

// --- Files of the machine ------------------------------------------------------------------------

// meminfo_proc_show, the lines Windows has figures for. The pages that hold files nobody uses (its standby list) are
// counted as free, so there is nothing more in Cached: MemFree + Cached is what can be had, as on Linux. The same
// figures as Debug.getMemInfo's.
std::string meminfo_text() {
  MEMORYSTATUSEX m{};
  m.dwLength = sizeof m;
  GlobalMemoryStatusEx(&m);
  PERFORMANCE_INFORMATION p{};
  GetPerformanceInfo(&p, sizeof p);
  const uint64_t page = p.PageSize / 1024, free = m.ullAvailPhys / 1024;
  const uint64_t swap = m.ullTotalPageFile > m.ullTotalPhys ? (m.ullTotalPageFile - m.ullTotalPhys) / 1024 : 0;
  const uint64_t swap_free = m.ullAvailPageFile > m.ullAvailPhys ? (m.ullAvailPageFile - m.ullAvailPhys) / 1024 : 0;
  return kilobytes("MemTotal:       ", m.ullTotalPhys / 1024) + kilobytes("MemFree:        ", free) +
         kilobytes("MemAvailable:   ", free) + kilobytes("Buffers:        ", 0) + kilobytes("Cached:         ", 0) +
         kilobytes("SwapCached:     ", 0) + kilobytes("SwapTotal:      ", swap) +
         kilobytes("SwapFree:       ", std::min(swap_free, swap)) + kilobytes("KReclaimable:   ", p.KernelPaged * page) +
         kilobytes("Slab:           ", p.KernelTotal * page) + kilobytes("SReclaimable:   ", p.KernelPaged * page) +
         kilobytes("SUnreclaim:     ", p.KernelNonpaged * page) + kilobytes("CommitLimit:    ", p.CommitLimit * page) +
         kilobytes("Committed_AS:   ", p.CommitTotal * page);
}

// linux_proc_banner, with uname's release and version.
std::string version_text() {
  return "Linux version 6.6.0-anyandroid (anyandroid@localhost) (AnyAndroid) #1 SMP PREEMPT AnyAndroid\n";
}

// --- Files of the process ------------------------------------------------------------------------

// proc_pid_status (array.c, task_mmu.c): the resident set is the working set, its anonymous part the private one, and
// what was committed for the process alone but is not resident counts as swapped out. Absent: the signals' masks and
// the context switches.
std::string status_text(const Task& task, Vfs& vfs) {
  const PROCESS_MEMORY_COUNTERS_EX m = memory_counters();
  const uint64_t resident = m.WorkingSetSize / 1024, committed = m.PrivateUsage / 1024;
  const uint64_t anonymous = std::min(resident, committed);
  const VirtualMemory v = virtual_memory();
  std::string s;
  auto line = [&](const char* key, const std::string& value) { s += std::string(key) + ":\t" + value + "\n"; };
  const std::string pid = std::to_string(own_pid()), id = std::to_string(owner_uid()), number = std::to_string(task.id);
  const std::string ids = id + "\t" + id + "\t" + id + "\t" + id;
  std::string name;
  for (char c : comm_of(task.tid)) name += c == '\n' ? "\\n" : c == '\\' ? "\\\\" : std::string(1, c);  // proc_task_name
  line("Name", name);
  const ProcessView& view = process_view();
  const uint32_t mask = view.umask ? view.umask() : 077;
  line("Umask", format(mask ? "%#04o" : "%04o", mask));
  line("State", state_of(task) == 'R' ? "R (running)" : "S (sleeping)");
  line("Tgid", pid);
  line("Ngid", "0");
  line("Pid", number);
  line("PPid", std::to_string(parent_pid()));
  line("TracerPid", IsDebuggerPresent() ? std::to_string(parent_pid()) : "0");
  line("Uid", ids);
  line("Gid", ids);
  const std::vector<int32_t> open = vfs.open_descriptors(0, INT32_MAX);
  line("FDSize", std::to_string(std::bit_ceil(std::max<uint32_t>(open.empty() ? 0 : uint32_t(open.back()) + 1, 64))));
  std::string groups;
  for (uint32_t g : supplementary_groups()) groups += std::to_string(g) + " ";
  line("Groups", groups.empty() ? " " : groups);
  line("NStgid", pid);
  line("NSpid", number);
  line("NSpgid", pid);
  line("NSsid", pid);
  line("Kthread", "0");
  s += kilobytes("VmPeak:\t", v.size / 1024) + kilobytes("VmSize:\t", v.size / 1024) + kilobytes("VmLck:\t", 0) + kilobytes("VmPin:\t", 0) +
       kilobytes("VmHWM:\t", std::max<uint64_t>(m.PeakWorkingSetSize / 1024, resident)) + kilobytes("VmRSS:\t", resident) +
       kilobytes("RssAnon:\t", anonymous) + kilobytes("RssFile:\t", resident - anonymous) + kilobytes("RssShmem:\t", 0) +
       kilobytes("VmData:\t", v.data / 1024) + kilobytes("VmStk:\t", v.stack / 1024) + kilobytes("VmExe:\t", 0) +
       kilobytes("VmLib:\t", v.executable / 1024) + kilobytes("VmSwap:\t", committed - anonymous);
  line("CoreDumping", "0");
  line("Threads", std::to_string(std::max<size_t>(thread_ids().size(), 1)));
  for (const char* set : {"CapInh", "CapPrm", "CapEff", "CapBnd", "CapAmb"}) line(set, "0000000000000000");
  line("NoNewPrivs", "0");  // as prctl answers
  line("Seccomp", "0");
  std::vector<uint32_t> all(processor_count());
  for (uint32_t i = 0; i < all.size(); ++i) all[i] = i;
  line("Cpus_allowed", processor_mask(all, processor_count()));
  line("Cpus_allowed_list", processor_list(all));
  return s;
}

// do_task_stat, 52 fields. Zero: the signals, the registers, the limits of the program's own sections.
std::string stat_text(const Task& task) {
  constexpr uint64_t kTick = 100000;  // USER_HZ in 100 ns
  const PROCESS_MEMORY_COUNTERS_EX m = memory_counters();
  const Times t = times_of(task);
  const std::string pid = std::to_string(own_pid());
  uint32_t cpu = 0;
  PROCESSOR_NUMBER at{};
  if (task.tid == GetCurrentThreadId()) {
    GetCurrentProcessorNumberEx(&at);
  } else if (const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, task.tid)) {
    GetThreadIdealProcessorEx(thread, &at);
    CloseHandle(thread);
  }
  for (WORD g = 0; g < at.Group; ++g) cpu += GetActiveProcessorCount(g);
  cpu = std::min(cpu + at.Number, processor_count() - 1);
  const bool leader = task.tid == leader_thread();
  std::string s = std::to_string(task.id) + " (" + comm_of(task.tid) + ") ";
  s += state_of(task);
  s += " " + std::to_string(parent_pid()) + " " + pid + " " + pid + " 0 -1 ";
  s += "4194368 " +  // PF_RANDOMIZE | PF_FORKNOEXEC
       std::to_string(m.PageFaultCount) + " 0 0 0 ";
  s += std::to_string(t.user / kTick) + " " + std::to_string(t.kernel / kTick) + " 0 0 20 0 ";
  s += std::to_string(std::max<size_t>(thread_ids().size(), 1)) + " 0 " + std::to_string(t.start / kTick) + " ";
  s += std::to_string(virtual_memory().size) + " " + std::to_string(m.WorkingSetSize / 4096) + " 18446744073709551615 0 0 ";
  s += std::to_string(stack_of_thread(leader_thread()).high) + " 0 0 0 0 0 0 ";
  s += state_of(task) == 'R' ? "0" : "1";  // wchan
  s += " 0 0 ";
  s += leader ? "17" : "-1";  // SIGCHLD
  return s + " " + std::to_string(cpu) + " 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
}

std::string statm_text() {  // proc_pid_statm, in pages
  const PROCESS_MEMORY_COUNTERS_EX m = memory_counters();
  const VirtualMemory v = virtual_memory();
  const uint64_t resident = m.WorkingSetSize / 4096, anonymous = std::min<uint64_t>(resident, m.PrivateUsage / 4096);
  return std::to_string(v.size / 4096) + " " + std::to_string(resident) + " " + std::to_string(resident - anonymous) + " 0 0 " +
         std::to_string((v.data + v.stack) / 4096) + " 0\n";
}

// show_smaps_rollup. Written pages are not told from the others: the process's own count as dirty, the files' as clean.
std::string smaps_rollup_text() {
  const std::vector<MemoryRegion> map = memory_map();
  const ResidentMemory r = resident_memory();
  const PROCESS_MEMORY_COUNTERS_EX m = memory_counters();
  const uint64_t pss = r.proportional / 1024, own = r.anonymous / 1024, total = r.total / 1024;
  const uint64_t shared = r.shared / 1024, files = total - std::min(total, own + shared);
  const uint64_t swapped = uint64_t(m.PrivateUsage / 1024) > own ? uint64_t(m.PrivateUsage / 1024) - own : 0;
  std::string s = maps_text({MemoryRegion{map.empty() ? 0 : map.front().begin, map.empty() ? 0 : map.back().end, false, false, false,
                                          false, 0, 0, 0, "[rollup]"}});
  s += kilobytes("Rss:            ", total) + kilobytes("Pss:            ", pss) + kilobytes("Pss_Dirty:      ", own) +
       kilobytes("Pss_Anon:       ", own) + kilobytes("Pss_File:       ", pss - std::min(pss, own)) + kilobytes("Pss_Shmem:      ", 0) +
       kilobytes("Shared_Clean:   ", shared) + kilobytes("Shared_Dirty:   ", 0) + kilobytes("Private_Clean:  ", files) +
       kilobytes("Private_Dirty:  ", own) + kilobytes("Referenced:     ", total) + kilobytes("Anonymous:      ", own);
  for (const char* none : {"KSM:            ", "LazyFree:       ", "AnonHugePages:  ", "ShmemPmdMapped: ", "FilePmdMapped:  ",
                           "Shared_Hugetlb: "}) {
    s += kilobytes(none, 0);
  }
  return s + "Private_Hugetlb:       0 kB\n" + kilobytes("Swap:           ", swapped) + kilobytes("SwapPss:        ", swapped) +
         kilobytes("Locked:         ", 0);
}

std::string limits_text() {  // proc_pid_limits
  static constexpr const char* kLimits[16][2] = {{"Max cpu time", "seconds"},        {"Max file size", "bytes"},
                                                 {"Max data size", "bytes"},         {"Max stack size", "bytes"},
                                                 {"Max core file size", "bytes"},    {"Max resident set", "bytes"},
                                                 {"Max processes", "processes"},     {"Max open files", "files"},
                                                 {"Max locked memory", "bytes"},     {"Max address space", "bytes"},
                                                 {"Max file locks", "locks"},        {"Max pending signals", "signals"},
                                                 {"Max msgqueue size", "bytes"},     {"Max nice priority", ""},
                                                 {"Max realtime priority", ""},      {"Max realtime timeout", "us"}};
  auto number = [](uint64_t v) { return v == ~uint64_t(0) ? std::string("unlimited") : std::to_string(v); };
  std::string s = "Limit                     Soft Limit           Hard Limit           Units     \n";
  for (int i = 0; i < 16; ++i) {
    const ResourceLimit l = process_view().limit ? process_view().limit(i) : ResourceLimit{~uint64_t(0), ~uint64_t(0)};
    s += format("%-25s %-20s %-20s ", kLimits[i][0], number(l.soft).c_str(), number(l.hard).c_str());
    if (*kLimits[i][1]) s += format("%-10s", kLimits[i][1]);
    s += "\n";
  }
  return s;
}

std::string auxv_text() {
  std::string s;
  auto word = [&](uint64_t v) { s.append(reinterpret_cast<const char*>(&v), 8); };
  if (process_view().auxiliary_vector) {
    for (const auto& [type, value] : process_view().auxiliary_vector()) word(type), word(value);
  }
  word(0), word(0);
  return s;
}

std::string environ_text() {
  std::string s;
  if (process_view().environment) {
    for (const auto& [name, value] : process_view().environment()) s += name + "=" + value + '\0';
  }
  return s;
}

std::string cmdline_text() {
  std::string name = process_name(), s;
  if (!name.empty()) return name + '\0';
  for (const std::string& a : arguments()) s += a + '\0';
  return s.empty() ? std::string("app_process64") + '\0' : s;
}

// The file systems of a phone that this one stands for, with the type statfs gives.
struct MountLine {
  const char *device, *at, *type, *options;
};
std::vector<MountLine> mounts(Vfs& vfs) {
  std::vector<MountLine> all = {{"/dev/block/dm-0", "/", "ext4", "ro,seclabel,relatime"},
                                {"tmpfs", "/dev", "tmpfs", "rw,seclabel,nosuid,relatime,mode=755"},
                                {"proc", "/proc", "proc", "rw,relatime,gid=3009,hidepid=invisible"},
                                {"sysfs", "/sys", "sysfs", "rw,seclabel,relatime"},
                                {"tmpfs", "/apex", "tmpfs", "rw,seclabel,nosuid,nodev,noexec,relatime,mode=755"},
                                {"/dev/block/dm-1", "/data", "ext4", "rw,seclabel,nosuid,nodev,noatime"},
                                {"/dev/fuse", "/storage/emulated", "fuse", "rw,nosuid,nodev,noexec,noatime,user_id=0,group_id=0,allow_other"}};
  std::erase_if(all, [&](const MountLine& m) { return !vfs.exists(m.at); });
  return all;
}
constexpr int kFirstMountId = 21;
std::string mounts_text(Vfs& vfs) {
  std::string s;
  for (const MountLine& m : mounts(vfs)) s += std::string(m.device) + " " + m.at + " " + m.type + " " + m.options + " 0 0\n";
  return s;
}
std::string mountinfo_text(Vfs& vfs) {  // show_mountinfo
  std::string s;
  int id = kFirstMountId;
  for (const MountLine& m : mounts(vfs)) {
    const std::string options = m.options;
    s += std::to_string(id) + " " + std::to_string(id == kFirstMountId ? 1 : kFirstMountId) + " 0:" + std::to_string(id) + " / " + m.at + " " +
         options + " - " + m.type + " " + m.device + " " + options.substr(0, 2) + "\n";
    ++id;
  }
  return s;
}
int mount_id(Vfs& vfs, const std::string& path) {
  int id = kFirstMountId, best = id;
  size_t longest = 0;
  for (const MountLine& m : mounts(vfs)) {
    const std::string at = m.at;
    if (path.starts_with(at == "/" ? at : at + "/") && at.size() > longest) best = id, longest = at.size();
    ++id;
  }
  return best;
}

// --- Descriptors ---------------------------------------------------------------------------------

bool is_stream(int32_t fd) { return fd >= 0 && fd <= 2; }  // zygote opens /dev/null there

// d_path of the open file, or what the kernel writes for one that has no path.
std::string descriptor_target(Vfs& vfs, int32_t fd) {
  if (is_stream(fd) && !vfs.is_open(fd)) return "/dev/null";
  const std::string path = vfs.fd_path(fd);
  const VStat st = vfs.fstat(fd);
  const std::string inode = "[" + std::to_string(st.ino) + "]";
  if (!path.starts_with('/')) {
    if (path.starts_with("anon_inode:")) return path;
    if (st.type == NodeType::kSocket) return "socket:" + inode;
    if (st.type == NodeType::kFifo) return "pipe:" + inode;
    return path.empty() ? "anon_inode:inotify" : "anon_inode:[" + path + "]";
  }
  if (path.ends_with(" (deleted)")) return path;
  try {
    const VStat there = vfs.stat(path, false);
    if (there.type == st.type && (there.ino == st.ino || st.type == NodeType::kSocket || st.type == NodeType::kCharDevice)) return path;
  } catch (const VfsError&) {
  }
  return path + " (deleted)";
}

// The flags of open(2) as the application's processor numbers them: four differ on arm64.
uint32_t flags_of_abi(uint32_t flags) {
  if (!process_view().aarch64) return flags;
  static constexpr std::pair<uint32_t, uint32_t> kMoved[] = {
      {040000, 0200000}, {0200000, 040000}, {0400000, 0100000}, {0100000, 0400000}};  // O_DIRECT, O_DIRECTORY, O_NOFOLLOW, O_LARGEFILE
  uint32_t out = flags & ~0740000u;
  for (const auto& [x86, arm] : kMoved) {
    if (flags & x86) out |= arm;
  }
  return out;
}

std::string fdinfo_text(Vfs& vfs, int32_t fd) {  // seq_show (fs/proc/fd.c)
  if (is_stream(fd) && !vfs.is_open(fd)) return format("pos:\t0\nflags:\t0%o\nmnt_id:\t%d\nino:\t1\n", flags_of_abi(0100002), mount_id(vfs, "/dev/null"));
  uint32_t flags = uint32_t(vfs.open_flags(fd));
  if (vfs.fd_path(fd).starts_with('/')) flags |= 0100000;  // O_LARGEFILE, which open adds
  if (vfs.close_on_exec(fd)) flags |= uint32_t(kO_CLOEXEC);
  return format("pos:\t%llu\nflags:\t0%o\nmnt_id:\t%d\nino:\t%llu\n", static_cast<unsigned long long>(vfs.position(fd)), flags_of_abi(flags),
                mount_id(vfs, vfs.fd_path(fd)), static_cast<unsigned long long>(vfs.fstat(fd).ino));
}

// --- The tree ------------------------------------------------------------------------------------

std::optional<uint32_t> number(const std::string& s) {
  uint32_t n = 0;
  if (s.empty() || (s.size() > 1 && s[0] == '0')) return std::nullopt;  // name_to_int
  const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), n);
  if (error != std::errc() || end != s.data() + s.size()) return std::nullopt;
  return n;
}

class ProcMount final : public Mount {
 public:
  explicit ProcMount(Vfs& vfs) : vfs_(vfs) {}

  std::optional<VStat> lstat(const std::string& rel) override {
    const Node n = node(rel);
    if (n.kind == Kind::kNone) return std::nullopt;
    if (n.kind == Kind::kRefused) throw VfsError{kEACCES, rel};
    return stat_of(rel, n);
  }
  std::string readlink(const std::string& rel) override {
    const Node n = visible(rel);
    if (n.kind != Kind::kLink) throw VfsError{kEINVAL, rel};
    return n.text();
  }
  std::vector<std::string> list(const std::string& rel) override {
    const Node n = visible(rel);
    if (n.kind == Kind::kPassage) throw VfsError{kEACCES, rel};
    if (n.kind != Kind::kDirectory) throw VfsError{kENOTDIR, rel};
    return n.names();
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t) override {
    const Node n = node(rel);
    if (n.kind == Kind::kNone) throw VfsError{kENOENT, rel};
    if (n.kind == Kind::kRefused) throw VfsError{kEACCES, rel};
    const bool directory = n.kind == Kind::kDirectory || n.kind == Kind::kPassage;
    if ((flags & kO_ACCMODE) != kO_RDONLY && !n.store) throw VfsError{directory ? kEISDIR : kEACCES, rel};
    if ((flags & kO_DIRECTORY) && !directory) throw VfsError{kENOTDIR, rel};
    if (n.kind == Kind::kPassage) throw VfsError{kEACCES, rel};
    const bool reads = !directory && (flags & kO_ACCMODE) != kO_WRONLY;
    return std::make_unique<TextFile>(stat_of(rel, n), reads ? n.text() : std::string(), n.store);
  }
  void require_readable(const std::string& rel) override {
    if (node(rel).kind == Kind::kPassage) throw VfsError{kEACCES, rel};
  }
  bool writable_at(const std::string& rel) override { return bool(node(rel).store); }
  std::optional<int32_t> descriptor(const std::string& rel) override {
    const Node n = node(rel);
    return n.kind == Kind::kLink ? n.descriptor : std::nullopt;
  }

 private:
  // kPassage: a directory that may be gone through, not listed. kRefused: there, closed, stat included.
  enum class Kind { kNone, kRefused, kPassage, kDirectory, kFile, kLink };
  struct Node {
    Kind kind = Kind::kNone;
    uint32_t mode = 0;
    bool own = false;  // the process's, not root's
    std::function<std::string()> text = {};
    std::function<std::vector<std::string>()> names = {};
    TextFile::Store store = {};
    std::optional<int32_t> descriptor = {};
  };

  static VStat stat_of(const std::string& rel, const Node& n) {
    VStat v;
    v.type = n.kind == Kind::kFile ? NodeType::kFile : n.kind == Kind::kLink ? NodeType::kSymlink : NodeType::kDirectory;
    v.mode = n.mode | (n.kind == Kind::kFile ? kRegularBit : n.kind == Kind::kLink ? kLinkBit : kDirectoryBit);
    v.ino = rel == "/" ? 1 : std::hash<std::string>{}(rel) >> 16 | 2;
    if (v.type == NodeType::kDirectory) v.nlink = 2;
    if (n.own) v.uid = v.gid = owner_uid();
    return v;
  }
  Node visible(const std::string& rel) {
    Node n = node(rel);
    if (n.kind == Kind::kNone) throw VfsError{kENOENT, rel};
    if (n.kind == Kind::kRefused) throw VfsError{kEACCES, rel};
    return n;
  }

  static Node file(std::function<std::string()> text, uint32_t mode = 0444) { return {Kind::kFile, mode, true, std::move(text)}; }
  static Node link(std::function<std::string()> target) { return {Kind::kLink, 0777, true, std::move(target)}; }
  static Node directory(std::function<std::vector<std::string>()> names, uint32_t mode = 0555) {
    return {Kind::kDirectory, mode, true, {}, std::move(names)};
  }

  // What the kernel shows at the root besides the processes, all of it closed to an application but cpuinfo and meminfo.
  static const std::set<std::string>& closed() {
    static const std::set<std::string> names = {
        "asound",    "buddyinfo", "bus",     "cgroups",   "cmdline",  "config.gz",   "consoles", "crypto",   "devices",  "diskstats",
        "driver",    "execdomains", "filesystems", "fs",  "interrupts", "iomem",     "ioports",  "irq",      "kallsyms", "key-users",
        "keys",      "kmsg",      "kpagecgroup", "kpagecount", "kpageflags", "loadavg", "locks", "misc",     "modules",  "mounts",
        "net",       "pagetypeinfo", "partitions", "pressure", "sched_debug", "schedstat", "slabinfo", "softirqs", "stat", "swaps",
        "sysrq-trigger", "timer_list", "tty", "uid_cputime", "uid_io", "uid_procstat", "uptime", "version", "vmallocinfo", "vmstat", "zoneinfo"};
    return names;
  }

  Node node(const std::string& rel) {
    if (rel == "/") {
      return {Kind::kDirectory, 0555, false, {}, [] {
                std::vector<std::string> all = {std::to_string(own_pid()), "cpuinfo", "meminfo", "self", "thread-self"};
                all.insert(all.end(), closed().begin(), closed().end());
                return all;
              }};
    }
    std::string first = rel.substr(1), rest;
    if (const size_t slash = first.find('/'); slash != first.npos) rest = first.substr(slash + 1), first.resize(slash);
    if (const std::optional<uint32_t> id = number(first)) {
      if (*id == own_pid()) return process(Task{*id, leader_thread(), true}, rest, true);
      if (is_own_thread(*id)) return process(Task{*id, *id, true}, rest, true);
      return {};
    }
    if (first == "version" && rest.empty() && owner_uid() == 1000) return {Kind::kFile, 0444, false, &version_text};  // system_app, system_server
    if (closed().count(first)) return {Kind::kRefused};
    if (!rest.empty()) return {};
    if (first == "cpuinfo") return {Kind::kFile, 0444, false, [] { return cpuinfo_text(process_view().aarch64); }};
    if (first == "meminfo") return {Kind::kFile, 0444, false, &meminfo_text};
    if (first == "self") return {Kind::kLink, 0777, false, [] { return std::to_string(own_pid()); }};
    if (first == "thread-self") {
      return {Kind::kLink, 0777, false, [] { return std::to_string(own_pid()) + "/task/" + std::to_string(GetCurrentThreadId()); }};
    }
    return {};
  }

  // What is in the directory of a process, or of one of its threads (`group` false: tid_base_stuff).
  Node process(const Task& task, const std::string& rel, bool group) {
    if (rel.empty()) {
      return directory([group] {
        std::vector<std::string> names = {"auxv", "cmdline", "comm",  "cwd",           "environ", "exe",  "fd",    "fdinfo", "limits",
                                          "maps", "mountinfo", "mounts", "net", "oom_score_adj", "root", "stat", "statm", "status"};
        if (group) names.insert(names.end(), {"smaps_rollup", "task"});
        return names;
      });
    }
    std::string first = rel, rest;
    if (const size_t slash = rel.find('/'); slash != rel.npos) rest = rel.substr(slash + 1), first.resize(slash);
    if (first == "task" && group) {
      if (rest.empty()) {
        return directory([] {
          std::vector<std::string> names;
          for (uint32_t tid : thread_ids()) names.push_back(std::to_string(tid));
          return names;
        });
      }
      std::string inside;
      if (const size_t slash = rest.find('/'); slash != rest.npos) inside = rest.substr(slash + 1), rest.resize(slash);
      const std::optional<uint32_t> id = number(rest);
      // The leader under the process's number too, which is its own on Linux.
      if (id && *id == own_pid()) return process(Task{*id, leader_thread(), false}, inside, false);
      if (id && is_own_thread(*id)) return process(Task{*id, *id, false}, inside, false);
      return {};
    }
    if (first == "fd" || first == "fdinfo") {
      if (rest.empty()) {
        return directory([this] {
          std::vector<std::string> names = {"0", "1", "2"};
          for (int32_t fd : vfs_.open_descriptors(3, INT32_MAX)) names.push_back(std::to_string(fd));
          return names;
        }, first == "fd" ? 0500 : 0555);
      }
      const std::optional<uint32_t> n = number(rest);
      if (!n || *n > uint32_t(INT32_MAX) || (*n > 2 && !vfs_.is_open(int32_t(*n)))) return {};
      const int32_t fd = int32_t(*n);
      if (first == "fdinfo") return file([this, fd] { return fdinfo_text(vfs_, fd); });
      const int32_t access = is_stream(fd) ? kO_RDWR : vfs_.open_flags(fd) & kO_ACCMODE;
      Node l = link([this, fd] { return descriptor_target(vfs_, fd); });
      l.mode = (access != kO_WRONLY ? 0500 : 0) | (access != kO_RDONLY ? 0300 : 0);
      if (vfs_.is_open(fd)) l.descriptor = fd;
      return l;
    }
    if (first == "net") {
      if (rest.empty()) return {Kind::kPassage, 0555, true};
      static const std::set<std::string> kNetwork = {"arp", "dev", "if_inet6", "igmp", "igmp6", "ipv6_route", "netlink", "netstat", "packet", "protocols",
                                                     "psched", "ptype", "raw", "raw6", "route", "snmp", "snmp6", "sockstat", "sockstat6", "stat",
                                                     "tcp", "tcp6", "udp", "udp6", "unix", "wireless", "xt_qtaguid"};
      return {kNetwork.count(rest.substr(0, rest.find('/'))) ? Kind::kRefused : Kind::kNone};
    }
    if (!rest.empty()) return {};
    if (first == "exe") {
      return link([] {
        const std::vector<std::string> a = process_name().empty() ? arguments() : std::vector<std::string>();
        return !a.empty() && a[0].starts_with('/') ? a[0] : std::string(kZygoteProgram);
      });
    }
    if (first == "root") return link([] { return std::string("/"); });
    if (first == "cwd") return link([] { return process_view().current_directory ? process_view().current_directory() : std::string("/"); });
    if (first == "comm") {
      Node n = file([task] { return comm_of(task.tid) + "\n"; }, 0644);
      n.store = [task](std::string_view name) {  // comm_write
        if (const size_t end = name.find('\n'); end != name.npos && end + 1 == name.size()) name = name.substr(0, end);
        set_thread_name(task.tid, name);
      };
      return n;
    }
    if (first == "oom_score_adj") {
      Node n = file([] { return std::to_string(g_oom_score_adj.load()) + "\n"; }, 0644);
      n.store = [](std::string_view text) {  // oom_score_adj_write
        while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.remove_suffix(1);
        int32_t value = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc() || end != text.data() + text.size() || value < -1000 || value > 1000) throw VfsError{kEINVAL, "oom_score_adj"};
        if (value < 0) throw VfsError{kEACCES, "oom_score_adj"};  // below oom_score_adj_min, without CAP_SYS_RESOURCE
        g_oom_score_adj = value;
      };
      return n;
    }
    if (first == "stat") return file([task] { return stat_text(task); });
    if (first == "status") return file([this, task] { return status_text(task, vfs_); });
    if (first == "statm") return file(&statm_text);
    if (first == "smaps_rollup" && group) return file(&smaps_rollup_text);
    if (first == "maps") return file([] { return maps_text(memory_map()); });
    if (first == "limits") return file(&limits_text);
    if (first == "auxv") return file(&auxv_text, 0400);
    if (first == "environ") return file(&environ_text, 0400);
    if (first == "cmdline") return file(&cmdline_text);
    if (first == "mounts") return file([this] { return mounts_text(vfs_); });
    if (first == "mountinfo") return file([this] { return mountinfo_text(vfs_); });
    return {};
  }

  Vfs& vfs_;  // the one it is mounted in
};

}  // namespace

uint32_t parent_pid() {
  static const uint32_t parent = [] {
    uint32_t found = 1;
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) return found;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    for (BOOL more = Process32FirstW(all, &e); more; more = Process32NextW(all, &e)) {
      if (e.th32ProcessID == GetCurrentProcessId()) found = uint32_t(e.th32ParentProcessID);
    }
    CloseHandle(all);
    return found;
  }();
  return parent;
}

void set_process_name(const std::string& name) {
  set_leader_thread(GetCurrentThreadId());
  set_thread_name(leader_thread(), short_thread_name(name));
  std::lock_guard<std::mutex> guard(g_name_lock);
  g_name = name;
}

std::unique_ptr<Mount> proc_mount(Vfs& vfs) { return std::make_unique<ProcMount>(vfs); }

}  // namespace aa::vfs
