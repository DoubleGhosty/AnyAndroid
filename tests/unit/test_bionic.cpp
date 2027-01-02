// The bionic shims (runtime/bionic, G4-J5) as an NDK library uses them: libaa_bionictest.so, built
// by clang and lld for x86_64-linux-android26 from tests/native/elf/bionic.c, names libc.so,
// libm.so, libdl.so and liblog.so in its DT_NEEDED and is loaded by the ELF Linker with the shims
// as the host. Its functions call printf formatting (System V va_list, binary128 long double,
// arguments on the stack), the heap, strings, libm, files on the VFS (shared descriptors, Linux
// errno), mutexes and condition variables across threads, clocks, libdl and liblog. FORTIFY and
// abort end in the fatal handler: those calls run on a thread of their own that the handler ends.
#include <fcntl.h>
#include <io.h>
#include <winsock2.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "bionic/internal.h"
#include "common/clock.h"
#include "common/log.h"
#include "elf/elf_loader.h"
#include "child_program.h"
#include "dl_process.h"
#include "network_process.h"
#include "test.h"
#include "tzdata.h"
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
  std::string zone;  // persist.sys.timezone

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
    p.property = [this](const std::string& key) -> std::optional<std::string> {
      if (key == "ro.aa.test") return std::string("oui");
      if (key == "persist.sys.timezone" && !zone.empty()) return zone;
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
F fn(const elf::Library& lib, const char* name) {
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
  for (const char* name : {"libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libandroid.so", "libEGL.so", "libnativehelper.so"}) {
    CHECK(bionic::is_system_library(name));
    CHECK(bionic::is_system_library(std::string("/system/lib64/") + name));
  }
  CHECK(!bionic::is_system_library("libnative.so"));
  CHECK(!bionic::is_system_library("/data/app/x/lib/arm64/libz.so"));  // its own copy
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

// What `write` puts on stderr: one entry per system write (a pipe of messages in its place). Another
// process of the device writes on the same stderr: a line written in pieces may be cut by its own.
std::vector<std::string> stderr_writes(const std::function<void()>& write) {
  const std::string name = "\\\\.\\pipe\\aa-stderr-" + std::to_string(GetCurrentProcessId());
  HANDLE in = CreateNamedPipeA(name.c_str(), PIPE_ACCESS_INBOUND, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, 1, 0, 1 << 20, 0,
                               nullptr);
  HANDLE out = CreateFileA(name.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  CHECK(in != INVALID_HANDLE_VALUE && out != INVALID_HANDLE_VALUE);
  std::fflush(stderr);
  const int fd = _open_osfhandle(intptr_t(out), _O_BINARY), saved = _dup(2);
  _dup2(fd, 2);
  _close(fd);
  write();
  std::fflush(stderr);
  _dup2(saved, 2);
  _close(saved);
  std::vector<std::string> writes;
  std::string message(1 << 16, '\0');
  DWORD n = 0;
  while (ReadFile(in, message.data(), DWORD(message.size()), &n, nullptr)) writes.push_back(message.substr(0, n));
  CloseHandle(in);
  return writes;
}

TEST(bionic_log_lines_are_single_writes) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_bionictest.so");
  bionic::process().log = nullptr;  // liblog's own output
  std::vector<std::string> writes = stderr_writes([&] { fn<int(AA_SYSV*)()>(lib, "log_messages")(); });
  CHECK_EQ(writes.size(), size_t(2));
  for (const std::string& line : writes) CHECK(line.size() > 10 && line.back() == '\n');
  // Around the buffer print_error has on the stack and the C runtime's (4096 bytes), odd and even;
  // then write(2), as a library or Java's FileOutputStream uses it.
  for (size_t size : {size_t(1), size_t(80), size_t(81), size_t(1023), size_t(1024), size_t(4097), size_t(9000)}) {
    const std::string text(size, 'x');
    writes = stderr_writes([&] { log::print_error("%s:%d\n", text.c_str(), 7); });
    CHECK_EQ(writes.size(), size_t(1));
    CHECK(writes[0] == text + ":7\n");
    int64_t written = 0;
    writes = stderr_writes([&] { written = shim<int64_t(AA_SYSV*)(int, const void*, size_t)>("write")(2, text.data(), text.size()); });
    CHECK_EQ(written, int64_t(size));
    CHECK_EQ(writes.size(), size_t(1));
    CHECK(writes[0] == text);
  }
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
  // Each names itself, with bionic's words.
  uint64_t bits[16] = {};
  for (const auto& [name, message] : {std::pair<const char*, const char*>{"__pwrite64_chk", "pwrite64: prevented 9-byte read from 4-byte buffer"},
                                      {"__pread_chk", "pread: prevented 9-byte write into 4-byte buffer"}}) {
    CHECK_EQ(f.fatal_message([&, name = name] { shim<int64_t(AA_SYSV*)(int, void*, size_t, int64_t, size_t)>(name)(3, small, 9, 0, 4); }),
             std::string("FORTIFY: ") + message);
  }
  using SetBit = void(AA_SYSV*)(int, uint64_t*, size_t);
  CHECK_EQ(f.fatal_message([&] { shim<SetBit>("__FD_CLR_chk")(-3, bits, sizeof bits); }), std::string("FORTIFY: FD_CLR: file descriptor -3 < 0"));
  CHECK_EQ(f.fatal_message([&] { shim<SetBit>("__FD_SET_chk")(1024, bits, sizeof bits); }),
           std::string("FORTIFY: FD_SET: file descriptor 1024 >= FD_SETSIZE 1024"));
  CHECK_EQ(f.fatal_message([&] { shim<SetBit>("__FD_ISSET_chk")(1, bits, 8); }),
           std::string("FORTIFY: FD_ISSET: set size 8 is too small to be an fd_set"));
  CHECK_EQ(f.fatal_message([&] { shim<int(AA_SYSV*)(void*, uint64_t, int, size_t)>("__poll_chk")(bits, 3, 0, 20); }),
           std::string("FORTIFY: poll: 2-element pollfd array too small for 3 fds"));
  CHECK_EQ(f.fatal_message([&] { shim<int64_t(AA_SYSV*)(int, void*, size_t, size_t, int, void*, void*)>("__recvfrom_chk")(3, small, 9, 4, 0, nullptr, nullptr); }),
           std::string("FORTIFY: recvfrom: prevented 9-byte write into 4-byte buffer"));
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

// libz.so (libaa_compresstest.so): a gzip member made by zlib read in pieces of any size, its errors,
// every frame written then read back, dictionaries, the parameters changed in the middle; gzip files
// (several members, what follows them, a file cut short, one that is not gzip); fscanf.
TEST(bionic_zlib_streams_and_gzip_files) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_compresstest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "gzip_streams")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "written_streams")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "gzip_files")("/data"), 0);
}
// A compiler that maps its code twice: written through one view of a memfd, run through the other.
TEST(bionic_shared_memory_holds_code) {
  Fixture f;
  auto memfd = shim<int(AA_SYSV*)(const char*, unsigned)>("memfd_create");
  auto truncate = shim<int(AA_SYSV*)(int, int64_t)>("ftruncate");
  auto map = shim<void*(AA_SYSV*)(void*, size_t, int, int, int, int64_t)>("mmap");
  auto unmap = shim<int(AA_SYSV*)(void*, size_t)>("munmap");
  const int fd = memfd("code", 0);
  CHECK(fd >= 0 && truncate(fd, 8192) == 0);
  auto* writable = static_cast<uint8_t*>(map(nullptr, 8192, 1 | 2, 1 /* MAP_SHARED */, fd, 0));
  auto* runnable = static_cast<uint8_t*>(map(nullptr, 8192, 1 | 4, 1, fd, 0));
  CHECK(writable != reinterpret_cast<uint8_t*>(-1) && runnable != reinterpret_cast<uint8_t*>(-1) && writable != runnable);
  for (uint8_t i = 1; i < 5; ++i) {
    const uint8_t code[] = {0xB8, i, 0, 0, 0, 0xC3};  // mov eax, i; ret
    std::memcpy(writable, code, sizeof code);
    CHECK_EQ(reinterpret_cast<int(AA_SYSV*)()>(runnable)(), int(i));
  }
  CHECK(unmap(writable, 8192) == 0 && unmap(runnable, 8192) == 0);
}

