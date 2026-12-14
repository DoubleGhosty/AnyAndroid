// android.os.Debug natives that describe the device's memory (android_os_Debug.cpp). The device
// is the host: its physical memory and page file stand for /proc/meminfo.
#include <windows.h>
// GetProcessMemoryInfo as kernel32's K32GetProcessMemoryInfo (no psapi.lib).
#define PSAPI_VERSION 2
#include <psapi.h>

#include <cstdint>
#include <cstring>

#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::NativeArgs;
using rt::Runtime;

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
  r.bind("Landroid/os/Debug;", "getNativeHeapFreeSize", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(0);
  }, rt::ApiStatus::kPartial, "aucune mémoire libre comptée dans le tas");
}

}  // namespace aa::bridge
