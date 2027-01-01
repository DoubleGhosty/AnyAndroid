#include "vfs/host_threads.h"

#include <windows.h>

#include <algorithm>
#include <atomic>

#include <tlhelp32.h>

namespace aa::vfs {

namespace {

std::atomic<uint32_t> g_leader{0};

// By NtGetNextThread, which walks this process alone where Toolhelp takes a picture of every thread of the machine.
// False when a thread could not be asked.
bool walk_threads(std::vector<uint32_t>& ids) {
  using NextThread = LONG(NTAPI*)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, PHANDLE);
  static const auto next_thread = reinterpret_cast<NextThread>(
      reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNextThread")));
  if (!next_thread) return false;
  constexpr LONG kNoMoreEntries = LONG(0x8000001A);
  HANDLE current = nullptr, next = nullptr;
  LONG status = 0;
  bool complete = true;
  while (complete && (status = next_thread(GetCurrentProcess(), current, MAXIMUM_ALLOWED, 0, 0, &next)) == 0) {
    if (current) CloseHandle(current);
    current = next;
    // A thread that has ended stays in the list while somebody holds a handle to it.
    const DWORD wait = WaitForSingleObject(current, 0);
    if (wait == WAIT_TIMEOUT) {
      const DWORD id = GetThreadId(current);
      if (id) ids.push_back(id);
      else complete = false;
    } else if (wait != WAIT_OBJECT_0) {
      complete = false;
    }
  }
  if (current) CloseHandle(current);
  return complete && status == kNoMoreEntries;
}

void snapshot_threads(std::vector<uint32_t>& ids) {
  const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (all == INVALID_HANDLE_VALUE) return;
  THREADENTRY32 e{};
  e.dwSize = sizeof e;
  for (BOOL more = Thread32First(all, &e); more; more = Thread32Next(all, &e)) {
    if (e.th32OwnerProcessID == GetCurrentProcessId()) ids.push_back(e.th32ThreadID);
  }
  CloseHandle(all);
}

}  // namespace

std::vector<uint32_t> thread_ids() {
  std::vector<uint32_t> ids;
  if (!walk_threads(ids)) {
    ids.clear();
    snapshot_threads(ids);
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

bool is_own_thread(uint32_t tid) {
  if (tid == 0) return false;
  if (tid == GetCurrentThreadId()) return true;
  // One thread asked, not all of them listed. Ended, it may still have a handle and an owner.
  const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, tid);
  if (!thread) {
    if (GetLastError() != ERROR_ACCESS_DENIED) return false;
    const std::vector<uint32_t> ids = thread_ids();
    return std::binary_search(ids.begin(), ids.end(), tid);
  }
  const bool own = GetProcessIdOfThread(thread) == GetCurrentProcessId() && WaitForSingleObject(thread, 0) == WAIT_TIMEOUT;
  CloseHandle(thread);
  return own;
}

void set_leader_thread(uint32_t tid) {
  uint32_t none = 0;
  g_leader.compare_exchange_strong(none, tid);
}

uint32_t leader_thread() {
  if (const uint32_t known = g_leader.load(); known && is_own_thread(known)) return known;
  static const uint32_t oldest = [] {
    uint32_t found = GetCurrentThreadId();
    uint64_t first = ~uint64_t(0);
    for (uint32_t tid : thread_ids()) {
      const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
      FILETIME created, ended, kernel, user;
      if (thread && GetThreadTimes(thread, &created, &ended, &kernel, &user)) {
        const uint64_t at = uint64_t(created.dwHighDateTime) << 32 | created.dwLowDateTime;
        if (at < first) first = at, found = tid;
      }
      if (thread) CloseHandle(thread);
    }
    return found;
  }();
  return oldest;
}

}  // namespace aa::vfs