// The rest of libz: streams copied half way, the gzip header's fields (zlib's own member's too), bits in
// front of a raw stream, dictionaries read back, damaged data passed over, inflateBack, checks combined.
TEST(bionic_zlib_copies_headers_and_details) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_compresstest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "copied_streams")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "gzip_headers")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "stream_details")(), 0);
}
TEST(bionic_scanf_on_streams) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_compresstest.so");
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "stream_scanf")("/data"), 0);
}
// strtol, strtoul, atoi and wcstol as bionic's strtol.cpp: "0b", a prefix only before a digit, the
// bounds and errno, atoi cut to 32 bits.
TEST(bionic_integers_from_text) {
  Fixture f;
  auto strtol_ = shim<int64_t(AA_SYSV*)(const char*, char**, int)>("strtol");
  auto strtoul_ = shim<uint64_t(AA_SYSV*)(const char*, char**, int)>("strtoul");
  auto wcstol_ = shim<int64_t(AA_SYSV*)(const char32_t*, char32_t**, int)>("wcstol");
  auto atoi_ = shim<int(AA_SYSV*)(const char*)>("atoi");
  int& error = *shim<int*(AA_SYSV*)()>("__errno")();
  auto reads = [&](const char* text, int base, int64_t value, size_t length) {
    char* end = nullptr;
    error = 0;
    return strtol_(text, &end, base) == value && size_t(end - text) == length;
  };
  CHECK(reads(" \t\n-42xyz", 10, -42, 6) && error == 0);
  CHECK(reads("0b101", 0, 5, 5) && reads("0B11", 2, 3, 4) && reads("0b", 0, 0, 1) && reads("0b2", 0, 0, 0));
  CHECK(reads("0x1F", 0, 31, 4) && reads("+0xg", 16, 0, 2) && reads("0777", 0, 511, 4) && reads("z", 36, 35, 1));
  CHECK(reads("", 10, 0, 0) && reads("-", 10, 0, 0) && reads("  x", 10, 0, 0) && error == 0);
  CHECK(reads("9223372036854775807", 10, INT64_MAX, 19) && reads("-9223372036854775808", 10, INT64_MIN, 20) && error == 0);
  CHECK(reads("9223372036854775808z", 10, INT64_MAX, 19) && error == 34);
  CHECK(reads("-99999999999999999999999", 10, INT64_MIN, 24) && error == 34);
  CHECK(reads("12", 1, 0, 0) && error == 22);
  error = 0;
  CHECK(strtoul_("18446744073709551615", nullptr, 10) == UINT64_MAX && strtoul_("-1", nullptr, 10) == UINT64_MAX && error == 0);
  CHECK(strtoul_("18446744073709551616", nullptr, 10) == UINT64_MAX && error == 34);
  CHECK_EQ(atoi_("4294967297"), 1);
  char32_t* end = nullptr;
  const char32_t wide[] = U" -0b110é";
  CHECK_EQ(wcstol_(wide, &end, 0), int64_t(-6));
  CHECK_EQ(end - wide, 7);
}

// regcomp, regexec, regerror (libaa_regextest.so): matches, groups and errors, basic and extended.
TEST(bionic_regular_expressions) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_regextest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "regular_expressions")(), 0);
}
// The whole of libm: long double, complex numbers, fenv.h, BSD's functions (ndk_math.c).
TEST(bionic_whole_libm) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_mathtest.so");
  for (const char* name : {"long_doubles", "old_functions", "complex_numbers", "floating_environment"}) {
    CHECK_EQ(std::string(name) + " " + std::to_string(fn<int(AA_SYSV*)()>(lib, name)()), std::string(name) + " 0");
  }
}

// The rest of libc's wide characters, conversions and locales (ndk_libc.c).
TEST(bionic_whole_libc) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_libctest.so");
  for (const char* name : {"wide_strings", "wide_classes", "conversions", "number_classes"}) {
    CHECK_EQ(std::string(name) + " " + std::to_string(fn<int(AA_SYSV*)()>(lib, name)()), std::string(name) + " 0");
  }
}
// printf and scanf for char and wchar_t, streams of every kind and their buffers (ndk_stdio.c).
TEST(bionic_whole_stdio) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_stdiotest.so");
  for (const char* name : {"print_numbers", "print_floats", "print_text", "print_wide", "stream_files",
                           "stream_buffers", "stream_lines", "stream_functions", "stream_memory",
                           "temporary_files", "stream_wide", "scan_text"}) {
    CHECK_EQ(std::string(name) + " " + std::to_string(fn<int(AA_SYSV*)(const char*)>(lib, name)("/data")),
             std::string(name) + " 0");
  }
}

