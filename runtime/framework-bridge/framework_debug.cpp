// android.os.Debug natives that describe the device's memory (android_os_Debug.cpp). The device
// is the host: its physical memory and page file stand for /proc/meminfo.
#include <windows.h>
// GetProcessMemoryInfo as kernel32's K32GetProcessMemoryInfo (no psapi.lib).
#define PSAPI_VERSION 2
#include <psapi.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>

#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::NativeArgs;
using rt::Runtime;

namespace {

// What the application's own process holds in physical memory, in kB: its private pages, and
// the pages it can share (images of programs, mapped files). Windows does not tell how many
// processes share a page: those are in the RSS, not in the PSS.
struct ProcessMemory {
  int64_t own = 0, shareable = 0;
};
ProcessMemory process_memory() {
  PROCESS_MEMORY_COUNTERS_EX c{};
  c.cb = sizeof(c);
  if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof(c))) return {};
  const int64_t resident = int64_t(c.WorkingSetSize / 1024);
  const int64_t own = std::min(resident, int64_t(c.PrivateUsage / 1024));
  return {own, resident - own};
}

// The first values of a long[] that may be null or shorter.
void store_longs(Runtime& rt, rt::Handle array, std::initializer_list<int64_t> values) {
  if (array == rt::kNull) return;
  rt::ArrayObject& out = rt.array(array, "long[]");
  size_t i = 0;
  for (int64_t v : values) {
    if (i >= out.length) return;
    std::memcpy(&out.data[i++ * 8], &v, 8);
  }
}

bool own_process(int32_t pid) { return uint32_t(pid) == GetCurrentProcessId(); }

// android_os_Debug_getDirtyPagesPid: the private pages under "native", the others under "other"
// as an unknown mapping (otherStats[OTHER_UNKNOWN_MAP]); no page swapped out, no graphics memory.
void fill_memory_info(Runtime& rt, rt::Handle info) {
  rt::Object& o = rt.nonnull(info, "MemoryInfo");
  const ProcessMemory m = process_memory();
  const std::pair<const char*, int64_t> values[] = {
      {"nativePss", m.own},       {"nativeRss", m.own},         {"nativePrivateDirty", m.own},
      {"otherRss", m.shareable},  {"otherSharedClean", m.shareable}};
  for (const char* part : {"dalvik", "native", "other"}) {
    for (const char* what : {"Pss", "SwappablePss", "Rss", "PrivateDirty", "SharedDirty", "PrivateClean", "SharedClean",
                             "SwappedOut", "SwappedOutPss"}) {
      const std::string name = std::string(part) + what;
      auto known = std::find_if(std::begin(values), std::end(values), [&](const auto& v) { return name == v.first; });
      o.fields.at(find_field(o.klass, name, "I")->slot) = known == std::end(values) ? 0u : uint32_t(int32_t(known->second));
    }
  }
  constexpr size_t kUnknownMap = 13, kCategories = 9, kRss = 2, kSharedClean = 6;  // Debug.MemoryInfo
  rt::ArrayObject& stats = rt.array(rt::Handle(o.fields.at(find_field(o.klass, "otherStats", "[I")->slot)), "int[]");
  std::fill(stats.data.begin(), stats.data.end(), uint8_t(0));
  const int32_t shareable = int32_t(m.shareable);
  for (size_t at : {kUnknownMap * kCategories + kRss, kUnknownMap * kCategories + kSharedClean}) {
    if (at < stats.length) std::memcpy(&stats.data[at * 4], &shareable, 4);
  }
}

}  // namespace

