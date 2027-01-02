// The threads' names and numbers, and /proc and /sys made from them and from Windows (runtime/vfs).
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "common/file_io.h"
#include "common/thread_name.h"
#include "test.h"
#include "vfs/cpu_info.h"
#include "vfs/host_threads.h"
#include "vfs/memory_map.h"
#include "vfs/process_view.h"
#include "vfs/vfs.h"

using namespace aa;

namespace {

// A thread that lives as long as the object.
class Parked {
 public:
  Parked() : thread_([this] {
      id_.set_value(GetCurrentThreadId());
      end_.get_future().wait();
    }), tid(id_.get_future().get()) {}
  ~Parked() { stop(); }
  void stop() {
    if (!thread_.joinable()) return;
    end_.set_value();
    thread_.join();
  }

 private:
  std::promise<uint32_t> id_;
  std::promise<void> end_;
  std::thread thread_;

 public:
  const uint32_t tid;
};

std::shared_ptr<vfs::Vfs> make_vfs(const char* name, const char* abi = "x86_64") {
  vfs::LayoutOptions lo;
  lo.data_root = std::filesystem::temp_directory_path() / (std::string("aa-proc-") + name);
  std::filesystem::remove_all(lo.data_root);
  lo.package = "com.example.app";
  lo.native_abi_dir = abi;
  return vfs::make_android_vfs(lo);
}
std::string text(vfs::Vfs& v, const std::string& path) {
  const std::vector<uint8_t> b = v.read_file(path);
  return std::string(b.begin(), b.end());
}
int32_t error_of(const std::function<void()>& work) {
  try {
    work();
  } catch (const vfs::VfsError& e) {
    return e.err;
  }
  return 0;
}
std::vector<std::string> lines(const std::string& s) {
  std::vector<std::string> all;
  std::istringstream in(s);
  for (std::string l; std::getline(in, l);) all.push_back(l);
  return all;
}
std::vector<std::string> words(const std::string& s) {
  std::vector<std::string> all;
  std::istringstream in(s);
  for (std::string w; in >> w;) all.push_back(w);
  return all;
}
// "key<blanks>: value" or "key:<blanks>value"; "absent" without such a line.
std::string value(const std::string& text, const std::string& key) {
  for (const std::string& l : lines(text)) {
    const size_t colon = l.find(':');
    if (colon == l.npos || l.substr(0, l.find_last_not_of("\t ", colon - 1) + 1) != key) continue;
    const size_t at = l.find_first_not_of("\t ", colon + 1);
    return at == l.npos ? "" : l.substr(at);
  }
  return "absent";
}
bool holds(const std::vector<std::string>& all, const std::string& one) { return std::find(all.begin(), all.end(), one) != all.end(); }

}  // namespace

TEST(thread_names) {
  Parked other;
  CHECK(set_thread_name(other.tid, "aa-other"));
  CHECK_EQ(thread_name(other.tid), std::string("aa-other"));
  // 15 bytes, whatever they are: a UTF-8 character may be cut, as the kernel does.
  CHECK(set_thread_name(other.tid, "0123456789abcd\xC3\xA9"));
  CHECK_EQ(thread_name(other.tid), std::string("0123456789abcd\xC3"));
  SetThreadDescription(GetCurrentThread(), L"\u4F60-hote");
  CHECK_EQ(thread_name(0), std::string("?-hote"));
  CHECK(set_thread_name(0, "") && thread_name(0).empty());
  CHECK(!set_thread_name(3, "x") && thread_name(3).empty());  // no thread has an odd number
  // art::SetThreadName.
  CHECK_EQ(short_thread_name("com.example.application"), std::string("ple.application"));
  CHECK_EQ(short_thread_name("com.example.app"), std::string("com.example.app"));
  CHECK_EQ(short_thread_name("DefaultDispatcher-worker-1"), std::string("DefaultDispatch"));
  CHECK_EQ(short_thread_name("binder@1.2-service-long"), std::string("binder@1.2-serv"));
}

TEST(thread_numbers) {
  uint32_t ended = 0;
  {
    Parked other;
    const std::vector<uint32_t> ids = vfs::thread_ids();
    CHECK(std::is_sorted(ids.begin(), ids.end()));
    CHECK(std::count(ids.begin(), ids.end(), other.tid) == 1 && std::count(ids.begin(), ids.end(), GetCurrentThreadId()) == 1);
    CHECK(vfs::is_own_thread(other.tid) && vfs::is_own_thread(GetCurrentThreadId()));
    // One that has ended while a handle to it is still open.
    const HANDLE handle = OpenThread(SYNCHRONIZE, FALSE, ended = other.tid);
    other.stop();
    CHECK(!vfs::is_own_thread(ended));
    const std::vector<uint32_t> after = vfs::thread_ids();
    CHECK(std::count(after.begin(), after.end(), ended) == 0);
    CloseHandle(handle);
  }
  CHECK(!vfs::is_own_thread(0) && !vfs::is_own_thread(3));
  CHECK(vfs::is_own_thread(vfs::leader_thread()));
}