// Time zones of $TZ, of the image's tzdata and of the device, strftime and strptime (ndk_time.c).
TEST(bionic_whole_time) {
  Fixture f;
  f.vfs.mount("/system", vfs::host_mount(f.dir / "system", false));
  for (const char* d : {"/system/usr", "/system/usr/share", "/system/usr/share/zoneinfo"}) f.vfs.mkdir(d, 0755);
  f.vfs.write_file("/system/usr/share/zoneinfo/tzdata", test::tzdata());
  elf::Library& lib = f.linker.load("libaa_ndk_timetest.so");
  for (const char* name : {"utc_times", "local_times", "named_zones", "formatted_dates", "parsed_dates"}) {
    CHECK_EQ(std::string(name) + " " + std::to_string(fn<int(AA_SYSV*)()>(lib, name)()), std::string(name) + " 0");
  }
  f.zone = "Test/Paris";
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "device_zone")(), 0);
}

// Timed waits, read-write locks, barriers, spin locks, C11's threads, scheduling (ndk_threads.c).
TEST(bionic_whole_threads) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_threadstest.so");
  for (const char* name : {"timed_mutexes", "timed_conditions", "read_write_locks", "semaphores", "barriers_and_spin_locks",
                           "cleanup_handlers", "c11_threads", "processor_time", "scheduling"}) {
    CHECK_EQ(std::string(name) + " " + std::to_string(fn<int(AA_SYSV*)()>(lib, name)()), std::string(name) + " 0");
  }
}

// search.h, seeded random numbers, getopt.h, the environment, signal names... (ndk_misc.c).
TEST(bionic_whole_misc) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_misctest.so");
  for (const char* name : {"hash_tables", "binary_trees", "arrays_and_lists", "random_numbers", "program_options",
                           "environment_table", "rarer_strings", "signal_names", "older_signals", "machine_and_process"}) {
    CHECK_EQ(std::string(name) + " " + std::to_string(fn<int(AA_SYSV*)()>(lib, name)()), std::string(name) + " 0");
  }
}

// The users and groups of Android (ndk_users.c).
TEST(bionic_whole_users) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_userstest.so");
  for (const char* name : {"users", "users_in_buffers", "groups", "everybody"}) {
    CHECK_EQ(std::string(name) + " " + std::to_string(fn<int(AA_SYSV*)()>(lib, name)()), std::string(name) + " 0");
  }
}

// Files and directories (ndk_files.c); then a FIFO, opened by whom the process gives for it.
TEST(bionic_whole_files) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_filestest.so");
  f.vfs.mount("/", vfs::host_mount(f.dir / "root", true));
  std::string failed;  // the functions, with the line of the check
  for (const char* name : {"from_a_directory", "renames", "attributes", "extended_attributes", "fifo_nodes", "descriptors", "vectors", "locks",
                           "streams", "trees", "walks", "patterns", "waits", "terminals"}) {
    if (const int line = fn<int(AA_SYSV*)()>(lib, name)()) failed += std::string(name) + " " + std::to_string(line) + " ";
  }
  CHECK_EQ(failed, std::string());
  const auto open_fifo = fn<int(AA_SYSV*)()>(lib, "open_fifo");
  CHECK_EQ(open_fifo(), -1);
  CHECK_EQ(bionic::error_number(), int(vfs::kENXIO));
  std::string opened;
  bionic::Process p;
  p.vfs = &f.vfs;
  p.linker = &f.linker;
  p.open_fifo = [&](const std::string& path, int flags) {
    opened = path + " " + std::to_string(flags);
    return opened.size() > 100 ? -1 : 77;
  };
  bionic::attach(std::move(p));
  CHECK_EQ(open_fifo(), 77);
  CHECK_EQ(opened, std::string("/data/fifo ") + std::to_string(vfs::kO_NONBLOCK));
}

// Timers, interrupted sleeps, signalfd, the kernel's calls (ndk_signals.c).
TEST(bionic_whole_signals) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_signalstest.so");
  std::string failed;  // the functions, with the line of the check
  for (const char* name : {"posix_timers", "timer_overruns", "timer_threads", "interval_timers", "interrupted_sleeps", "queued_signals",
                           "signal_descriptors", "memory_calls", "calls_refused", "scheduling_attributes", "left_callbacks", "left_handlers",
                           "interrupted_waits", "stopped_world"}) {
    if (const int line = fn<int(AA_SYSV*)()>(lib, name)()) failed += std::string(name) + " " + std::to_string(line) + " ";
  }
  CHECK_EQ(failed, std::string());
}

// posix_spawn, wait, SIGCHLD and pidfd_open, with processes of this executable (ndk_children.c).
TEST(bionic_child_processes) {
  Fixture f;
  bionic::process().start_program = &test::start_child_program;
  elf::Library& lib = f.linker.load("libaa_ndk_childrentest.so");
  std::string failed;  // the functions, with the line of the check
  for (const char* name : {"spawn_attributes", "through_a_child", "files_of_a_child", "children_without_a_program", "ends_of_children", "groups_and_itself", "exec_errors"}) {
    if (const int line = fn<int(AA_SYSV*)()>(lib, name)()) failed += std::string(name) + " " + std::to_string(line) + " ";
  }
  CHECK_EQ(failed, std::string());
}

// The resolver, with a DNS server of the library, and netdb.h (ndk_dns.c).
TEST(bionic_dns_and_hosts) {
  Fixture f;
  f.vfs.mount("/system", vfs::host_mount(f.dir / "system", false));
  test::write_hosts(f.vfs);
  elf::Library& lib = f.linker.load("libaa_ndk_dnstest.so");
  std::string failed;  // the functions, with the line of the check
  for (const char* name : {"names", "texts", "queries", "thread_state", "unnamed_address", "hosts", "services", "dispatch", "addresses"}) {
    if (const int line = fn<int(AA_SYSV*)()>(lib, name)()) failed += std::string(name) + " " + std::to_string(line) + " ";
  }
  CHECK_EQ(failed, std::string());
}