void register_framework_debug(rt::NativeRegistry& r) {
  // getMemInfo: the MEMINFO_* values of /proc/meminfo in kB (SysMemInfo). From the host:
  // MemTotal, MemFree and MemAvailable (available physical memory), SwapTotal and SwapFree
  // (the page file beyond physical memory); the kernel's other counters have no equivalent and
  // are 0.
  r.bind("Landroid/os/Debug;", "getMemInfo", "([J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    constexpr int kTotal = 0, kFree = 1, kSwapTotal = 8, kSwapFree = 9, kAvailable = 19, kCount = 29;
    if (a.h(0) == rt::kNull) rt.throw_npe("out == null");
    rt::ArrayObject& out = rt.array(a.h(0), "long[]");
    if (out.length < kCount) rt.throw_new("Ljava/lang/RuntimeException;", "outLen < MEMINFO_COUNT");
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (!GlobalMemoryStatusEx(&m)) rt.throw_new("Ljava/lang/RuntimeException;", "SysMemInfo read failed");
    int64_t values[kCount] = {};
    values[kTotal] = int64_t(m.ullTotalPhys / 1024);
    values[kFree] = int64_t(m.ullAvailPhys / 1024);
    values[kAvailable] = int64_t(m.ullAvailPhys / 1024);
    values[kSwapTotal] = m.ullTotalPageFile > m.ullTotalPhys ? int64_t((m.ullTotalPageFile - m.ullTotalPhys) / 1024) : 0;
    values[kSwapFree] = m.ullAvailPageFile > m.ullAvailPhys ? int64_t((m.ullAvailPageFile - m.ullAvailPhys) / 1024) : 0;
    for (int i = 0; i < kCount; ++i) std::memcpy(&out.data[size_t(i) * 8], &values[i], 8);
    return 0;
  });
  // getNativeHeapSize, getNativeHeapAllocatedSize, getNativeHeapFreeSize: mallinfo's arena,
  // uordblks and fordblks in Android. Here native allocations (the bionic shims' malloc, the
  // runtime's own) share the host process's private memory, which stands for the heap: its
  // size and what is allocated are that commit charge, nothing is counted as free.
  auto private_bytes = []() -> int64_t {
    PROCESS_MEMORY_COUNTERS_EX c{};
    c.cb = sizeof(c);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof(c))) return 0;
    return int64_t(c.PrivateUsage);
  };
  r.bind("Landroid/os/Debug;", "getNativeHeapSize", "()J", [private_bytes](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(private_bytes());
  }, rt::ApiStatus::kPartial, "mémoire privée du processus hôte");
  r.bind("Landroid/os/Debug;", "getNativeHeapAllocatedSize", "()J", [private_bytes](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(private_bytes());
  }, rt::ApiStatus::kPartial, "mémoire privée du processus hôte");
  const char* debug = "Landroid/os/Debug;";
  constexpr auto kPartial = rt::ApiStatus::kPartial;
  const char* note = "mémoire physique du processus hôte ; les autres processus et le partage des pages ne sont pas connus";
  r.bind(debug, "getMemoryInfo", "(Landroid/os/Debug$MemoryInfo;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    fill_memory_info(rt, a.h(0));
    return 0;
  }, kPartial, note);
  r.bind(debug, "getMemoryInfo", "(ILandroid/os/Debug$MemoryInfo;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!own_process(a.i32(0))) return rt::ret_bool(false);
    fill_memory_info(rt, a.h(1));
    return rt::ret_bool(true);
  }, kPartial, note);
  r.bind(debug, "getPss", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(process_memory().own); },
         kPartial, note);
  // The USS, the swapped PSS and the RSS; then the graphics memory, none.
  r.bind(debug, "getPss", "(I[J[J)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!own_process(a.i32(0))) return rt::ret_long(0);
    const ProcessMemory m = process_memory();
    store_longs(rt, a.h(1), {m.own, 0, m.own + m.shareable});
    store_longs(rt, a.h(2), {0, 0, 0, 0});
    return rt::ret_long(m.own);
  }, kPartial, note);
  auto resident = [] {
    const ProcessMemory m = process_memory();
    return rt::ret_long(m.own + m.shareable);
  };
  r.bind(debug, "getRss", "()J", [resident](Runtime&, NativeArgs&) -> uint64_t { return resident(); }, kPartial, note);
  r.bind(debug, "getRss", "(I[J)J", [resident](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!own_process(a.i32(0))) return rt::ret_long(0);
    store_longs(rt, a.h(1), {0, 0, 0, 0});
    return resident();
  }, kPartial, note);
  r.bind("Landroid/os/Debug;", "getNativeHeapFreeSize", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(0);
  }, rt::ApiStatus::kPartial, "aucune mémoire libre comptée dans le tas");
}

}  // namespace aa::bridge
