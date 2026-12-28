// /proc as an application sees it (hidepid=2: its own process alone): /proc/self and
// /proc/<pid>/status, whose memory figures GmsCore and the Google applications read.

#include "vfs/vfs.h"

#include <algorithm>
#include <cstring>
#include <mutex>

#include <windows.h>
// GetProcessMemoryInfo as kernel32's K32GetProcessMemoryInfo (no psapi.lib); after windows.h.
#define PSAPI_VERSION 2
#include <psapi.h>
#include <tlhelp32.h>

namespace aa::vfs {

namespace {

constexpr uint32_t kIfDir = 0040000, kIfReg = 0100000, kIfLnk = 0120000;

std::mutex g_name_lock;
std::string g_name = "main";  // guarded by g_name_lock

uint32_t own_pid() { return uint32_t(GetCurrentProcessId()); }

uint64_t threads_of_process() {
  uint64_t count = 0;
  HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (all == INVALID_HANDLE_VALUE) return 1;
  THREADENTRY32 e{};
  e.dwSize = sizeof e;
  for (BOOL more = Thread32First(all, &e); more; more = Thread32Next(all, &e)) {
    if (e.th32OwnerProcessID == GetCurrentProcessId()) ++count;
  }
  CloseHandle(all);
  return std::max<uint64_t>(count, 1);
}

// proc_pid_status (fs/proc/array.c, task_mmu.c), the lines Windows has figures for: the resident set is
// the working set, its anonymous part the private working set, and what was committed for the process
// alone but is not resident counts as swapped out. Absent: the signal masks, capabilities and
// seccomp.
std::string status_text() {
  PROCESS_MEMORY_COUNTERS_EX m{};
  m.cb = sizeof m;
  GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m);
  const uint64_t resident = m.WorkingSetSize / 1024, committed = m.PrivateUsage / 1024;
  const uint64_t anonymous = std::min(resident, committed);
  std::string name;
  {
    std::lock_guard<std::mutex> guard(g_name_lock);
    name = g_name;
  }
  std::string s;
  auto line = [&](const char* key, const std::string& value) { s += std::string(key) + ":\t" + value + "\n"; };
  auto kilobytes = [&](const char* key, uint64_t v) {
    std::string n = std::to_string(v);
    line(key, std::string(n.size() < 8 ? 8 - n.size() : 0, ' ') + n + " kB");
  };
  const std::string pid = std::to_string(own_pid()), id = std::to_string(owner_uid());
  const std::string ids = id + "\t" + id + "\t" + id + "\t" + id;
  line("Name", name);
  line("State", "R (running)");
  line("Tgid", pid);
  line("Pid", pid);
  line("PPid", std::to_string(parent_pid()));
  line("TracerPid", IsDebuggerPresent() ? std::to_string(parent_pid()) : "0");
  line("Uid", ids);
  line("Gid", ids);
  std::string groups;
  for (uint32_t g : supplementary_groups()) groups += std::to_string(g) + " ";
  line("Groups", groups);
  kilobytes("VmHWM", m.PeakWorkingSetSize / 1024);
  kilobytes("VmRSS", resident);
  kilobytes("RssAnon", anonymous);
  kilobytes("RssFile", resident - anonymous);
  kilobytes("RssShmem", 0);
  kilobytes("VmSwap", committed - anonymous);
  line("Threads", std::to_string(threads_of_process()));
  return s;
}

// The file's text is made when it is opened; its size, as everywhere in /proc, is 0.
class ProcFile final : public OpenFile {
 public:
  ProcFile(VStat st, std::string text) : st_(st), text_(std::move(text)) {}
  VStat stat() override { return st_; }
  size_t read(uint64_t offset, std::span<uint8_t> out) override {
    if (st_.type == NodeType::kDirectory) throw VfsError{kEISDIR, "read"};
    if (offset >= text_.size()) return 0;
    const size_t n = std::min(out.size(), text_.size() - size_t(offset));
    std::memcpy(out.data(), text_.data() + offset, n);
    return n;
  }
  size_t write(uint64_t, std::span<const uint8_t>) override { throw VfsError{kEBADF, "write"}; }
  void truncate(uint64_t) override { throw VfsError{kEINVAL, "truncate"}; }

 private:
  VStat st_;
  std::string text_;
};

class ProcMount final : public Mount {
 public:
  std::optional<VStat> lstat(const std::string& rel) override {
    VStat v;
    if (rel == "/self") {
      v.type = NodeType::kSymlink;
      v.mode = kIfLnk | 0777;
      v.ino = 2;
    } else if (rel == "/" || rel == own_directory()) {
      v.type = NodeType::kDirectory;
      v.mode = kIfDir | 0555;
      v.nlink = 2;
      v.ino = rel == "/" ? 1 : 3;
    } else if (rel == own_directory() + "/status") {
      v.mode = kIfReg | 0444;
      v.ino = 4;
    } else {
      return std::nullopt;
    }
    if (rel.size() > 1 && rel != "/self") v.uid = v.gid = owner_uid();
    return v;
  }
  std::string readlink(const std::string& rel) override {
    if (rel == "/self") return std::to_string(own_pid());
    throw VfsError{lstat(rel) ? kEINVAL : kENOENT, rel};
  }
  std::vector<std::string> list(const std::string& rel) override {
    if (rel == "/") return {std::to_string(own_pid()), "self"};
    if (rel == own_directory()) return {"status"};
    throw VfsError{lstat(rel) ? kENOTDIR : kENOENT, rel};
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t) override {
    const std::optional<VStat> st = lstat(rel);
    if (!st) throw VfsError{kENOENT, rel};
    const bool directory = st->type == NodeType::kDirectory;
    if ((flags & kO_ACCMODE) != kO_RDONLY) throw VfsError{directory ? kEISDIR : kEACCES, rel};
    if ((flags & kO_DIRECTORY) && !directory) throw VfsError{kENOTDIR, rel};
    return std::make_unique<ProcFile>(*st, directory ? std::string() : status_text());
  }

 private:
  static std::string own_directory() { return "/" + std::to_string(own_pid()); }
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
  std::lock_guard<std::mutex> guard(g_name_lock);
  g_name = name.substr(0, 15);  // TASK_COMM_LEN, less its NUL
}

std::unique_ptr<Mount> proc_mount() { return std::make_unique<ProcMount>(); }

}  // namespace aa::vfs
