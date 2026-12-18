// The bionic shims (runtime/bionic, G4-J5) as an NDK library uses them: libaa_bionictest.so, built
// by clang and lld for x86_64-linux-android26 from tests/native/elf/bionic.c, names libc.so,
// libm.so, libdl.so and liblog.so in its DT_NEEDED and is loaded by the ELF Linker with the shims
// as the host. Its functions call printf formatting (System V va_list, binary128 long double,
// arguments on the stack), the heap, strings, libm, files on the VFS (shared descriptors, Linux
// errno), mutexes and condition variables across threads, clocks, libdl and liblog. FORTIFY and
// abort end in the fatal handler: those calls run on a thread of their own that the handler ends.
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "bionic/bionic.h"
#include "bionic/internal.h"
#include "common/clock.h"
#include "elf/elf_loader.h"
#include "test.h"
#include "vfs/vfs.h"

using namespace aa;

namespace {

std::vector<uint8_t> read_lib(const std::string& name) {
  std::ifstream in(std::string(AA_ELF_TEST_DIR) + "/" + name, std::ios::binary);
  if (!in) return {};
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

struct Logged {
  int priority;
  std::string tag, message;
};

// A process for the tests: a VFS with a writable /data, a Linker whose host is the shims, the
// log and fatal handlers recording what they get.
struct Fixture {
  std::filesystem::path dir;
  vfs::Vfs vfs;
  elf::Linker linker{[](const std::string& name) { return read_lib(name); },
                     [](std::string_view sym) { return bionic::lookup(sym); },
                     [](std::string_view name) { return bionic::is_system_library(name); }};
  std::vector<Logged> logs;
  std::string fatal;

  Fixture() {
    dir = std::filesystem::temp_directory_path() / ("aa-bionic-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(dir);
    vfs.mount("/data", vfs::host_mount(dir, false));
    vfs.mount("/dev", vfs::dev_mount());
    bionic::Process p;
    p.vfs = &vfs;
    p.linker = &linker;
    p.log = [this](int priority, std::string_view tag, std::string_view message) {
      logs.push_back({priority, std::string(tag), std::string(message)});
    };
    p.fatal = [this](const std::string& message) {
      fatal = message;
      ExitThread(0);  // only ever reached on a thread made by fatal_message()
    };
    p.property = [](const std::string& key) -> std::optional<std::string> {
      if (key == "ro.aa.test") return std::string("oui");
      return std::nullopt;
    };
    bionic::attach(std::move(p));
  }
  ~Fixture() {
    bionic::attach({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }

  // Runs `f` on a thread of its own and returns the fatal message it ended with ("" if none).
  template <typename F>
  std::string fatal_message(F f) {
    fatal.clear();
    struct Call {
      F* f;
    } call{&f};
    HANDLE t = CreateThread(
        nullptr, 0,
        [](void* arg) -> DWORD {
          (*static_cast<Call*>(arg)->f)();
          return 0;
        },
        &call, 0, nullptr);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    return fatal;
  }
};

template <typename F>
F fn(elf::Library& lib, const char* name) {
  void* p = lib.symbol(name);
  CHECK(p != nullptr);
  return reinterpret_cast<F>(p);
}

template <typename F>
F shim(const char* name) {
  void* p = bionic::lookup(name);
  CHECK(p != nullptr);
  return reinterpret_cast<F>(p);
}

using Format = int(AA_SYSV*)(char*, size_t);

// The text a format_* function wrote; its result must be that text's length.
std::string formatted(elf::Library& lib, const char* name) {
  char out[512] = {};
  int n = fn<Format>(lib, name)(out, sizeof(out));
  CHECK_EQ(size_t(n), std::strlen(out));
  return out;
}

}  // namespace

TEST(bionic_loads_an_ndk_library_against_the_shims) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_bionictest.so");
  // Its system dependencies are the shims: only the library itself was loaded.
  CHECK_EQ(f.linker.libraries().size(), size_t(1));
  CHECK_EQ(lib.needed().size(), size_t(4));
  // The shims' libraries and the NDK's platform libraries; an application's own is not one.
  for (const char* name : {"libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libandroid.so", "libEGL.so"}) {
    CHECK(bionic::is_system_library(name));
    CHECK(bionic::is_system_library(std::string("/system/lib64/") + name));
  }
  CHECK(!bionic::is_system_library("libnative.so"));
  CHECK(!bionic::is_system_library("libcrypto.so"));
  CHECK(bionic::lookup("inflate") != nullptr);  // libz.so
  CHECK(bionic::lookup("environ") != nullptr);
  CHECK(bionic::lookup("getrlimit") != nullptr);
  CHECK(bionic::lookup("prlimit64") != nullptr);
  CHECK(bionic::lookup("malloc") != nullptr);
  CHECK(bionic::lookup("nowhere") == nullptr);
}

TEST(bionic_formats_like_bionic) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_bionictest.so");
  CHECK_EQ(formatted(lib, "format_numbers"),
           std::string("-7|9000000000|-9000000001|4000000000|ff| 3.14|1.234568e+04|0.0001|%|z|ab  |abc|(null)|0x1234|0x0|42|44|-002.500"));
  CHECK_EQ(formatted(lib, "format_long_double"), std::string("1.500000 -1.0e+300 7"));
  CHECK_EQ(formatted(lib, "format_many"), std::string("1 2 3 4 5 6 7 8 1.0 2.0 3.0 4.0 5.0 6.0 7.0 8.0 9.0 10.0"));
  CHECK_EQ(formatted(lib, "format_va_list"), std::string("va-42-0.50"));
  CHECK_EQ(formatted(lib, "format_errno"), std::string("No such file or directory"));
  CHECK_EQ(formatted(lib, "format_asprintf"), std::string("x=12"));
  char out[16] = {};
  CHECK_EQ(fn<int(AA_SYSV*)(char*)>(lib, "format_truncated")(out), 10);  // the full length
  CHECK_EQ(std::string(out), std::string("abcde"));
  CHECK_EQ(f.fatal_message([&] { fn<int(AA_SYSV*)()>(lib, "format_n")(); }),
           std::string("FORTIFY: %n not allowed on Android"));
}

TEST(bionic_heap_strings_and_math) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_bionictest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "memory")(), 0);
  CHECK_EQ(fn<long long(AA_SYSV*)()>(lib, "strings")(), 0LL);
  CHECK_EQ(fn<long long(AA_SYSV*)()>(lib, "math")(), 0LL);
  // binary128 narrowing: exact values, rounding to nearest even, infinities.
  auto q = [](double d) {  // d as binary128 (exactly representable)
    uint64_t bits;
    std::memcpy(&bits, &d, 8);
    uint64_t sign = bits >> 63, exp = (bits >> 52) & 0x7ff, frac = bits & ((1ULL << 52) - 1);
    uint64_t hi = sign << 63 | (exp == 0x7ff ? 0x7fffULL : exp - 1023 + 16383) << 48 | frac >> 4;
    uint64_t lo = frac << 60;
    return std::pair<uint64_t, uint64_t>(lo, hi);
  };
  for (double d : {1.5, -2.25, 1e300, -1e-300, 3.141592653589793}) {
    auto [lo, hi] = q(d);
    CHECK_EQ(bionic::binary128_to_double(lo, hi), d);
  }
}