// A port that a program of Windows holds on 127.0.0.1 alone is taken for every address too, as on Linux: its datagrams
// would go to that program.
TEST(bionic_bind_to_a_port_in_use) {
  Fixture f;
  constexpr int kInet = 2, kDatagram = 2, kAddressInUse = 98, kSocket = 1, kReuseAddress = 2;
  const auto open = [&] { return shim<int(AA_SYSV*)(int, int, int)>("socket")(kInet, kDatagram, 0); };
  const int first = open();  // Winsock is ready from here on
  const SOCKET holder = ::socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in here{};
  here.sin_family = AF_INET;
  here.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int size = sizeof here;
  CHECK(::bind(holder, reinterpret_cast<sockaddr*>(&here), sizeof here) == 0);
  CHECK(::getsockname(holder, reinterpret_cast<sockaddr*>(&here), &size) == 0);
  here.sin_addr.s_addr = 0;
  const auto bind = [&](int fd) { return shim<int(AA_SYSV*)(int, const void*, uint32_t)>("bind")(fd, &here, sizeof here); };
  const auto share = [&](int fd) {
    const int32_t on = 1;
    return shim<int(AA_SYSV*)(int, int, int, const void*, uint32_t)>("setsockopt")(fd, kSocket, kReuseAddress, &on, sizeof on);
  };
  const auto close = [&](int fd) { return shim<int(AA_SYSV*)(int)>("close")(fd); };
  CHECK_EQ(bind(first), -1);
  CHECK_EQ(bionic::error_number(), kAddressInUse);
  ::closesocket(holder);
  CHECK_EQ(share(first), 0);
  CHECK_EQ(bind(first), 0);
  const int second = open(), third = open();
  CHECK_EQ(share(second), 0);
  CHECK_EQ(bind(second), 0);
  CHECK_EQ(bind(third), -1);
  CHECK_EQ(bionic::error_number(), kAddressInUse);
  for (const int fd : {first, second, third}) close(fd);
}

TEST(bionic_network_functions) {  // ndk_network.c
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_networktest.so");
  CHECK_EQ(test::network_failures([&](const char* name) { return fn<int(AA_SYSV*)()>(lib, name)(); }), std::string());
}

// At the same address, in turn, a library without __cfi_check and one whose __cfi_check counts its calls: what a thread
// remembers of a library does not outlive it.
TEST(bionic_control_flow_follows_the_libraries) {
  constexpr size_t kSpace = size_t(1) << 20;
  void* const space = VirtualAlloc(nullptr, kSpace, MEM_RESERVE, PAGE_NOACCESS);
  CHECK(space != nullptr);
  for (const std::string name : {"libaa_linkcounter.so", "libaa_ndk_dltest.so", "libaa_linkcounter.so", "libaa_ndk_dltest.so"}) {
    Fixture f;
    elf::Linker::Options options;
    options.space = {space, kSpace, true};
    const elf::Library& lib = f.linker.load(name, options);
    CHECK(lib.start() == reinterpret_cast<uintptr_t>(space));
    const bool checks = name == "libaa_ndk_dltest.so";
    void* const function = lib.symbol(checks ? "own_function" : "add_one");
    CHECK(function != nullptr);
    for (int i = 0; i < 3; ++i) shim<void(AA_SYSV*)(uint64_t, void*)>("__cfi_slowpath")(5, function);
    if (checks) CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "times_asked")(), 3);
  }
  VirtualFree(space, 0, MEM_RELEASE);
}

TEST(bionic_dynamic_libraries) {  // ndk_dl.c
  test::check_dl("libaa_ndk_dltest.so", "libaa_linkcounter.so", &read_lib,
                 [](const elf::Library& lib, const char* name) { return fn<int(AA_SYSV*)()>(lib, name)(); });
}

TEST(bionic_android_functions) {  // ndk_android.c
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_androidtest.so");
  CHECK_EQ(test::failures(test::kAndroidChecks, [&](const char* name) { return fn<int(AA_SYSV*)()>(lib, name)(); }), std::string());
  const std::string cannot = "createSessionUsingConfig: PerformanceHint cannot create session. PowerHintSessions are not supported!";
  const std::vector<std::string> expected = {
      cannot, cannot, "Automatic GPU timing enabled but not supported", cannot,
      "AWorkDuration_setActualTotalDurationNanos: Invalid value. Check failed: (actualTotalDurationNanos > 0) with value: 0",
      "AWorkDuration_setActualGpuDurationNanos: Invalid value. Check failed: (actualGpuDurationNanos >= 0) with value: -5",
      "Failed in registerThermalHeadroomListener 0"};
  std::vector<std::string> logged;
  for (const Logged& l : f.logs) logged.push_back(l.message);
  CHECK(logged == expected);
  const char* const misuses[] = {
      "APerformanceHint_getPreferredUpdateRateNanos: manager is nullptr",
      "APerformanceHint_reportActualWorkDuration: session is nullptr",
      "ASessionCreationConfig_setTids: Invalid value. Check failed: (size > 0) with value: 0",
      "Automatic session timing enabled without graphics pipeline mode",
      "AWorkDuration_setActualCpuDurationNanos: aWorkDuration is nullptr",
      "ACpuHeadroomParams_setCalculationWindowMillis: windowMillis should be positive but got 0",
      "AGpuHeadroomParams_setCalculationType: calculationType should be one of AGpuHeadroomCalculationType values but got 2",
      "ACpuHeadroomParams_setTids: Invalid non-positive tid 0",
      "ASystemHealth_getGpuHeadroom: outHeadroom should not be null"};
  int which = 0;
  for (const char* message : misuses) {
    bionic::attach(bionic::Process(bionic::process()));  // another process: no abort message yet
    CHECK_EQ(f.fatal_message([&] { fn<void(AA_SYSV*)(int)>(lib, "misuse")(which); }), "Abort message: '" + std::string(message) + "'");
    ++which;
  }
}