TEST(proc_cpuinfo) {
  const uint32_t count = vfs::processor_count();
  for (const bool aarch64 : {false, true}) {
    auto v = make_vfs("cpuinfo", aarch64 ? "arm64" : "x86_64");
    const std::string info = text(*v, "/proc/cpuinfo");
    uint32_t seen = 0;
    for (const std::string& l : lines(info)) {
      if (l.starts_with("processor\t: ")) CHECK_EQ(l, "processor\t: " + std::to_string(seen++));
    }
    CHECK_EQ(seen, count);
    CHECK(info.ends_with("\n\n"));
    if (aarch64) {
      CHECK_EQ(value(info, "Features"), std::string("fp asimd aes pmull sha1 sha2 crc32"));
      CHECK_EQ(value(info, "CPU architecture"), std::string("8"));
      CHECK_EQ(value(info, "vendor_id"), std::string("absent"));
    } else {
      const std::vector<std::string> flags = words(value(info, "flags"));
      // What x86_64 is, and what this processor says it has, by another way.
      for (const char* f : {"fpu", "cx8", "cmov", "sse", "sse2", "lm", "syscall"}) CHECK(holds(flags, f));
      CHECK_EQ(holds(flags, "avx2"), IsProcessorFeaturePresent(40) != 0);  // PF_AVX2_INSTRUCTIONS_AVAILABLE
      CHECK_EQ(holds(flags, "sse4_2"), IsProcessorFeaturePresent(38) != 0);
      CHECK_EQ(value(info, "siblings") == "absent" || value(info, "apicid") == "absent", false);
      CHECK_EQ(value(info, "Features"), std::string("absent"));
    }
  }
}

TEST(sys_processors) {
  const uint32_t count = vfs::processor_count();
  const std::string all = count > 1 ? "0-" + std::to_string(count - 1) + "\n" : "0\n", cpu = "/sys/devices/system/cpu";
  auto v = make_vfs("sys");
  for (const char* f : {"/possible", "/present", "/online"}) CHECK_EQ(text(*v, cpu + f), all);
  CHECK_EQ(text(*v, cpu + "/offline"), std::string("\n"));
  CHECK(std::stoul(text(*v, cpu + "/kernel_max")) >= count - 1);
  CHECK_EQ(v->stat(cpu + "/possible").size, uint64_t(4096));
  const std::vector<std::string> names = v->list(cpu);
  CHECK(holds(names, "cpu0") && holds(names, "cpu" + std::to_string(count - 1)) && !holds(names, "cpu" + std::to_string(count)));
  CHECK_EQ(v->readlink(cpu + "/cpu0/cpufreq"), std::string("../cpufreq/policy0"));
  const uint64_t highest = std::stoull(text(*v, cpu + "/cpu0/cpufreq/cpuinfo_max_freq")), lowest = std::stoull(text(*v, cpu + "/cpu0/cpufreq/cpuinfo_min_freq"));
  const uint64_t now = std::stoull(text(*v, cpu + "/cpu0/cpufreq/scaling_cur_freq"));
  CHECK(lowest > 0 && lowest <= now && now <= highest && highest > 100000);
  CHECK(text(*v, cpu + "/cpu0/topology/thread_siblings_list").starts_with("0"));
  CHECK_EQ(text(*v, cpu + "/cpu0/topology/core_id"), std::string("0\n"));
  // Each thread of a core is in its siblings' list once: the cores add up to the processors.
  CHECK_EQ(vfs::processor_list({0, 1, 2, 5, 7, 8}), std::string("0-2,5,7-8"));
  CHECK_EQ(vfs::processor_list({}), std::string());
  CHECK_EQ(vfs::processor_mask({0, 1, 33}, 40), std::string("02,00000003"));
  CHECK_EQ(vfs::processor_mask({0, 11}, 12), std::string("801"));
  // Absent from x86 kernels, present on arm64.
  CHECK_EQ(error_of([&] { v->read_file(cpu + "/cpu0/cpu_capacity"); }), vfs::kENOENT);
  CHECK_EQ(text(*make_vfs("sys-arm", "arm64"), cpu + "/cpu0/cpu_capacity"), std::string("1024\n"));
  // sysfs is gone through, not listed; the interfaces and the battery are closed.
  for (const char* d : {"/sys", "/sys/class", "/sys/devices/system"}) {
    CHECK(v->stat(d).type == vfs::NodeType::kDirectory);
    CHECK_EQ(error_of([&] { v->list(d); }), vfs::kEACCES);
    CHECK_EQ(error_of([&] { v->open(d, vfs::kO_RDONLY, 0); }), vfs::kEACCES);
    CHECK_EQ(error_of([&] { v->require_readable(d); }), vfs::kEACCES);
  }
  for (const char* f : {"/sys/class/net", "/sys/class/net/wlan0/address", "/sys/class/thermal/thermal_zone0/temp"}) {
    CHECK_EQ(error_of([&] { v->read_file(f); }), vfs::kEACCES);
  }
  CHECK_EQ(error_of([&] { v->read_file(cpu + "/cpu" + std::to_string(count) + "/online"); }), vfs::kENOENT);
  CHECK_EQ(error_of([&] { v->read_file(cpu + "/cpu00/topology/core_id"); }), vfs::kENOENT);
  CHECK_EQ(error_of([&] { v->write_file(cpu + "/cpu0/cpufreq/scaling_max_freq", {}); }), vfs::kEACCES);
}

