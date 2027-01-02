#pragma once
// What the tests of whole parts of libc need of their device, on both architectures.
// The programs that the tests of posix_spawn start (ndk_children.c): this executable itself, as a process
// of its own. /data/copy writes its input to its output and ends with 5; /data/stay waits to be ended.
#include <windows.h>

#include <cstdint>
#include <string>
#include <initializer_list>
#include <optional>
#include <vector>

#include "bionic/bionic.h"
#include "vfs/vfs.h"

namespace aa::test {

inline void* start_child_program(const bionic::Program& program, int& error) {
  if (program.path != "/data/copy" && program.path != "/data/stay") {
    error = program.path == "/data/in.txt" ? 13 /* EACCES */ : 2 /* ENOENT */;
    return nullptr;
  }
  wchar_t self[4096];
  if (!GetModuleFileNameW(nullptr, self, 4096)) return error = 5 /* EIO */, nullptr;
  std::wstring line = L"\"" + std::wstring(self) + L"\" --as-child " + (program.path == "/data/copy" ? L"copy" : L"stay");
  std::vector<HANDLE> inherited;
  for (void* h : program.streams) {
    if (h) inherited.push_back(h);
  }
  SIZE_T size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
  std::vector<uint8_t> storage(size);
  STARTUPINFOEXW info{};
  info.StartupInfo.cb = sizeof info;
  info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  info.StartupInfo.hStdInput = program.streams[0];
  info.StartupInfo.hStdOutput = program.streams[1];
  info.StartupInfo.hStdError = program.streams[2];
  info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
  PROCESS_INFORMATION started{};
  const bool ok = InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &size) &&
                  (inherited.empty() || UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                                  inherited.data(), inherited.size() * sizeof(HANDLE), nullptr, nullptr)) &&
                  CreateProcessW(self, line.data(), nullptr, nullptr, !inherited.empty(),
                                 CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &info.StartupInfo, &started);
  if (!ok) return error = 5, nullptr;
  CloseHandle(started.hThread);
  return started.hProcess;
}

int run_input_method_child();  // test_input_method.cpp

// What the executable does with --as-child <name>.
inline int run_as_child(const std::string& name) {
  if (name == "input-method") return run_input_method_child();
  if (name == "stay") return Sleep(60000), 0;
  char buffer[4096];
  DWORD got = 0, written = 0;
  while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer, sizeof buffer, &got, nullptr) && got) {
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), buffer, got, &written, nullptr)) return 6;
  }
  return 5;
}

// The functions of a test library, called one by one: those that failed, with the line of the check.
template <typename Call>
std::string failures(std::initializer_list<const char*> names, Call call) {
  std::string failed;
  for (const char* name : names) {
    if (const int line = call(name)) failed += std::string(name) + " " + std::to_string(line) + " ";
  }
  return failed;
}
inline const std::initializer_list<const char*> kPlatformChecks = {
    "mount_tables", "nothing_kept",     "file_keys",      "watched_files", "crash_details", "allocator_options",
    "properties",   "heap_walk",        "several_messages", "thread_storage", "stack_guards", "system_calls",
    "log_lines"};  // ndk_platform.c
inline const std::initializer_list<const char*> kAndroidChecks = {"performance_hints", "system_health", "thermal_state"};  // ndk_android.c
inline const std::initializer_list<const char*> kUnwindChecks = {"stack_traces", "walks", "callbacks", "exceptions",
                                                                 "rethrown",     "forced", "described_code"};  // ndk_unwind.c
// The properties that ndk_platform.c expects.
inline void give_properties(bionic::Process& p) {
  p.property = [](const std::string& key) -> std::optional<std::string> {
    if (key == "ro.aa.first") return "one";
    if (key == "ro.build.version.sdk") return "37";
    if (key == "persist.log.tag.quiet") return "W";
    if (key == "log.tag.quiet") return "V";
    if (key == "log.tag.chatty") return "d";
    if (key == "log.tag.none") return "false";
    if (key == "log.tag.odd") return "x";
    return std::nullopt;
  };
  p.property_names = [] { return std::vector<std::string>{"ro.aa.first", "ro.build.version.sdk"}; };
}

// Android's /system/etc/hosts, and two lines more (ndk_dns.c).
inline void write_hosts(vfs::Vfs& fs) {
  const std::string lines =
      "127.0.0.1       localhost\n::1             ip6-localhost\n# a comment\n192.0.2.7\tbox.test box  crate # note\n192.0.2.8 box.test\n";
  fs.mkdir("/system/etc", 0755);
  fs.write_file("/system/etc/hosts", std::vector<uint8_t>(lines.begin(), lines.end()));
}

}  // namespace aa::test
