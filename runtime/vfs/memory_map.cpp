// fs/proc/task_mmu.c of Linux 6.12 over VirtualQuery and the working set.
#include "vfs/memory_map.h"

#include <windows.h>
// GetProcessMemoryInfo as kernel32's (no psapi.lib); after windows.h.
#define PSAPI_VERSION 2
#include <psapi.h>

#include <algorithm>
#include <cstdio>
#include <set>

#include "vfs/host_threads.h"
#include "vfs/process_view.h"

namespace aa::vfs {

namespace {

constexpr uint64_t kPage = 4096;

bool joins(const MemoryRegion& a, const MemoryRegion& b) {
  return a.end == b.begin && a.read == b.read && a.write == b.write && a.execute == b.execute && a.shared == b.shared &&
         a.name == b.name && a.inode == b.inode && a.device == b.device &&
         (a.inode ? a.offset + (a.end - a.begin) == b.offset : a.offset == b.offset);
}

}  // namespace

std::string stack_name(uint32_t tid) {
  return tid == leader_thread() ? "[stack]" : "[anon:stack_and_tls:" + std::to_string(tid) + "]";
}

Stack stack_of_thread(uint32_t tid) {
  using Query = LONG(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
  static const auto query = reinterpret_cast<Query>(
      reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
  struct Basic {  // THREAD_BASIC_INFORMATION
    LONG exit_status;
    void* teb;
    uint64_t process, thread;
    ULONG_PTR affinity;
    LONG priority, base_priority;
  } basic{};
  Stack stack;
  const HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, tid);
  if (!thread) return stack;
  constexpr size_t kDeallocationStack = 0x1478;  // TEB::DeallocationStack
  NT_TIB tib{};
  uint64_t low = 0;
  SIZE_T got = 0;
  // By ReadProcessMemory: the thread may end, and its TEB with it.
  if (query && query(thread, 0, &basic, sizeof basic, nullptr) == 0 && basic.teb &&
      ReadProcessMemory(GetCurrentProcess(), basic.teb, &tib, sizeof tib, &got) &&
      ReadProcessMemory(GetCurrentProcess(), static_cast<uint8_t*>(basic.teb) + kDeallocationStack, &low, sizeof low, &got)) {
    stack = {low, reinterpret_cast<uint64_t>(tib.StackBase)};
  }
  CloseHandle(thread);
  return stack;
}

std::vector<MemoryRegion> memory_map() {
  std::vector<MappedPart> parts;
  const ProcessView& view = process_view();
  if (view.mappings) parts = view.mappings();
  // A thread that runs translated code has the stack of that code (runtime/arm64): the other is the host's.
  std::set<std::string> named;
  for (const MappedPart& p : parts) named.insert(p.name);
  for (uint32_t tid : thread_ids()) {
    const Stack s = stack_of_thread(tid);
    if (s.low >= s.high) continue;
    MappedPart p;
    p.begin = s.low;
    p.end = s.high;
    p.name = stack_name(tid);
    if (named.count(p.name)) p.name = "[anon:host]";
    parts.push_back(std::move(p));
  }
  std::sort(parts.begin(), parts.end(), [](const MappedPart& a, const MappedPart& b) { return a.begin < b.begin; });

  std::vector<MemoryRegion> map;
  size_t next = 0;  // the first part that does not end before the address
  MEMORY_BASIC_INFORMATION info{};
  for (uint64_t at = 0; VirtualQuery(reinterpret_cast<void*>(at), &info, sizeof info) == sizeof info;) {
    const uint64_t end = reinterpret_cast<uint64_t>(info.BaseAddress) + info.RegionSize;
    if (end <= at) break;
    if (info.State == MEM_FREE) {
      at = end;
      continue;
    }
    MemoryRegion r;
    const DWORD protect = info.State == MEM_COMMIT && !(info.Protect & PAGE_GUARD) ? info.Protect & 0xFF : DWORD(PAGE_NOACCESS);
    r.write = protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
    r.execute = protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
    r.read = r.write || (protect & (PAGE_READONLY | PAGE_EXECUTE_READ));
    while (at < end) {
      while (next < parts.size() && parts[next].end <= at) ++next;
      const MappedPart* part = next < parts.size() && parts[next].begin < end ? &parts[next] : nullptr;
      MemoryRegion piece = r;
      piece.begin = at;
      if (part && part->begin <= at) {
        piece.end = std::min(end, part->end);
        piece.name = part->name;
        piece.shared = part->shared;
        piece.inode = part->inode;
        piece.device = part->device;
        if (part->inode) piece.offset = part->offset + (at - part->begin);
        piece.execute |= part->code && piece.read;
      } else {
        piece.end = part ? part->begin : end;
        if (info.Type != MEM_PRIVATE) piece.name = "[anon:host]";
      }
      at = piece.end;
      if (!map.empty() && joins(map.back(), piece)) map.back().end = piece.end;
      else map.push_back(std::move(piece));
    }
  }
  return map;
}

std::string maps_text(const std::vector<MemoryRegion>& regions) {
  std::string s;
  for (const MemoryRegion& r : regions) {
    char line[160];
    const uint32_t major = uint32_t(r.device >> 8 & 0xFFF), minor = uint32_t((r.device & 0xFF) | (r.device >> 12 & 0xFFF00));
    int n = std::snprintf(line, sizeof line, "%08llx-%08llx %c%c%c%c %08llx %02x:%02x %llu ", static_cast<unsigned long long>(r.begin),
                          static_cast<unsigned long long>(r.end), r.read ? 'r' : '-', r.write ? 'w' : '-', r.execute ? 'x' : '-',
                          r.shared ? 's' : 'p', static_cast<unsigned long long>(r.offset), major, minor,
                          static_cast<unsigned long long>(r.inode));
    s.append(line, size_t(n));
    if (!r.name.empty()) {
      constexpr int kWidth = 25 + 8 * 6 - 1;  // show_vma_header_prefix, then seq_pad's space
      if (n < kWidth) s.append(size_t(kWidth - n), ' ');
      s += ' ';
      for (char c : r.name) s += c == '\n' ? "\\012" : std::string(1, c);
    }
    s += '\n';
  }
  return s;
}

ResidentMemory resident_memory() {
  ResidentMemory m;
  std::vector<ULONG_PTR> buffer(1 << 16);
  for (int attempt = 0; attempt < 8; ++attempt) {
    if (QueryWorkingSet(GetCurrentProcess(), buffer.data(), DWORD(buffer.size() * sizeof buffer[0]))) {
      const size_t count = std::min(size_t(buffer[0]), buffer.size() - 1);
      for (size_t i = 1; i <= count; ++i) {
        PSAPI_WORKING_SET_BLOCK page;
        page.Flags = buffer[i];
        m.total += kPage;
        if (!page.Shared) m.anonymous += kPage;
        if (page.ShareCount > 1) m.shared += kPage;
        m.proportional += kPage / std::max<uint64_t>(page.ShareCount, 1);  // at most 7, as Windows counts them
      }
      return m;
    }
    if (GetLastError() != ERROR_BAD_LENGTH) break;
    buffer.resize(size_t(buffer[0]) + (size_t(buffer[0]) >> 3) + 4096);  // it may have grown since
  }
  return m;
}

}  // namespace aa::vfs