TEST(bionic_platform_functions) {
  Fixture f;
  test::give_properties(bionic::process());
  elf::Library& lib = f.linker.load("libaa_ndk_platformtest.so");
  const auto call = [&](const char* name) { return fn<int(AA_SYSV*)()>(lib, name)(); };
  std::string failures;
  const std::vector<std::string> writes = stderr_writes([&] { failures = test::failures(test::kPlatformChecks, call); });
  CHECK_EQ(failures, std::string());
  // log_lines: one line to the standard error, as logcat's; then two to the log.
  CHECK(!writes.empty());
  const std::string& line = writes.back();
  CHECK(line.size() > 18 && line[2] == '-' && line[5] == ' ' && line[8] == ':' && line[14] == '.' && line[18] == ' ');
  CHECK(line.ends_with(" D by default: here.c:12 direct\n"));
  CHECK(f.logs.size() >= 2);
  CHECK_EQ(f.logs[f.logs.size() - 2].message, std::string("to the log"));
  CHECK_EQ(f.logs.back().tag + " " + f.logs.back().message, std::string("by default direct"));
  f.logs.clear();
  const std::string assertion = f.fatal_message([&] { fn<void(AA_SYSV*)()>(lib, "failed_assertion")(); });
  CHECK_EQ(assertion, std::string("Abort message: 'Assertion failed: rate == 100%d'\nExtra crash detail: screen: 'home'\nExtra crash detail: user: 'anonymous'"));
  CHECK_EQ(f.logs.size(), size_t(1));
  CHECK_EQ(f.logs[0].priority, 7);
  bionic::attach(bionic::Process(bionic::process()));  // another process: neither an abort message nor crash details yet
  const std::string report = f.fatal_message([&] { fn<void(AA_SYSV*)()>(lib, "crash")(); });
  CHECK_EQ(report, std::string("Abort message: 'it stops here'"));
}

TEST(bionic_unwinder) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_ndk_unwindtest.so");
  const auto call = [&](const char* name) { return fn<int(AA_SYSV*)()>(lib, name)(); };
  CHECK_EQ(test::failures(test::kUnwindChecks, call), std::string());
}

TEST(bionic_umask_and_exec) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_regextest.so");
  int fd = shim<int(AA_SYSV*)(const char*, int, ...)>("open")("/data/program", 0101 /* O_CREAT | O_WRONLY */, 0700);
  CHECK(fd >= 0);
  shim<int(AA_SYSV*)(int)>("close")(fd);
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "umask_and_exec")("/data/program"), 0);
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

// getdelim, getline and posix_fallocate (imports of the Play Store's libraries).
TEST(bionic_lines_and_posix_fallocate) {
  Fixture f;
  auto open_file = shim<void*(AA_SYSV*)(const char*, const char*)>("fopen");
  auto close_file = shim<int(AA_SYSV*)(void*)>("fclose");
  auto line = shim<int64_t(AA_SYSV*)(char**, size_t*, void*)>("getline");
  auto part = shim<int64_t(AA_SYSV*)(char**, size_t*, int, void*)>("getdelim");
  auto release = shim<void(AA_SYSV*)(void*)>("free");
  void* out = open_file("/data/lignes", "w");
  CHECK(out != nullptr);
  const std::string wide(5000, 'x');  // more than the stream reads at once
  const std::string text = "un\n\n" + wide + "\na:b";
  CHECK_EQ(shim<size_t(AA_SYSV*)(const void*, size_t, size_t, void*)>("fwrite")(text.data(), 1, text.size(), out), text.size());
  CHECK_EQ(close_file(out), 0);

  void* in = open_file("/data/lignes", "r");
  CHECK(in != nullptr);
  char* buffer = nullptr;
  size_t size = 77;  // ignored: there is no buffer yet
  CHECK_EQ(line(&buffer, &size, in), 3);
  CHECK_EQ(std::string(buffer), std::string("un\n"));
  CHECK_EQ(size, size_t(128));
  CHECK_EQ(line(&buffer, &size, in), 1);
  CHECK_EQ(line(&buffer, &size, in), 5001);
  CHECK_EQ(std::string(buffer), wide + "\n");
  CHECK_EQ(size, size_t(8192));
  CHECK_EQ(part(&buffer, &size, ':', in), 2);
  CHECK_EQ(std::string(buffer), std::string("a:"));
  CHECK_EQ(line(&buffer, &size, in), 1);  // the last line has no end
  CHECK_EQ(std::string(buffer), std::string("b"));
  CHECK_EQ(line(&buffer, &size, in), -1);
  CHECK_EQ(line(nullptr, &size, in), -1);
  CHECK_EQ(bionic::error_number(), 22);  // EINVAL
  release(buffer);
  CHECK_EQ(close_file(in), 0);

  auto allocate = shim<int(AA_SYSV*)(int, int64_t, int64_t)>("posix_fallocate");
  int fd = shim<int(AA_SYSV*)(const char*, int, ...)>("open")("/data/lignes", 2 /* O_RDWR */);
  CHECK(fd >= 0);
  bionic::error_number() = 5;
  CHECK_EQ(allocate(fd, 0, 9000), 0);
  CHECK_EQ(shim<int64_t(AA_SYSV*)(int, int64_t, int)>("lseek")(fd, 0, 2 /* SEEK_END */), 9000);
  CHECK_EQ(allocate(fd, 0, 10), 0);  // never shortens
  CHECK_EQ(shim<int64_t(AA_SYSV*)(int, int64_t, int)>("lseek")(fd, 0, 2), 9000);
  CHECK_EQ(allocate(fd, 0, 0), 22);
  CHECK_EQ(allocate(-1, 0, 10), 9);  // EBADF, returned and not in errno
  CHECK_EQ(bionic::error_number(), 5);
  shim<int(AA_SYSV*)(int)>("close")(fd);
}

