// External sampling profiler for Windows (no perf there): starts a command, then about every
// millisecond suspends each thread of the process and of its descendants (ProcessLauncher's
// application processes), walks its stack (StackWalk64 over the .pdata unwind tables MinGW
// emits), and writes one line per sample:
//   <pid> <tid> <leaf symbol outside the exe, or -> <rva> <rva> ...
// with the return addresses that fall in the main executable, leaf first. Waiting threads are
// sampled too (their leaf is NtWaitFor...); sample_report.py drops them, symbolises the RVAs
// with addr2line and prints self and inclusive time per function.
//
//   g++ -O2 -municode -o sample.exe tools/dev/sample.cpp -lpsapi -lwinmm -ldbghelp
//   sample.exe samples.txt build/apps/cli/anyandroid.exe exec ...
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

struct Proc {
  HANDLE h = nullptr;
  uintptr_t base = 0, end = 0;
  bool ok = false;
  int tries = 0;
};

static std::wstring quote(const wchar_t* a) {
  std::wstring s = L"\"";
  for (const wchar_t* p = a; *p; ++p) {
    if (*p == L'"') s += L'\\';
    s += *p;
  }
  return s + L"\"";
}

int wmain(int argc, wchar_t** argv) {
  if (argc < 3) return 2;
  std::wstring cmd;
  for (int i = 2; i < argc; ++i) {
    if (i > 2) cmd += L' ';
    cmd += quote(argv[i]);
  }
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return 3;
  std::wstring exe_name = argv[2];
  exe_name = exe_name.substr(exe_name.find_last_of(L"/\\") + 1);
  timeBeginPeriod(1);
  FILE* f = _wfopen(argv[1], L"w");
  std::map<DWORD, Proc> procs;
  std::set<DWORD> tree{pi.dwProcessId};
  std::vector<std::pair<DWORD, DWORD>> threads;  // (pid, tid)
  DWORD last_snap = 0;
  SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
  for (;;) {
    if (WaitForSingleObject(pi.hProcess, 1) == WAIT_OBJECT_0) break;
    if (GetTickCount() - last_snap > 200) {
      last_snap = GetTickCount();
      HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
      if (snap == INVALID_HANDLE_VALUE) continue;
      PROCESSENTRY32W pe{};
      pe.dwSize = sizeof pe;
      for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (tree.count(pe.th32ParentProcessID) && !tree.count(pe.th32ProcessID)) tree.insert(pe.th32ProcessID);
      }
      threads.clear();
      THREADENTRY32 te{};
      te.dwSize = sizeof te;
      for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (tree.count(te.th32OwnerProcessID)) threads.push_back({te.th32OwnerProcessID, te.th32ThreadID});
      }
      CloseHandle(snap);
    }
    for (auto [pid, tid] : threads) {
      Proc& p = procs[pid];
      if (!p.h) p.h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
      if (!p.h) continue;
      if (!p.ok && p.tries++ < 200) {
        HMODULE mods[1024];
        DWORD need = 0;
        if (EnumProcessModules(p.h, mods, sizeof mods, &need)) {
          for (DWORD k = 0; k < need / sizeof(HMODULE); ++k) {
            wchar_t name[MAX_PATH];
            if (GetModuleBaseNameW(p.h, mods[k], name, MAX_PATH) && _wcsicmp(name, exe_name.c_str()) == 0) {
              MODULEINFO mi;
              GetModuleInformation(p.h, mods[k], &mi, sizeof mi);
              p.base = uintptr_t(mi.lpBaseOfDll);
              p.end = p.base + mi.SizeOfImage;
              p.ok = need / sizeof(HMODULE) > 5;
            }
          }
        }
        if (p.ok) SymInitializeW(p.h, nullptr, TRUE);
      }
      if (!p.ok) continue;
      HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
      if (!th) continue;
      if (SuspendThread(th) != DWORD(-1)) {
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(th, &ctx)) {
          std::string ext = "-";
          if (!(ctx.Rip >= p.base && ctx.Rip < p.end)) {
            char buf[sizeof(SYMBOL_INFO) + 256];
            auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 255;
            DWORD64 disp = 0;
            ext = SymFromAddr(p.h, ctx.Rip, &disp, sym) ? std::string(sym->Name) : "?";
          }
          STACKFRAME64 sf{};
          sf.AddrPC.Offset = ctx.Rip;
          sf.AddrPC.Mode = AddrModeFlat;
          sf.AddrStack.Offset = ctx.Rsp;
          sf.AddrStack.Mode = AddrModeFlat;
          sf.AddrFrame.Offset = ctx.Rbp;
          sf.AddrFrame.Mode = AddrModeFlat;
          std::string line = std::to_string(pid) + " " + std::to_string(tid) + " " + ext;
          for (int d = 0; d < 96; ++d) {
            if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, p.h, th, &sf, &ctx, nullptr, SymFunctionTableAccess64,
                             SymGetModuleBase64, nullptr))
              break;
            uint64_t pc = sf.AddrPC.Offset;
            if (pc == 0) break;
            if (pc >= p.base && pc < p.end) {
              char b[24];
              std::snprintf(b, sizeof b, " %llx", (unsigned long long)(pc - p.base - (d ? 1 : 0)));
              line += b;
            }
          }
          line += "\n";
          std::fputs(line.c_str(), f);
        }
        ResumeThread(th);
      }
      CloseHandle(th);
    }
  }
  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  std::fclose(f);
  return int(code);
}