TEST(bionic_files_share_the_vfs) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_bionictest.so");
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "files")("/data"), 0);
  CHECK(std::filesystem::is_directory(f.dir / "sub"));
  CHECK(!std::filesystem::exists(f.dir / "sub" / "file.txt"));
  // A descriptor the host opened on the VFS (as the libcore does) is read by the library.
  f.vfs.write_file("/data/shared.txt", std::vector<uint8_t>{'j', 'a', 'v', 'a'});
  int fd = f.vfs.open("/data/shared.txt", vfs::kO_RDONLY, 0);
  char buf[8] = {};
  CHECK_EQ(fn<long long(AA_SYSV*)(int, char*, size_t)>(lib, "read_descriptor")(fd, buf, sizeof(buf)), 4LL);
  CHECK_EQ(std::string(buf), std::string("java"));
  f.vfs.close(fd);
}

TEST(bionic_system_properties) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_bionictest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "properties")(), 0);
}

TEST(bionic_threads_and_clocks) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_bionictest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "mutexes")(), 0);
  // A thread waits on the condition variable; this one sets the flag.
  auto wait_flag = fn<int(AA_SYSV*)()>(lib, "wait_flag");
  std::atomic<int> seen{0};
  std::thread waiter([&] { seen = wait_flag(); });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK_EQ(seen.load(), 0);
  fn<void(AA_SYSV*)(int)>(lib, "set_flag")(9);
  waiter.join();
  CHECK_EQ(seen.load(), 9);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "try_lock")(), 0);

  auto monotonic = fn<long long(AA_SYSV*)()>(lib, "monotonic_millis");
  long long a = monotonic();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  long long b = monotonic();
  CHECK(b - a >= 15);
  long long host = clock::monotonic_nanos() / 1000000;  // the runtime's own monotonic clock
  CHECK(host >= b && host - b < 1000);
  long long wall = fn<long long(AA_SYSV*)()>(lib, "wall_seconds")();
  CHECK(wall - clock::unix_millis() / 1000 <= 1 && clock::unix_millis() / 1000 - wall <= 1);
}