TEST(proc_refusals) {
  auto v = make_vfs("refusals");
  const std::vector<std::string> root = v->list("/proc");
  for (const char* f : {"stat", "uptime", "loadavg", "version", "vmstat", "net", "mounts", "cmdline", "modules", "kallsyms", "interrupts", "zoneinfo"}) {
    const std::string path = std::string("/proc/") + f;
    CHECK(holds(root, f));
    CHECK_EQ(error_of([&] { v->read_file(path); }), vfs::kEACCES);
    CHECK_EQ(error_of([&] { v->stat(path, false); }), vfs::kEACCES);
  }
  CHECK_EQ(error_of([&] { v->read_file("/proc/net/tcp"); }), vfs::kEACCES);
  CHECK_EQ(error_of([&] { v->read_file("/proc/self/net/tcp"); }), vfs::kEACCES);
  CHECK_EQ(error_of([&] { v->list("/proc/self/net"); }), vfs::kEACCES);
  for (const char* f : {"/proc/1", "/proc/1/cmdline", "/proc/4/status", "/proc/nothing", "/proc/self/nothing", "/proc/self/fd/9999", "/proc/self/task/3"}) {
    CHECK_EQ(error_of([&] { v->stat(f); }), vfs::kENOENT);
  }
  CHECK_EQ(error_of([&] { v->write_file("/proc/cpuinfo", {}); }), vfs::kEACCES);
  CHECK_EQ(error_of([&] { v->require_readable("/proc/cpuinfo"); }), 0);
  CHECK_EQ(error_of([&] { v->require_writable("/proc/cpuinfo"); }), vfs::kEACCES);
  CHECK_EQ(error_of([&] { v->require_writable("/proc/self/comm"); }), 0);
  // system_server and system_app may know the kernel's version.
  const uint32_t uid = vfs::owner_uid();
  vfs::owner_uid() = 1000;
  const std::string version = text(*v, "/proc/version");
  vfs::owner_uid() = uid;
  CHECK(version.starts_with("Linux version 6.6.0-anyandroid ") && version.ends_with(" #1 SMP PREEMPT AnyAndroid\n"));
}