// Functions the libraries of GmsCore, the Play Store and microG import (Mapbox, OpenCV, WebRTC).
TEST(bionic_dates_divisions_rounding) {
  Fixture f;
  const int64_t moment = 951782400;  // 2000-02-29 00:00:00 UTC
  char text[26];
  CHECK_EQ(std::string(shim<char*(AA_SYSV*)(const int64_t*, char*)>("ctime_r")(&moment, text)),
           std::string("Tue Feb 29 00:00:00 2000\n"));
  CHECK_EQ(std::string(shim<char*(AA_SYSV*)(const int64_t*)>("ctime")(&moment)), std::string(text));
  const int64_t distant = 253402300800;  // the year 10000 does not fit
  CHECK(shim<char*(AA_SYSV*)(const int64_t*, char*)>("ctime_r")(&distant, text) == nullptr);
  CHECK_EQ(bionic::error_number(), 75);  // EOVERFLOW

  struct Quotient {
    int64_t quot, rem;
  };
  Quotient q = shim<Quotient(AA_SYSV*)(int64_t, int64_t)>("ldiv")(-7000000000, 3);
  CHECK_EQ(q.quot, -2333333333);
  CHECK_EQ(q.rem, -1);
  struct Small {
    int quot, rem;
  };
  Small s = shim<Small(AA_SYSV*)(int, int)>("div")(17, -5);
  CHECK_EQ(s.quot, -3);
  CHECK_EQ(s.rem, 2);

  auto get = shim<int(AA_SYSV*)()>("fegetround");
  auto set = shim<int(AA_SYSV*)(int)>("fesetround");
  volatile double one = 1, three = 3;
  CHECK_EQ(get(), 0);  // FE_TONEAREST
  CHECK_EQ(set(0x800), 0);  // FE_UPWARD
  const int mode = get();
  const double up = one / three;
  CHECK_EQ(set(0x400), 0);  // FE_DOWNWARD
  const double down = one / three;
  CHECK_EQ(set(0), 0);
  CHECK_EQ(mode, 0x800);
  CHECK(up > down);
  CHECK_EQ(set(1), -1);

  auto find = shim<char*(AA_SYSV*)(const char*, const char*)>("strcasestr");
  const char* where = "Content-TYPE: text";
  CHECK(find(where, "type:") == where + 8);
  CHECK(find(where, "text") == where + 14);
  CHECK(find(where, "texte") == nullptr);
  CHECK(find(where, "") == where);
  char list[] = ",a,,bc,";
  auto next = shim<char*(AA_SYSV*)(char*, const char*)>("strtok");
  CHECK_EQ(std::string(next(list, ",")), std::string("a"));
  CHECK_EQ(std::string(next(nullptr, ",")), std::string("bc"));
  CHECK(next(nullptr, ",") == nullptr);

  int fd = shim<int(AA_SYSV*)(const char*, int, ...)>("open")("/data/date", 0101 /* O_CREAT | O_WRONLY */, 0600);
  CHECK(fd >= 0);
  shim<int(AA_SYSV*)(int)>("close")(fd);
  auto touch = shim<int(AA_SYSV*)(const char*, const int64_t*)>("utimes");
  const int64_t times[4] = {5, 0, moment, 999999}, wrong[4] = {5, 0, moment, 1000000};
  CHECK_EQ(touch("/data/date", times), 0);
  CHECK_EQ(f.vfs.stat("/data/date", true).mtime, moment);
  CHECK_EQ(touch("/data/date", wrong), -1);
  CHECK_EQ(bionic::error_number(), 22);  // EINVAL
  CHECK_EQ(touch("/data/absent", times), -1);
  CHECK_EQ(bionic::error_number(), 2);  // ENOENT
}

// AChoreographer on a thread with a looper of its own: callbacks run from ALooper_pollOnce at the
// vsyncs, multiples of the period, each once, those posted meanwhile at the next one.
namespace {
struct Frames {
  void* choreographer = nullptr;
  std::vector<int64_t> times;
  int64_t presentation = 0, period = 0;
  size_t timelines = 0;
  int rates = 0;
};
void AA_SYSV next_frame(int64_t time, void* data) {
  auto* f = static_cast<Frames*>(data);
  f->times.push_back(time);
  if (f->times.size() < 10) {
    shim<void(AA_SYSV*)(void*, void*, void*)>("AChoreographer_postFrameCallback64")(
        f->choreographer, reinterpret_cast<void*>(&next_frame), data);
  }
}
void AA_SYSV one_vsync(const void* frame, void* data) {
  auto* f = static_cast<Frames*>(data);
  f->times.push_back(shim<int64_t(AA_SYSV*)(const void*)>("AChoreographerFrameCallbackData_getFrameTimeNanos")(frame));
  f->timelines = shim<size_t(AA_SYSV*)(const void*)>("AChoreographerFrameCallbackData_getFrameTimelinesLength")(frame);
  f->presentation = shim<int64_t(AA_SYSV*)(const void*, size_t)>(
      "AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos")(frame, 0);
}
void AA_SYSV refresh_rate(int64_t period, void* data) {
  auto* f = static_cast<Frames*>(data);
  f->period = period;
  ++f->rates;
}
}  // namespace

TEST(bionic_choreographer_follows_the_vsync) {
  Fixture f;
  constexpr int64_t kPeriod = 16666667;
  Frames frames, vsync, late, rate;
  bool none = false;
  std::vector<int> polls;
  int timeout = 0;
  int64_t posted = 0;
  std::thread([&] {
    auto instance = shim<void*(AA_SYSV*)()>("AChoreographer_getInstance");
    none = instance() == nullptr;
    shim<void*(AA_SYSV*)(int)>("ALooper_prepare")(0);
    auto poll = shim<int(AA_SYSV*)(int, int*, int*, void**)>("ALooper_pollOnce");
    void* c = instance();
    if (!c || c != instance()) return;
    auto post = shim<void(AA_SYSV*)(void*, void*, void*)>("AChoreographer_postFrameCallback64");
    frames.choreographer = c;
    posted = aa::clock::monotonic_nanos();
    post(c, reinterpret_cast<void*>(&next_frame), &frames);
    while (frames.times.size() < 10 && polls.size() < 100) polls.push_back(poll(1000, nullptr, nullptr, nullptr));
    timeout = poll(40, nullptr, nullptr, nullptr);  // nothing left to call
    shim<void(AA_SYSV*)(void*, void*, void*)>("AChoreographer_postVsyncCallback")(c, reinterpret_cast<void*>(&one_vsync), &vsync);
    poll(1000, nullptr, nullptr, nullptr);
    auto listen = shim<void(AA_SYSV*)(void*, void*, void*)>("AChoreographer_registerRefreshRateCallback");
    listen(c, reinterpret_cast<void*>(&refresh_rate), &rate);
    listen(c, reinterpret_cast<void*>(&refresh_rate), &rate);
    poll(100, nullptr, nullptr, nullptr);
    poll(20, nullptr, nullptr, nullptr);
    late.choreographer = c;
    late.times.assign(9, 0);  // next_frame adds the tenth and stops
    late.period = aa::clock::monotonic_nanos();
    shim<void(AA_SYSV*)(void*, void*, void*, uint32_t)>("AChoreographer_postFrameCallbackDelayed64")(
        c, reinterpret_cast<void*>(&next_frame), &late, 50);
    for (int i = 0; i < 10 && late.times.size() < 10; ++i) poll(1000, nullptr, nullptr, nullptr);
  }).join();
  CHECK(none);
  CHECK_EQ(frames.times.size(), size_t(10));
  CHECK(frames.times[0] > posted);
  for (size_t i = 0; i < frames.times.size(); ++i) {
    CHECK_EQ(frames.times[i] % kPeriod, 0);
    if (i) CHECK(frames.times[i] > frames.times[i - 1]);
  }
  for (int result : polls) CHECK_EQ(result, -2);  // ALOOPER_POLL_CALLBACK
  CHECK_EQ(timeout, -3);
  CHECK_EQ(vsync.times.size(), size_t(1));
  CHECK_EQ(vsync.timelines, size_t(1));
  CHECK_EQ(vsync.presentation, vsync.times[0] + kPeriod);
  CHECK_EQ(rate.rates, 1);
  CHECK_EQ(rate.period, kPeriod);
  CHECK_EQ(late.times.size(), size_t(10));
  CHECK(late.times[9] >= late.period + 50000000);
}

