#pragma once

// The bionic shims (G4-J5, ADR-009): the libc, libm, libdl and liblog entry points an Android
// x86_64 shared object imports, as System V AMD64 functions (AA_SYSV) over AnyAndroid's own
// services instead of Linux system calls:
//  - files go through the process's virtual file system (ADR-005), so a descriptor a .so opens is
//    the same one the libcore sees, with Linux errno values;
//  - liblog writes to a sink (logcat format by default), libdl to the ELF Linker;
//  - types that differ between bionic's LP64 ABI and Windows' LLP64 (long, off_t, struct stat,
//    struct timespec, va_list, long double) are converted at the boundary.
// Constants and messages follow bionic and liblog at android-17.0.0_r1 (pthread.h, dlfcn.h,
// sys/stat.h, private/bionic_fortify.h, liblog/logger_write.cpp).
//
// What is not here yet: ELF TLS and %fs (stack protector, G4-J8), threads (pthread_create),
// signals, sockets, mmap, locale, wide characters, scanf. An import the shims do not provide
// stays unresolved and the load fails as bionic reports it ("cannot locate symbol").

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aa::vfs {
class Vfs;
}
namespace aa::elf {
class Linker;
}

namespace aa::bionic {

// The process the shims serve. Every field is optional: without a VFS, file functions fail with
// ENOENT/EBADF; without a Linker, dlopen fails.
struct Process {
  vfs::Vfs* vfs = nullptr;
  elf::Linker* linker = nullptr;
  // liblog's output (priority 2-7 as android/log.h, tag, message). Default: stderr, logcat format.
  std::function<void(int priority, std::string_view tag, std::string_view message)> log;
  // abort(), FORTIFY and __android_log_assert end here with their message; must not return.
  // Default: the message on stderr, then std::abort().
  std::function<void(const std::string& message)> fatal;
  // Runs `work` (a VFS access) under the lock that guards the VFS for the rest of the process
  // (in a runtime: the GIL, which native code runs without; rt::NativeAccess). Default: none.
  std::function<void(const std::function<void()>& work)> locked;
  // android.permission.INTERNET: without it socket(AF_INET, AF_INET6) fails with EACCES and
  // getaddrinfo with EAI_NODATA, as on Android.
  bool internet = true;
  // The application's uid (getuid, geteuid; getgid as its own group), and the environment the
  // process starts with (environ, getenv): Android's, as the libcore sees it.
  int uid = 10000;
  std::vector<std::pair<std::string, std::string>> environment;
  // The system properties (__system_property_get, _find, _read_callback): the value of a key,
  // none when unset. Default: no property at all.
  std::function<std::optional<std::string>(const std::string& key)> property;
};

// The process's name as native code sees it (__progname, getprogname): "app_process64" until
// the runtime names the process (Process.setArgV0, as zygote renames argv[0] for an app).
void set_program_name(std::string_view name);

// Installs `process` for every shim (replaces the previous one). Not thread-safe against shims
// running at the same time.
void attach(Process process);

// The shim for `name` (a function or a data object such as stdout), or nullptr: the host part of
// an elf::Linker's ImportResolver.
void* lookup(std::string_view name);

// Whether `name` is one of the libraries the shims stand for (libc.so, libm.so, libdl.so,
// liblog.so and libz.so, by DT_NEEDED name or path): the Linker satisfies such a dependency with the host.
bool is_system_library(std::string_view name);

// The calling thread's errno as the .so sees it (Linux values).
int& error_number();

}  // namespace aa::bionic