TEST(proc_process_files) {
  auto v = make_vfs("process");
  vfs::set_process_name("com.example.application");
  const std::string pid = std::to_string(GetCurrentProcessId()), self = "/proc/self";
  CHECK_EQ(text(*v, self + "/cmdline"), std::string("com.example.application") + '\0');
  CHECK_EQ(text(*v, self + "/comm"), std::string("ple.application\n"));
  CHECK_EQ(text(*v, "/proc/" + pid + "/comm"), std::string("ple.application\n"));
  CHECK_EQ(v->readlink(self + "/exe"), std::string("/system/bin/app_process64"));
  CHECK_EQ(v->readlink(self + "/root"), std::string("/"));
  CHECK(v->readlink(self + "/cwd").starts_with("/"));
  // stat: 52 fields, the name between parentheses whatever it holds.
  CHECK(set_thread_name(vfs::leader_thread(), "a) b (c"));
  const std::string stat = text(*v, self + "/stat");
  CHECK(stat.starts_with(pid + " (a) b (c) "));
  const std::vector<std::string> fields = words(stat.substr(stat.rfind(')') + 1));
  CHECK_EQ(fields.size(), size_t(50));
  CHECK(std::stoull(fields[17]) >= 1 && std::stoull(fields[19]) > 0 && std::stoull(fields[20]) > 4096 && std::stoull(fields[21]) > 100);
  CHECK_EQ(words(text(*v, self + "/statm")).size(), size_t(7));
  vfs::set_process_name("com.example.application");
  // limits: columns, as proc_pid_limits prints them.
  const std::vector<std::string> limits = lines(text(*v, self + "/limits"));
  CHECK_EQ(limits.size(), size_t(17));
  CHECK_EQ(limits[0], std::string("Limit                     Soft Limit           Hard Limit           Units     "));
  CHECK_EQ(limits[1], std::string("Max cpu time              unlimited            unlimited            seconds   "));
  // The score of the out-of-memory killer: raised, not lowered below 0.
  CHECK_EQ(text(*v, self + "/oom_score_adj"), std::string("0\n"));
  const std::string raise = "200\n", lower = "-17";
  v->write_file(self + "/oom_score_adj", std::vector<uint8_t>(raise.begin(), raise.end()));
  CHECK_EQ(text(*v, self + "/oom_score_adj"), raise);
  CHECK_EQ(error_of([&] { v->write_file(self + "/oom_score_adj", std::vector<uint8_t>(lower.begin(), lower.end())); }), vfs::kEACCES);
  v->write_file(self + "/oom_score_adj", std::vector<uint8_t>{'0'});
  const std::string mounts = text(*v, self + "/mounts");
  CHECK(mounts.find("proc /proc proc rw,relatime,gid=3009,hidepid=invisible 0 0\n") != mounts.npos);
  CHECK_EQ(lines(text(*v, self + "/mountinfo")).size(), lines(mounts).size());
  // meminfo and smaps_rollup agree with themselves.
  const std::string memory = text(*v, "/proc/meminfo"), rollup = text(*v, self + "/smaps_rollup");
  auto kb = [](const std::string& t, const char* key) { return std::stoull(value(t, key)); };
  CHECK(kb(memory, "MemTotal") > kb(memory, "MemFree") && kb(memory, "MemFree") > 0);
  CHECK_EQ(memory.substr(0, 16), std::string("MemTotal:       "));
  CHECK(kb(rollup, "Rss") >= kb(rollup, "Pss") && kb(rollup, "Pss") > 0);
  CHECK_EQ(kb(rollup, "Shared_Clean") + kb(rollup, "Private_Clean") + kb(rollup, "Private_Dirty"), kb(rollup, "Rss"));
  CHECK(lines(rollup)[0].ends_with("[rollup]"));
}

TEST(proc_threads) {
  auto v = make_vfs("threads");
  vfs::set_process_name("com.example.application");
  Parked other;
  const std::string tid = std::to_string(other.tid), task = "/proc/self/task/" + tid;
  CHECK(set_thread_name(other.tid, "Worker \xC3\xA9"));
  CHECK_EQ(text(*v, task + "/comm"), std::string("Worker \xC3\xA9\n"));
  CHECK(text(*v, task + "/stat").starts_with(tid + " (Worker \xC3\xA9) S "));
  CHECK_EQ(value(text(*v, task + "/status"), "Pid"), tid);
  CHECK_EQ(value(text(*v, task + "/status"), "Tgid"), std::to_string(GetCurrentProcessId()));
  CHECK(holds(v->list("/proc/self/task"), tid));
  CHECK(!holds(v->list(task), "task"));
  // /proc does not list it, but has it, as the kernel does.
  CHECK(!holds(v->list("/proc"), tid));
  CHECK_EQ(text(*v, "/proc/" + tid + "/comm"), std::string("Worker \xC3\xA9\n"));
  // The name written there is the thread's; one never named has the process's.
  v->write_file(task + "/comm", std::vector<uint8_t>{'n', 'e', 'w', '\n'});
  CHECK_EQ(thread_name(other.tid), std::string("new"));
  Parked unnamed;
  CHECK_EQ(text(*v, "/proc/self/task/" + std::to_string(unnamed.tid) + "/comm"), std::string("ple.application\n"));
  CHECK_EQ(v->readlink("/proc/thread-self"), std::to_string(GetCurrentProcessId()) + "/task/" + std::to_string(GetCurrentThreadId()));
  other.stop();
  CHECK_EQ(error_of([&] { v->read_file(task + "/comm"); }), vfs::kENOENT);
}