// Native threads, memory mappings and sockets of the shims (libaa_posixtest.so).
TEST(bionic_posix_threads_mappings_sockets) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_posixtest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "threads")(), 0);
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "mappings")("/data"), 0);
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "sockets")(), 0);
}

namespace {
// An end of a pipe as the libcore makes it: its Windows socket never blocks, its descriptor does.
struct JavaPipe final : vfs::OpenFile {
  SOCKET socket;
  int64_t wait = -1;
  explicit JavaPipe(SOCKET s) : socket(s) {
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
  }
  ~JavaPipe() override { closesocket(socket); }
  vfs::VStat stat() override {
    vfs::VStat st;
    st.type = vfs::NodeType::kFifo;
    return st;
  }
  size_t read(uint64_t, std::span<uint8_t>) override { return 0; }
  size_t write(uint64_t, std::span<const uint8_t>) override { return 0; }
  void truncate(uint64_t) override {}
  bool seekable() const override { return false; }
  intptr_t host_socket() const override { return intptr_t(socket); }
  int64_t host_socket_wait(bool) const override { return wait; }
  bool host_socket_nonblocking(bool on) override {
    wait = on ? 0 : -1;
    return true;
  }
};
}  // namespace

// What a native library reads and writes of a pipe that Java made (the PrintSpooler's pages): it waits as the descriptor does.
TEST(bionic_waits_on_a_pipe_of_java) {
  Fixture f;
  WSADATA data;
  CHECK_EQ(WSAStartup(MAKEWORD(2, 2), &data), 0);
  const SOCKET listener = ::socket(AF_INET, SOCK_STREAM, 0), one = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in here{};
  here.sin_family = AF_INET;
  here.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int length = sizeof here;
  CHECK(!::bind(listener, reinterpret_cast<sockaddr*>(&here), length) && !::listen(listener, 1));
  CHECK_EQ(getsockname(listener, reinterpret_cast<sockaddr*>(&here), &length), 0);
  CHECK_EQ(::connect(one, reinterpret_cast<sockaddr*>(&here), length), 0);
  const auto in = std::make_shared<JavaPipe>(::accept(listener, nullptr, nullptr)), out = std::make_shared<JavaPipe>(one);
  closesocket(listener);
  const int from = f.vfs.install(in, vfs::kO_RDONLY, "pipe:"), to = f.vfs.install(out, vfs::kO_WRONLY, "pipe:");
  const auto read = shim<int64_t(AA_SYSV*)(int, void*, size_t)>("read");
  const auto write = shim<int64_t(AA_SYSV*)(int, const void*, size_t)>("write");
  const auto error = [] { return *shim<int*(AA_SYSV*)()>("__errno")(); };

  char got[8] = {};
  std::thread late([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    ::send(out->socket, "abc", 3, 0);
  });
  CHECK_EQ(read(from, got, sizeof got), int64_t(3));
  CHECK_EQ(std::string(got), std::string("abc"));
  late.join();
  in->wait = 30000;  // SO_RCVTIMEO
  CHECK(read(from, got, sizeof got) == -1 && error() == 11);
  CHECK(shim<int64_t(AA_SYSV*)(int, void*, size_t, int)>("recv")(from, got, sizeof got, 0x40 /* MSG_DONTWAIT */) == -1 && error() == 11);
  in->wait = -1;
  const auto fcntl = shim<int(AA_SYSV*)(int, int, ...)>("fcntl");
  CHECK_EQ(fcntl(from, 4 /* F_SETFL */, 04000 /* O_NONBLOCK */), 0);  // as a native TLS library does, which reads under a lock
  CHECK(read(from, got, sizeof got) == -1 && error() == 11);
  CHECK_EQ(fcntl(from, 4, 0), 0);
  CHECK_EQ(in->wait, int64_t(-1));
  u_long waiting = 1;  // the Windows socket still never blocks: Java waits by itself
  CHECK(::recv(in->socket, got, sizeof got, 0) == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK);
  CHECK(ioctlsocket(in->socket, FIONREAD, &waiting) == 0 && waiting == 0);

  const std::vector<char> page(8 << 20, 'p');
  size_t taken = 0;
  std::thread reader([&] {
    in->wait = -1;
    std::vector<char> part(1 << 16);
    while (taken < page.size()) {
      const int64_t n = read(from, part.data(), part.size());
      if (n <= 0) break;
      taken += size_t(n);
    }
  });
  CHECK_EQ(write(to, page.data(), page.size()), int64_t(page.size()));
  reader.join();
  CHECK_EQ(taken, page.size());
  shutdown(in->socket, SD_BOTH);
  f.vfs.close(from);
  closesocket(std::exchange(in->socket, INVALID_SOCKET));
  int64_t last = 0;
  for (int i = 0; i < 100 && last >= 0; ++i) {  // Windows hears of it after a first write
    last = write(to, "x", 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  CHECK(last == -1 && error() == 32);  // EPIPE
  f.vfs.close(to);
  WSACleanup();
}

namespace {
int g_nftw_files = 0, g_nftw_dirs = 0;
int AA_SYSV count_nftw(const char*, const void*, int type, void*) {
  if (type == 0) ++g_nftw_files;   // FTW_F
  if (type == 3) ++g_nftw_dirs;    // FTW_DP (FTW_DEPTH)
  return 0;
}
}  // namespace

// The imports of MediaProvider's libraries (ADR-012 M1 bis: its own process loads its libc++,
// leveldb and libfuse against the shims): basename, the *_l variants of the C.UTF-8 locale,
// semaphores, writev, nftw, the unwinder of an NDK libc++_shared, fdsan tags, liblog's minimum
// priority; and the VFS's extended attributes (MediaProvider keeps its database's UUID in one).
TEST(bionic_media_provider_imports) {
  Fixture f;
  using Basename = char*(AA_SYSV*)(const char*);
  auto base = shim<Basename>("basename");
  CHECK_EQ(std::string(base("/usr/lib/")), std::string("lib"));
  CHECK_EQ(std::string(base("/")), std::string("/"));
  CHECK_EQ(std::string(base("")), std::string("."));
  CHECK_EQ(std::string(base("leveldb.so")), std::string("leveldb.so"));
  CHECK(bionic::lookup("strtoll_l") == bionic::lookup("strtoll"));
  CHECK(bionic::lookup("towlower_l") == bionic::lookup("towlower"));
  CHECK(bionic::lookup("strftime_l") == bionic::lookup("strftime"));

  alignas(8) unsigned char sem[16];
  CHECK_EQ(shim<int(AA_SYSV*)(void*, int, unsigned)>("sem_init")(sem, 0, 1), 0);
  CHECK_EQ(shim<int(AA_SYSV*)(void*)>("sem_trywait")(sem), 0);
  CHECK_EQ(shim<int(AA_SYSV*)(void*)>("sem_trywait")(sem), -1);
  CHECK_EQ(shim<int(AA_SYSV*)(void*)>("sem_post")(sem), 0);
  int value = -1;
  CHECK_EQ(shim<int(AA_SYSV*)(void*, int*)>("sem_getvalue")(sem, &value), 0);
  CHECK_EQ(value, 1);
  CHECK_EQ(shim<int(AA_SYSV*)(void*)>("sem_wait")(sem), 0);

  struct Iov {
    const void* base;
    size_t len;
  } iov[2] = {{"lev", 3}, {"eldb", 4}};
  int fd = f.vfs.open("/data/writev.txt", vfs::kO_WRONLY | vfs::kO_CREAT, 0600);
  CHECK_EQ(shim<long long(AA_SYSV*)(int, const Iov*, int)>("writev")(fd, iov, 2), 7LL);
  f.vfs.close(fd);
  auto written = f.vfs.read_file("/data/writev.txt");
  CHECK_EQ(std::string(written.begin(), written.end()), std::string("leveldb"));

  f.vfs.mkdir("/data/tree", 0700);
  f.vfs.mkdir("/data/tree/sub", 0700);
  f.vfs.write_file("/data/tree/a", std::vector<uint8_t>{1});
  f.vfs.write_file("/data/tree/sub/b", std::vector<uint8_t>{2});
  using Nftw = int(AA_SYSV*)(const char*, int(AA_SYSV*)(const char*, const void*, int, void*), int, int);
  CHECK_EQ(shim<Nftw>("nftw")("/data/tree", &count_nftw, 8, 1 | 4), 0);  // FTW_PHYS | FTW_DEPTH
  CHECK_EQ(g_nftw_files, 2);
  CHECK_EQ(g_nftw_dirs, 2);

  CHECK_EQ(shim<int(AA_SYSV*)(void*, void*)>("_Unwind_Backtrace")(nullptr, nullptr), 5);  // _URC_END_OF_STACK
  CHECK_EQ(shim<uint64_t(AA_SYSV*)(int, uint64_t)>("android_fdsan_create_owner_tag")(2, 0x1234),
           (uint64_t(2) << 56) | 0x1234);
  auto set_min = shim<int32_t(AA_SYSV*)(int32_t)>("__android_log_set_minimum_priority");
  int32_t before = set_min(4);
  CHECK_EQ(shim<int32_t(AA_SYSV*)()>("__android_log_get_minimum_priority")(), 4);
  set_min(before);
  CHECK(bionic::lookup("__cxa_thread_atexit_impl") != nullptr);
  CHECK(bionic::is_system_library("libstatssocket.so"));

  // Extended attributes of the writable areas: user.* kept (create, replace), listed, removed.
  std::vector<uint8_t> uuid{'u', 'u', 'i', 'd'};
  f.vfs.setxattr("/data/tree", "user.uuid", uuid, 1);  // XATTR_CREATE
  CHECK(f.vfs.getxattr("/data/tree", "user.uuid") == uuid);
  CHECK_THROWS(f.vfs.setxattr("/data/tree", "user.uuid", uuid, 1), vfs::VfsError);    // EEXIST
  CHECK_THROWS(f.vfs.setxattr("/data/tree/a", "user.none", uuid, 2), vfs::VfsError);  // ENODATA
  CHECK_THROWS(f.vfs.setxattr("/data/tree", "trusted.x", uuid, 0), vfs::VfsError);    // EPERM
  auto names = f.vfs.listxattr("/data/tree");
  CHECK(names.size() == 1 && names[0] == "user.uuid");
  f.vfs.removexattr("/data/tree", "user.uuid");
  CHECK_THROWS(f.vfs.getxattr("/data/tree", "user.uuid"), vfs::VfsError);
}

// Signals of the shims (signals.cpp) on code compiled for Android (libaa_posixtest.so): delivery
// to the raising thread with SA_SIGINFO (SI_TKILL), sigqueue's value, a blocked signal pending
// then delivered when unblocked, sigtimedwait, delivery to another thread busy in a loop (a
// special user APC interrupts it, the handler runs there), SA_RESETHAND, SIGCHLD ignored by
// default, SIGKILL's action refused.
TEST(bionic_signals) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_posixtest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "signals")(), 0);
}

// Faults of a library's x86_64 code as signals (signals.cpp), on code compiled for Android:
// setjmp and longjmp; SIGSEGV with SEGV_MAPERR and its address, left by siglongjmp, twice (the
// mask sigsetjmp saved restored); SIGILL whose handler moves RIP past ud2 and sets RAX (the
// registers resumed); SIGFPE of an integer division by zero.
TEST(bionic_fault_signals) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_posixtest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "faults")(), 0);
}

// Shared memory (mman.cpp) on code compiled for Android: memfd_create and ASharedMemory, two
// MAP_SHARED mappings sharing their bytes, read() seeing them, a mapping at an offset below Windows'
// 64 KiB granularity, the protection mask only reduced and a write mapping then refused (EPERM).
TEST(bionic_shared_memory) {
  Fixture f;
  elf::Library& lib = f.linker.load("libaa_posixtest.so");
  CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "shared_memory")(), 0);
}