TEST(bionic_dl_log_and_exit_handlers) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_bionictest.so");
  char error[256] = {};
  CHECK_EQ(fn<int(AA_SYSV*)(char*, size_t)>(lib, "dynamic")(error, sizeof(error)), 0);
  CHECK_EQ(std::string(error), std::string("dlopen failed: library \"libnope.so\" not found"));
  CHECK(f.linker.find_loaded("libaa_elfdep.so") != nullptr);

  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "log_messages")(), 0);
  CHECK_EQ(f.logs.size(), size_t(2));
  CHECK_EQ(f.logs[0].priority, 4);
  CHECK_EQ(f.logs[0].tag, std::string("bionic-test"));
  CHECK_EQ(f.logs[0].message, std::string("value=42 ok"));
  CHECK_EQ(f.logs[1].priority, 6);
  CHECK_EQ(f.logs[1].message, std::string("plain"));

  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "register_exit")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "finalized_value")(), 0);
  void* dso = fn<void*(AA_SYSV*)()>(lib, "dso")();
  shim<void(AA_SYSV*)(void*)>("__cxa_finalize")(reinterpret_cast<char*>(dso) + 1);  // another object's
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "finalized_value")(), 0);
  shim<void(AA_SYSV*)(void*)>("__cxa_finalize")(dso);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "finalized_value")(), 5);
}

TEST(bionic_fortify_and_abort_end_the_process) {
  Fixture f;
  char small[4];
  CHECK_EQ(f.fatal_message([&] { shim<char*(AA_SYSV*)(char*, const char*, size_t)>("__strcpy_chk")(small, "toolong", 4); }),
           std::string("FORTIFY: strcpy: prevented write past end of 4-byte buffer"));
  CHECK_EQ(f.fatal_message([&] { shim<void*(AA_SYSV*)(void*, const void*, size_t, size_t)>("__memcpy_chk")(small, "abcdef", 6, 4); }),
           std::string("FORTIFY: memcpy: prevented 6-byte write into 4-byte buffer"));
  CHECK_EQ(f.fatal_message([&] { shim<size_t(AA_SYSV*)(const char*, size_t)>("__strlen_chk")("abcd", 4); }),
           std::string("FORTIFY: strlen: detected read past end of buffer"));
  CHECK_EQ(f.fatal_message([&] { shim<void(AA_SYSV*)()>("abort")(); }), std::string("abort() called"));
  CHECK_EQ(f.fatal_message([&] { shim<void(AA_SYSV*)(const char*, int, const char*, const char*)>("__assert2")("a.c", 12, "f", "x > 0"); }),
           std::string("a.c:12: f: assertion \"x > 0\" failed"));
  CHECK_EQ(f.fatal_message([&] { shim<int(AA_SYSV*)(const char*, int)>("__open_2")("/data/x", 0100); }),
           std::string("FORTIFY: open: called with O_CREAT/O_TMPFILE but no mode"));
  // Within bounds, the checked functions do their work.
  char ok[8] = {};
  CHECK_EQ(f.fatal_message([&] { shim<char*(AA_SYSV*)(char*, const char*, size_t)>("__strcpy_chk")(ok, "fits", 8); }),
           std::string());
  CHECK_EQ(std::string(ok), std::string("fits"));
}

// What libc++_shared.so and other NDK libraries need beyond the basics (libaa_posixtest.so,
// built with a stack protector): locales, multibyte and wide characters, sscanf, directories and
// paths, read-write locks and timed waits, sysconf, strftime, dl_iterate_phdr, syscall, __sF.
TEST(bionic_posix_locales_wide_scanf_directories) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_posixtest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "locales")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "wide")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "scanning")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "directories")("/data"), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "locks")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "misc")(), 0);
}

// What Chromium's Cronet needs of libc (libaa_eventstest.so, stack protector): eventfd (counter,
// EFD_SEMAPHORE, EAGAIN), epoll (errors, level-triggered readiness of eventfds and pipes, the
// timeout, EPOLLONESHOT, a closed descriptor, a wake from another thread), timerfd (one-shot,
// periodic counts, settime's reset, TFD_TIMER_ABSTIME, gettime, in an epoll set), then condition
// variables on CLOCK_MONOTONIC, fnmatch, _ctype_, mkstemp, statfs, uname, sigaction,
// CMSG_NXTHDR, getifaddrs and if_nametoindex, wide characters on a FILE, fork and waitpid.
TEST(bionic_events_timers_cronet_imports) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_eventstest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "eventfds")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "epolls")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "timerfds")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "cronet_imports")("/data"), 0);
}

// Native threads, memory mappings and sockets of the shims (libaa_posixtest.so).
TEST(bionic_posix_threads_mappings_sockets) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_posixtest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "threads")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "mappings")("/data"), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "sockets")(), 0);
}