TEST(proc_descriptors) {
  auto v = make_vfs("descriptors");
  const std::string path = "/data/data/com.example.app/note.txt";
  v->write_file(path, std::vector<uint8_t>{'a', 'b', 'c'});
  const int32_t fd = v->open(path, vfs::kO_RDWR | vfs::kO_APPEND | vfs::kO_CLOEXEC, 0);
  v->lseek(fd, 2, 0);
  const std::string link = "/proc/self/fd/" + std::to_string(fd), info = "/proc/self/fdinfo/" + std::to_string(fd);
  CHECK(holds(v->list("/proc/self/fd"), std::to_string(fd)));
  CHECK_EQ(v->readlink(link), path);
  CHECK_EQ(v->readlink("/proc/self/fd/0"), std::string("/dev/null"));
  CHECK_EQ(v->stat(link, false).mode & 0777u, 0700u);
  CHECK_EQ(v->stat(link).size, uint64_t(3));
  CHECK_EQ(v->resolve(link), path);
  const std::string text_of_info = text(*v, info);
  CHECK_EQ(value(text_of_info, "pos"), std::string("2"));
  CHECK_EQ(value(text_of_info, "flags"), std::string("02102002"));  // O_CLOEXEC | O_LARGEFILE | O_APPEND | O_RDWR
  // Opened anew: another offset.
  CHECK_EQ(text(*v, link), std::string("abc"));
  // Its name gone, the file is still reached by its descriptor.
  v->unlink(path);
  CHECK_EQ(v->readlink(link), path + " (deleted)");
  CHECK_EQ(text(*v, link), std::string("abc"));
  CHECK_EQ(v->stat(link).size, uint64_t(3));
  const int32_t shared = v->install(vfs::shared_memory(0), vfs::kO_RDWR, "/memfd:essai (deleted)");
  const std::string memory = "/proc/self/fd/" + std::to_string(shared);
  CHECK_EQ(v->readlink(memory), std::string("/memfd:essai (deleted)"));
  v->write_file(memory, std::vector<uint8_t>{'x', 'y'});
  CHECK_EQ(text(*v, memory), std::string("xy"));
  v->close(shared);
  v->close(fd);
  CHECK_EQ(error_of([&] { v->readlink(link); }), vfs::kENOENT);
}

TEST(proc_maps) {
  auto v = make_vfs("maps");
  vfs::set_process_name("com.example.application");
  Parked other;
  // A file the native code would have mapped, at a page of ours.
  auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 3 * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  const uint64_t at = reinterpret_cast<uint64_t>(page);
  auto before = vfs::process_view().mappings;
  vfs::process_view().mappings = [at] {
    vfs::MappedPart p;
    p.begin = at + 4096, p.end = at + 2 * 4096;
    p.name = "/data/app/com.example.app/lib/x86_64/libx.so", p.offset = 0x2000, p.inode = 77, p.device = 0x0805;
    return std::vector<vfs::MappedPart>{p};
  };
  const std::string maps = text(*v, "/proc/self/maps");
  vfs::process_view().mappings = before;
  VirtualFree(page, 0, MEM_RELEASE);
  uint64_t last = 0, here = 0;
  bool mine = false, stack = false, others = false, code = false;
  const uint64_t local = reinterpret_cast<uint64_t>(&last), function = reinterpret_cast<uint64_t>(&make_vfs);
  for (const std::string& l : lines(maps)) {
    unsigned long long from = 0, to = 0;
    char rights[5] = {};
    CHECK_EQ(std::sscanf(l.c_str(), "%llx-%llx %4s", &from, &to, rights), 3);
    CHECK(from >= last && to > from && from % 4096 == 0);
    last = to;
    const std::string name = l.size() > 73 ? l.substr(73) : "";
    if (from == at + 4096) {
      mine = l.find(" rw-p 00002000 08:05 77 ") != l.npos && name == "/data/app/com.example.app/lib/x86_64/libx.so" && to == at + 8192;
    }
    if (from <= at && at < to) here = to;
    if (from <= local && local < to) stack = name == "[stack]" || name.starts_with("[anon:stack_and_tls:");
    if (from <= function && function < to) code = std::string(rights) == "r-xp" && name == "[anon:host]";
    others |= name == "[anon:stack_and_tls:" + std::to_string(other.tid) + "]";
  }
  CHECK(mine && here == at + 4096 && stack && others && code);
  // Nothing of Windows: no path, no name of the host's files.
  std::string all = maps;
  for (const char* f : {"status", "stat", "cmdline", "mounts", "mountinfo", "environ", "limits"}) all += text(*v, std::string("/proc/self/") + f);
  CHECK(all.find('\\') == all.npos && all.find(".dll") == all.npos && all.find(".exe") == all.npos && all.find("C:") == all.npos);
}
