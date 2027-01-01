// AArch64 libraries by translation (runtime/arm64, ADR-013). A1: a library built by clang for
// aarch64-linux-android26 is loaded by the ELF loader (AArch64 relocations, pages not executable
// for the host), its constructor runs through the translator, and its functions are called with
// integer and pointer arguments, reading and writing the host's memory. A2: its imports of
// bionic's shims go through trampolines (AAPCS64 to System V, variadic calls, va_list, doubles).
// A3: the host calls guest functions back (qsort, pthread_create), nested; __thread variables
// (TLSDESC) and the stack guard (TPIDR_EL0).
#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "arm64/arm64.h"
#include "bionic/bionic.h"
#include "bionic/internal.h"
#include "elf/elf_loader.h"
#include "elf/elf_tls.h"
#include "child_program.h"
#include "dl_process.h"
#include "linked_group.h"
#include "network_process.h"
#include "test.h"
#include "tzdata.h"
#include "vfs/vfs.h"

using namespace aa;

namespace {

std::vector<uint8_t> arm64_lib(const std::string& name) {
  std::ifstream in(std::string(AA_ELF_TEST_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

uint64_t call(const elf::Library& lib, const char* name, std::initializer_list<uint64_t> args = {}) {
  void* fn = lib.symbol(name);
  CHECK(fn != nullptr);
  return arm64::call(reinterpret_cast<uintptr_t>(fn), std::span<const uint64_t>(args.begin(), args.size()));
}

}  // namespace

TEST(arm64_runs_aarch64_library) {
  arm64::install();
  CHECK(elf::aarch64_translator() != nullptr);
  std::vector<uint8_t> file = arm64_lib("libaa_arm64calc.so");
  CHECK(file.size() > 1000);
  auto lib = elf::Library::load(file, "libaa_arm64calc.so", nullptr);
  CHECK(lib->aarch64());

  // Code pages are data for the host.
  MEMORY_BASIC_INFORMATION mbi{};
  VirtualQuery(lib->symbol("fib"), &mbi, sizeof mbi);
  CHECK_EQ(mbi.Protect, DWORD(PAGE_READONLY));

  lib->run_initializers();
  CHECK_EQ(call(*lib, "ready_value"), uint64_t(42));
  CHECK_EQ(call(*lib, "table_sum"), uint64_t(15));
  CHECK_EQ(call(*lib, "fib", {20}), uint64_t(6765));
  CHECK_EQ(call(*lib, "apply", {21}), uint64_t(42));
  CHECK_EQ(call(*lib, "eight", {1, 2, 3, 4, 5, 6, 7, 8}), uint64_t(204));
  CHECK_EQ(call(*lib, "divide", {1000000007ull * 3, 3}), uint64_t(1000000007ull));
  CHECK_EQ(call(*lib, "mul_high", {~0ull, 4}), uint64_t(3));
  CHECK_EQ(int64_t(call(*lib, "eight", {uint64_t(-1), 0, 0, 0, 0, 0, 0, 0})), int64_t(-1));

  // The host's memory, at the same addresses.
  int values[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  CHECK_EQ(call(*lib, "sum", {reinterpret_cast<uintptr_t>(values), 10}), uint64_t(55));
  std::vector<long long> out(100, 0);
  call(*lib, "fill", {reinterpret_cast<uintptr_t>(out.data()), out.size(), 3});
  CHECK_EQ(out[0], 3LL);
  CHECK_EQ(out[99], 300LL);

  // Another thread has its own translator and guest stack.
  uint64_t other = 0;
  std::thread t([&] { other = call(*lib, "fib", {15}); });
  t.join();
  CHECK_EQ(other, uint64_t(610));
}

TEST(arm64_runs_ifunc_resolvers) {
  arm64::install();
  std::vector<uint8_t> file = arm64_lib("libaa_arm64ifunc.so");
  CHECK(file.size() > 1000);
  auto lib = elf::Library::load(file, "libaa_arm64ifunc.so", nullptr);
  CHECK(call(*lib, "resolved") >= 2);
  CHECK_EQ(call(*lib, "call_chosen", {7}), uint64_t(21));
  CHECK_EQ(call(*lib, "call_inside", {7}), uint64_t(21));
  CHECK_EQ(call(*lib, "call_table", {7}), uint64_t(21021));
  CHECK_EQ(call(*lib, "chosen", {5}), uint64_t(15));  // dlsym gives what the resolver chooses
}

namespace {

// A host function with mixed arguments: seven integers (the last on the stack in System V) and
// three doubles.
double AA_SYSV host_mix(long long a, double b, long long c, double d, long long e, long long f, long long g, long long h,
                        long long i, double j) {
  return double(a) + 2 * b + 3 * double(c) + 4 * d + 5 * double(e) + 6 * double(f) + 7 * double(g) + 8 * double(h) +
         9 * double(i) + 10 * j;
}

// JNI's CallLongMethodV and CallLongMethod: the arguments of a method with the signature kMethod,
// each times its place.
constexpr char kMethod[] = "(JJJJJJJJJJJJDDDDDDDDDJ)J";
int64_t AA_SYSV call_long_method_v(int64_t env, int64_t object, const char* method, __builtin_sysv_va_list ap) {
  double sum = double(env) + double(object);
  int place = 0;
  for (const char* s = method + 1; *s != ')'; ++s) {
    ++place;
    sum += place * (*s == 'D' ? __builtin_va_arg(ap, double) : double(__builtin_va_arg(ap, int64_t)));
  }
  return int64_t(sum * 2);
}
int64_t AA_SYSV call_long_method(int64_t env, int64_t object, const char* method, ...) {
  __builtin_sysv_va_list ap;
  __builtin_sysv_va_start(ap, method);
  int64_t r = call_long_method_v(env, object, method, ap);
  __builtin_sysv_va_end(ap);
  return r;
}

}  // namespace

TEST(arm64_calls_the_host) {
  arm64::install();
  bionic::attach({});
  std::vector<uint8_t> file = arm64_lib("libaa_arm64imports.so");
  CHECK(file.size() > 1000);
  auto lib = elf::Library::load(file, "libaa_arm64imports.so", [](std::string_view sym) -> void* {
    if (sym == "host_mix") return reinterpret_cast<void*>(&host_mix);
    return bionic::lookup(sym);
  });
  lib->run_initializers();

  char out[256] = {};
  auto text = [&](const char* fn) {
    std::fill(std::begin(out), std::end(out), '\0');
    uint64_t n = call(*lib, fn, {reinterpret_cast<uintptr_t>(out), sizeof out});
    CHECK_EQ(n, uint64_t(std::strlen(out)));
    return std::string(out);
  };
  // A variadic import with thirteen arguments (three on the guest's stack, two doubles).
  CHECK_EQ(text("direct"), std::string("42|abc|3.14|-7|z|ff|2.5|1|2|3"));
  // Any number of them, the ninth double and the integers past X7 mixed on the stack.
  CHECK_EQ(text("direct_long"), std::string("0.5 1.5 2.5 3.5 4.5 5.5 6.5 7.5 8.5|1 2 3 4 5 6 7 8 9 10 11|12.25"));
  CHECK_EQ(text("direct_positional"), std::string("seven 7 seven"));
  // The same through a pointer, as C code calls JNI: placed by the method's signature.
  arm64::set_jni_signature([](uint64_t method) { return reinterpret_cast<const char*>(uintptr_t(method)); });
  arm64::register_jni_va_function(reinterpret_cast<uintptr_t>(&call_long_method_v),
                                  reinterpret_cast<uintptr_t>(&call_long_method), 2, 3);
  CHECK_EQ(int64_t(call(*lib, "call_method", {reinterpret_cast<uintptr_t>(&call_long_method), reinterpret_cast<uintptr_t>(kMethod)})),
           call_long_method(10, 20, kMethod, int64_t(1), int64_t(2), int64_t(3), int64_t(4), int64_t(5), int64_t(6), int64_t(7),
                            int64_t(8), int64_t(9), int64_t(10), int64_t(11), int64_t(12), 0.5, 1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5,
                            8.5, int64_t(13)));
  arm64::set_jni_signature(nullptr);
  // An AAPCS64 va_list passed on to vsnprintf.
  CHECK_EQ(text("through_va_list"), std::string("v=   12 0.125 -9000000000 0.001 7 1 2 3 4"));

  const char* word = "translation";
  CHECK_EQ(call(*lib, "count", {reinterpret_cast<uintptr_t>(word)}), uint64_t(11));
  CHECK_EQ(call(*lib, "heap"), uint64_t(3 * 32640 + 231 * 232 / 2));  // the bytes i & 0xff, i < 1000
  CHECK_EQ(call(*lib, "range_errno"), uint64_t(34));  // ERANGE

  // Doubles: D0 of the guest from XMM0 of the host.
  auto as_double = [](const elf::Library& l, const char* fn, std::initializer_list<uint64_t> args) {
    void* f = l.symbol(fn);
    CHECK(f != nullptr);
    return arm64::call_double(reinterpret_cast<uintptr_t>(f), std::span<const uint64_t>(args.begin(), args.size()));
  };
  const char* number = "6.25e2";
  CHECK_EQ(as_double(*lib, "parse", {reinterpret_cast<uintptr_t>(number)}), 625.0);
  CHECK_EQ(as_double(*lib, "mix", {}), host_mix(1, 2.5, 3, 4.5, 5, 6, 7, 8, 9, 10.5));

  // A variadic import with pointers only.
  int a = 0;
  char w[16] = {};
  double d = 0;
  const char* input = "17 words 0.5";
  CHECK_EQ(call(*lib, "scan", {reinterpret_cast<uintptr_t>(input), reinterpret_cast<uintptr_t>(&a),
                               reinterpret_cast<uintptr_t>(w), reinterpret_cast<uintptr_t>(&d)}),
           uint64_t(3));
  CHECK_EQ(a, 17);
  CHECK_EQ(std::string(w), std::string("words"));
  CHECK_EQ(d, 0.5);
}

TEST(arm64_is_called_back_by_the_host) {
  arm64::install();
  bionic::attach({});
  std::vector<uint8_t> file = arm64_lib("libaa_arm64callbacks.so");
  CHECK(file.size() > 1000);
  auto lib = elf::Library::load(file, "libaa_arm64callbacks.so", [](std::string_view sym) { return bionic::lookup(sym); });
  lib->run_initializers();

  // qsort (the host's) calls the guest's comparator.
  long long numbers[] = {42, -3, 17, 1000, 0, 5, 99, -250};
  call(*lib, "sort_numbers", {reinterpret_cast<uintptr_t>(numbers), 8});
  const long long sorted[] = {-250, -3, 0, 5, 17, 42, 99, 1000};
  CHECK(std::equal(std::begin(numbers), std::end(numbers), std::begin(sorted)));
  // Nested: the comparator calls snprintf and strcmp (host -> guest -> host, on the next level).
  call(*lib, "sort_text", {reinterpret_cast<uintptr_t>(numbers), 8});
  const long long textual[] = {-250, -3, 0, 1000, 17, 42, 5, 99};
  CHECK(std::equal(std::begin(numbers), std::end(numbers), std::begin(textual)));

  // __thread through TLSDESC, per thread; a guest routine started by pthread_create.
  CHECK_EQ(call(*lib, "bump", {2}), uint64_t(2));
  CHECK_EQ(call(*lib, "bump", {3}), uint64_t(5));
  CHECK_EQ(call(*lib, "threads"), uint64_t(50 * 1000 + 7 * 100 + 7));
  CHECK_EQ(call(*lib, "bump", {1}), uint64_t(6));
  uint64_t other = 0;
  std::thread t([&] { other = call(*lib, "bump", {10}); });
  t.join();
  CHECK_EQ(other, uint64_t(10));

  // The stack protector reads the guard at [TPIDR_EL0 + 40].
  const uint64_t* slots = reinterpret_cast<const uint64_t*>(uintptr_t(arm64::thread_pointer()));
  CHECK_EQ(slots[5], uint64_t(elf::stack_guard()));
  const char* text = "abc";
  CHECK_EQ(call(*lib, "guarded", {reinterpret_cast<uintptr_t>(text)}), uint64_t(('a' * 31 + 'b') * 31 + 'c'));
}

namespace {

long long AA_SYSV table_add_host(long long a, long long b) { return a * 1000 + b; }
double AA_SYSV table_scale_host(double d, long long k) { return d * double(k); }

}  // namespace

TEST(arm64_atomics_and_host_pointers) {
  arm64::install();
  std::vector<uint8_t> file = arm64_lib("libaa_arm64atomics.so");
  CHECK(file.size() > 1000);
  auto lib = elf::Library::load(file, "libaa_arm64atomics.so", nullptr);
  lib->run_initializers();

  // Four threads on one counter: LDAXR/STLXR, LDADDAL, CASAL; no update lost.
  constexpr int kThreads = 4;
  constexpr long kEach = 20000;
  alignas(8) long long exclusive = 0, lse = 0;
  alignas(4) int cas = 0;
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&] {
      call(*lib, "add_exclusive", {reinterpret_cast<uintptr_t>(&exclusive), kEach});
      call(*lib, "add_lse", {reinterpret_cast<uintptr_t>(&lse), kEach});
      call(*lib, "add_cas", {reinterpret_cast<uintptr_t>(&cas), kEach});
    });
  }
  for (std::thread& t : threads) t.join();
  CHECK_EQ(exclusive, kThreads * kEach);
  CHECK_EQ(lse, kThreads * kEach);
  CHECK_EQ(cas, int(kThreads * kEach));
  threads.clear();

  // The other sizes; a pair is written whole.
  alignas(4) uint8_t bytes[4] = {};
  alignas(4) uint16_t halves[2] = {};
  alignas(16) long long pair[2] = {};
  std::atomic<uint64_t> torn{0};
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&] {
      call(*lib, "add_small", {reinterpret_cast<uintptr_t>(bytes), reinterpret_cast<uintptr_t>(halves), kEach});
      torn += call(*lib, "add_pair", {reinterpret_cast<uintptr_t>(pair), kEach});
    });
  }
  for (std::thread& t : threads) t.join();
  threads.clear();
  for (const uint8_t b : bytes) CHECK_EQ(int(b), int(uint8_t(kThreads * kEach / 4)));
  for (const uint16_t h : halves) CHECK_EQ(int(h), int(uint16_t(kThreads * kEach / 2)));
  CHECK_EQ(pair[0], kThreads * kEach);
  CHECK_EQ(pair[1], kThreads * kEach);
  CHECK_EQ(torn.load(), uint64_t(0));

  // Sequential consistency between two threads, which must have run at the same time for it to say anything.
  for (const char* side : {"store_then_load", "exchange_then_load"}) {
    constexpr int kRounds = 300000;
    int together = 0, passed = 0;
    for (int attempt = 0; attempt < 50 && together < kRounds; ++attempt) {
      struct alignas(64) Word {
        int value = 0;
      } words[2], first[2];
      std::vector<int> seen[2] = {std::vector<int>(kRounds), std::vector<int>(kRounds)};
      std::atomic<int> ready{0};
      for (int t = 0; t < 2; ++t) {
        threads.emplace_back([&, t] {
          const auto run = [&](Word& mine, Word& other, int rounds) {
            call(*lib, side, {reinterpret_cast<uintptr_t>(&mine), reinterpret_cast<uintptr_t>(&other),
                              reinterpret_cast<uintptr_t>(seen[t].data()), uint64_t(rounds)});
          };
          run(first[t], first[t], 100);  // the translation is made
          ++ready;
          while (ready < 2) YieldProcessor();
          run(words[t], words[1 - t], kRounds);
        });
      }
      for (std::thread& t : threads) t.join();
      threads.clear();
      // Round i of one side read j: round j + 1 of the other stored after that load, so its own load sees i.
      for (int i = 1; i <= kRounds; ++i) {
        const int j = seen[0][size_t(i - 1)];
        together += j > 0 && j < kRounds;
        passed += j < kRounds && seen[1][size_t(j)] < i;
      }
    }
    CHECK(together >= kRounds);
    CHECK_EQ(passed, 0);
  }

  // Ordered loads from a page that can only be read.
  auto* page = static_cast<long long*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  CHECK(page != nullptr);
  page[0] = 3;
  page[1] = 50;
  DWORD before;
  CHECK(VirtualProtect(page, 4096, PAGE_READONLY, &before));
  for (int i = 0; i < 3; ++i) CHECK_EQ(call(*lib, "ordered_loads", {reinterpret_cast<uintptr_t>(page)}), uint64_t(3 * 6 + 50));
  VirtualFree(page, 0, MEM_RELEASE);

  alignas(16) long long v[6] = {7, 0xFF, 5, 0, 1, 2};
  CHECK_EQ(call(*lib, "lse_misc", {reinterpret_cast<uintptr_t>(v)}), uint64_t(7 + 0xFF + 5 + 1 + 2));
  CHECK_EQ(v[0], 100LL);
  CHECK_EQ(v[1], 0x0FLL);
  CHECK_EQ(v[2], 7LL);
  CHECK_EQ(v[4], 30LL);
  CHECK_EQ(v[5], 40LL);

  // A table of host functions called through plain pointers.
  struct Table {
    void* add;
    void* scale;
  } table{reinterpret_cast<void*>(&table_add_host), reinterpret_cast<void*>(&table_scale_host)};
  CHECK_EQ(call(*lib, "table_add", {reinterpret_cast<uintptr_t>(&table), 12, 34}), uint64_t(12034));
  void* scale = lib->symbol("table_scale_fixed");
  CHECK(scale != nullptr);
  const uint64_t args[] = {reinterpret_cast<uintptr_t>(&table)};
  CHECK_EQ(arm64::call_double(reinterpret_cast<uintptr_t>(scale), args), 10.0);  // a double through D0 and XMM0

  // Guest code rewritten by the guest: IC IVAU drops the stale translation.
  alignas(64) uint32_t code[16] = {0x52800020u /* MOV W0, #1 */, 0xD65F03C0u /* RET */};
  const auto at = reinterpret_cast<uintptr_t>(code);
  elf::aarch64_translator()->code(at, at + sizeof code, true);  // as mmap does with PROT_EXEC
  CHECK_EQ(call(*lib, "rewrite_code", {at}), uint64_t(12));
  elf::aarch64_translator()->code(at, at + sizeof code, false);
}

TEST(arm64_sees_arm64_structures) {
  arm64::install();
  std::filesystem::path dir = std::filesystem::temp_directory_path() / ("aa-arm64-" + std::to_string(GetCurrentProcessId()));
  std::filesystem::remove_all(dir);
  vfs::Vfs fs;
  fs.mount("/data", vfs::host_mount(dir, false));
  fs.mount("/dev", vfs::dev_mount());
  bionic::Process p;
  p.vfs = &fs;
  bionic::attach(std::move(p));
  fs.mkdir("/data/dir", 0700);

  std::vector<uint8_t> file = arm64_lib("libaa_arm64abi.so");
  CHECK(file.size() > 1000);
  auto lib = elf::Library::load(file, "libaa_arm64abi.so", [](std::string_view sym) { return bionic::lookup(sym); });
  lib->run_initializers();
  const char* path = "/data/ten.txt";
  CHECK_EQ(int64_t(call(*lib, "stat_size", {reinterpret_cast<uintptr_t>(path)})), int64_t(10));
  const char* d = "/data/dir";
  CHECK_EQ(int64_t(call(*lib, "directory_flags", {reinterpret_cast<uintptr_t>(d), reinterpret_cast<uintptr_t>(path)})),
           int64_t(1));
  CHECK_EQ(int64_t(call(*lib, "flags_and_epoll")), int64_t(1));
  CHECK_EQ(int64_t(call(*lib, "ids_and_hwcap")), int64_t(1));
  CHECK_EQ(int64_t(call(*lib, "jumps", {7})), int64_t(702));
  CHECK_EQ(int64_t(call(*lib, "jumps", {0})), int64_t(102));  // longjmp(env, 0) returns 1

  lib.reset();
  bionic::attach({});
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(arm64_positional_printf_arguments) {
  arm64::install();
  bionic::attach({});
  std::vector<uint8_t> file = arm64_lib("libaa_arm64imports.so");
  CHECK(file.size() > 1000);
  auto lib = elf::Library::load(file, "libaa_arm64imports.so", [](std::string_view sym) -> void* {
    if (sym == "host_mix") return reinterpret_cast<void*>(&host_mix);
    return bionic::lookup(sym);
  });
  lib->run_initializers();

  // `%n$` and `*n$` through an AAPCS64 va_list: read in position order, passed on in the order of
  // the conversions with a format without positions.
  char out[128] = {};
  uint64_t n = call(*lib, "positional", {reinterpret_cast<uintptr_t>(out), sizeof out});
  CHECK_EQ(std::string(out), std::string("seven-7-2.50-    42|7|1.5"));
  CHECK_EQ(n, uint64_t(std::strlen(out)));
  // The same for wide characters (32 bits on Android).
  uint32_t wide[32] = {};
  n = call(*lib, "positional_wide", {reinterpret_cast<uintptr_t>(wide), 32});
  const char32_t expected[] = U"2:a:0.5";
  CHECK_EQ(n, uint64_t(7));
  CHECK(std::equal(std::begin(expected), std::end(expected), std::begin(wide)));
}

namespace {

// The library `file_name` with /data (a host directory) and /dev mounted; `body` runs with it loaded.
template <typename Body>
void with_library(const char* file_name, const char* tag, Body body) {
  arm64::install();
  std::filesystem::path dir =
      std::filesystem::temp_directory_path() / ("aa-arm64-" + std::string(tag) + std::to_string(GetCurrentProcessId()));
  std::filesystem::remove_all(dir);
  vfs::Vfs fs;
  fs.mount("/", vfs::host_mount(dir / "root", true));
  fs.mount("/data", vfs::host_mount(dir, false));
  fs.mount("/dev", vfs::dev_mount());
  fs.mount("/system", vfs::host_mount(dir / "system", false));
  for (const char* d : {"/system/usr", "/system/usr/share", "/system/usr/share/zoneinfo"}) fs.mkdir(d, 0755);
  fs.write_file("/system/usr/share/zoneinfo/tzdata", test::tzdata());
  bionic::Process p;
  p.vfs = &fs;
  p.property = [](const std::string& key) -> std::optional<std::string> {
    if (key == "persist.sys.timezone") return std::string("Test/Paris");
    return std::nullopt;
  };
  bionic::attach(std::move(p));
  std::vector<uint8_t> file = arm64_lib(file_name);
  CHECK(file.size() > 1000);
  auto lib = elf::Library::load(file, file_name, [](std::string_view sym) { return bionic::lookup(sym); });
  lib->run_initializers();
  body(*lib);
  lib.reset();
  bionic::attach({});
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}
template <typename Body>
void with_abi_library(const char* tag, Body body) {
  with_library("libaa_arm64abi.so", tag, body);
}

}  // namespace

TEST(arm64_floating_point_environment) {
  with_abi_library("fenv", [](const elf::Library& lib) {
    // fegetround...feupdateenv on the guest's FPCR and FPSR: the rounding of a division follows
    // FPCR.RMode, a division by zero sets FE_DIVBYZERO, environments are saved and restored.
    CHECK_EQ(int64_t(call(lib, "floating_environment")), int64_t(1));
    CHECK_EQ(int64_t(call(lib, "floating_environment")), int64_t(1));  // left at the default
    // A rounding mode set in a callback (host -> guest, the next level) holds in its caller.
    CHECK_EQ(int64_t(call(lib, "rounding_through_callback")), int64_t(1));
    // The host's own rounding is not the guest's.
    volatile double one = 1.0, three = 3.0;
    double third = one / three;
    uint64_t b;
    std::memcpy(&b, &third, sizeof b);
    CHECK_EQ(b, uint64_t(0x3FD5555555555555ull));
  });
}

TEST(arm64_raw_system_calls) {
  with_abi_library("svc", [](const elf::Library& lib) {
    const char* path = "/data/ten.txt";
    CHECK_EQ(int64_t(call(lib, "stat_size", {reinterpret_cast<uintptr_t>(path)})), int64_t(10));
    // SVC #0: gettid, getpid, getrandom, clock_gettime, write, read, close, futex, nanosleep,
    // sched_yield, openat; -errno as the kernel returns it, errno untouched; syscall() -1/errno.
    CHECK_EQ(int64_t(call(lib, "raw_syscalls")), int64_t(1));
  });
}

TEST(arm64_results_in_memory) {
  with_abi_library("mallinfo", [](const elf::Library& lib) {
    // mallinfo returns 80 bytes at the address in X8 (System V's hidden first argument).
    CHECK_EQ(int64_t(call(lib, "mallinfo_counts")), int64_t(1));
  });
}

TEST(arm64_library_functions_as_callbacks) {
  with_abi_library("callbacks", [](const elf::Library& lib) {
    // qsort(..., strcmp): the C library calls the trampoline of its own function.
    CHECK_EQ(int64_t(call(lib, "library_functions_as_callbacks")), int64_t(1));
  });
}

// libm's long double and complex numbers, which AAPCS64 passes in other registers (ndk_math.c).
TEST(arm64_whole_libm) {
  with_library("libaa_arm64ndk_math.so", "libm", [&](const elf::Library& lib) {
    for (const char* name : {"long_doubles", "old_functions", "complex_numbers", "floating_environment"}) {
      CHECK_EQ(std::string(name) + " " + std::to_string(int32_t(call(lib, name))), std::string(name) + " 0");
    }
  });
}

// The rest of libc and of stdio.h (ndk_libc.c, ndk_stdio.c): variadic calls with doubles and long
// doubles past the registers, wide formats, functions of the library called back by its streams.
TEST(arm64_whole_libc_and_stdio) {
  with_library("libaa_arm64ndk_libc.so", "libc", [&](const elf::Library& lib) {
    for (const char* name : {"wide_strings", "wide_classes", "conversions", "number_classes"}) {
      CHECK_EQ(std::string(name) + " " + std::to_string(int32_t(call(lib, name))), std::string(name) + " 0");
    }
  });
  const auto data = reinterpret_cast<uintptr_t>("/data");
  with_library("libaa_arm64ndk_stdio.so", "stdio", [&](const elf::Library& lib) {
    for (const char* name : {"print_numbers", "print_floats", "print_text", "print_wide", "stream_files",
                             "stream_buffers", "stream_lines", "stream_functions", "stream_memory",
                             "temporary_files", "stream_wide", "scan_text"}) {
      CHECK_EQ(std::string(name) + " " + std::to_string(int32_t(call(lib, name, {data}))), std::string(name) + " 0");
    }
  });
}

TEST(arm64_whole_time) {  // ndk_time.c
  with_library("libaa_arm64ndk_time.so", "time", [&](const elf::Library& lib) {
    for (const char* name : {"utc_times", "local_times", "named_zones", "formatted_dates", "parsed_dates", "device_zone"}) {
      CHECK_EQ(std::string(name) + " " + std::to_string(int32_t(call(lib, name))), std::string(name) + " 0");
    }
  });
}

TEST(arm64_whole_threads) {  // ndk_threads.c
  with_library("libaa_arm64ndk_threads.so", "threads", [&](const elf::Library& lib) {
    for (const char* name : {"timed_mutexes", "timed_conditions", "read_write_locks", "semaphores", "barriers_and_spin_locks",
                             "cleanup_handlers", "c11_threads", "processor_time", "scheduling"}) {
      CHECK_EQ(std::string(name) + " " + std::to_string(int32_t(call(lib, name))), std::string(name) + " 0");
    }
  });
}

TEST(arm64_whole_misc) {  // ndk_misc.c
  with_library("libaa_arm64ndk_misc.so", "misc", [&](const elf::Library& lib) {
    for (const char* name : {"hash_tables", "binary_trees", "arrays_and_lists", "random_numbers", "program_options",
                             "environment_table", "rarer_strings", "signal_names", "older_signals", "machine_and_process"}) {
      CHECK_EQ(std::string(name) + " " + std::to_string(int32_t(call(lib, name))), std::string(name) + " 0");
    }
  });
}

TEST(arm64_whole_users) {  // ndk_users.c
  with_library("libaa_arm64ndk_users.so", "users", [&](const elf::Library& lib) {
    for (const char* name : {"users", "users_in_buffers", "groups", "everybody"}) {
      CHECK_EQ(std::string(name) + " " + std::to_string(int32_t(call(lib, name))), std::string(name) + " 0");
    }
  });
}

TEST(arm64_whole_files) {  // ndk_files.c
  with_library("libaa_arm64ndk_files.so", "files", [&](const elf::Library& lib) {
    std::string failed;  // the functions, with the line of the check
    for (const char* name : {"from_a_directory", "renames", "attributes", "extended_attributes", "fifo_nodes", "descriptors", "vectors", "locks",
                           "streams", "trees", "walks", "patterns", "waits", "terminals"}) {
      if (const int32_t line = int32_t(call(lib, name))) failed += std::string(name) + " " + std::to_string(line) + " ";
    }
    CHECK_EQ(failed, std::string());
  });
}

TEST(arm64_child_processes) {  // ndk_children.c
  with_library("libaa_arm64ndk_children.so", "children", [&](const elf::Library& lib) {
    bionic::process().start_program = &test::start_child_program;
    std::string failed;  // the functions, with the line of the check
    for (const char* name : {"spawn_attributes", "through_a_child", "files_of_a_child", "children_without_a_program", "ends_of_children", "groups_and_itself", "exec_errors"}) {
      if (const int32_t line = int32_t(call(lib, name))) failed += std::string(name) + " " + std::to_string(line) + " ";
    }
    CHECK_EQ(failed, std::string());
  });
}

TEST(arm64_dns_and_hosts) {  // ndk_dns.c
  with_library("libaa_arm64ndk_dns.so", "dns", [&](const elf::Library& lib) {
    test::write_hosts(*bionic::process().vfs);
    std::string failed;  // the functions, with the line of the check
    for (const char* name : {"names", "texts", "queries", "thread_state", "unnamed_address", "hosts", "services", "dispatch", "addresses"}) {
      if (const int32_t line = int32_t(call(lib, name))) failed += std::string(name) + " " + std::to_string(line) + " ";
    }
    CHECK_EQ(failed, std::string());
  });
}

TEST(arm64_dynamic_libraries) {  // ndk_dl.c
  arm64::install();
  test::check_dl("libaa_arm64ndk_dl.so", "libaa_arm64linkcounter.so", &arm64_lib,
                 [](const elf::Library& lib, const char* name) { return int(int32_t(call(lib, name))); });
}

TEST(arm64_platform_functions) {  // ndk_platform.c
  with_library("libaa_arm64ndk_platform.so", "platform", [&](const elf::Library& lib) {
    test::give_properties(bionic::process());
    CHECK_EQ(test::failures(test::kPlatformChecks, [&](const char* name) { return int(int32_t(call(lib, name))); }), std::string());
  });
}

TEST(arm64_android_functions) {  // ndk_android.c
  with_library("libaa_arm64ndk_android.so", "android", [&](const elf::Library& lib) {
    CHECK_EQ(test::failures(test::kAndroidChecks, [&](const char* name) { return int(int32_t(call(lib, name))); }), std::string());
  });
}

TEST(arm64_network_functions) {  // ndk_network.c
  with_library("libaa_arm64ndk_network.so", "network", [&](const elf::Library& lib) {
    CHECK_EQ(test::network_failures([&](const char* name) { return int(int32_t(call(lib, name))); }), std::string());
  });
}

TEST(arm64_links_libraries_together) {
  arm64::install();
  test::LinkedGroup{"libaa_arm64", "stand_ins_aarch64", &arm64_lib,
                    [](const elf::Library& lib, const char* name) { return int(int32_t(call(lib, name))); }}.check();
}

TEST(arm64_unwinder) {  // ndk_unwind.c, in a Linker: the frames' libraries are the process's
  arm64::install();
  vfs::Vfs fs;
  bionic::Process p;
  elf::Linker linker([](const std::string& name) { return arm64_lib(name.c_str()); }, [](std::string_view sym) { return bionic::lookup(sym); },
                     [](std::string_view name) { return bionic::is_system_library(name); });
  p.vfs = &fs;
  p.linker = &linker;
  bionic::attach(std::move(p));
  const elf::Library& lib = linker.load("libaa_arm64ndk_unwind.so");
  CHECK_EQ(test::failures(test::kUnwindChecks, [&](const char* name) { return int(int32_t(call(lib, name))); }), std::string());
  bionic::attach({});
}

TEST(arm64_whole_signals) {  // ndk_signals.c
  with_library("libaa_arm64ndk_signals.so", "signals", [&](const elf::Library& lib) {
    std::string failed;  // the functions, with the line of the check
    for (const char* name : {"posix_timers", "timer_overruns", "timer_threads", "interval_timers", "interrupted_sleeps", "queued_signals",
                             "signal_descriptors", "memory_calls", "calls_refused", "scheduling_attributes", "left_callbacks", "left_handlers",
                           "interrupted_waits", "stopped_world"}) {
      if (const int32_t line = int32_t(call(lib, name))) failed += std::string(name) + " " + std::to_string(line) + " ";
    }
    CHECK_EQ(failed, std::string());
  });
}

TEST(arm64_faults) {  // arm64_faults.c
  with_library("libaa_arm64faults.so", "faults", [&](const elf::Library& lib) {
    std::string failed;  // the functions, with the line of the check
    for (const char* name : {"bad_addresses", "exact_registers", "protected_pages", "refused_instructions", "generated_code", "atomic_faults",
                             "tagged_addresses", "overflowed_stacks", "nested_faults", "stopped_threads"}) {
      if (const int32_t line = int32_t(call(lib, name))) failed += std::string(name) + " " + std::to_string(line) + " ";
    }
    CHECK_EQ(failed, std::string());
  });
}

// The checks of test_bionic.cpp on libz, scanf and regex.h (compress.c, regex.c), built for arm64:
// their variadic calls (fscanf, gzprintf), structures and callbacks through the translator.
TEST(arm64_zlib_scanf_and_regex) {
  const auto data = reinterpret_cast<uintptr_t>("/data");
  with_library("libaa_arm64compress.so", "zlib", [&](const elf::Library& lib) {
    CHECK_EQ(int32_t(call(lib, "gzip_streams")), 0);
    CHECK_EQ(int32_t(call(lib, "written_streams")), 0);
    CHECK_EQ(int32_t(call(lib, "copied_streams")), 0);
    CHECK_EQ(int32_t(call(lib, "gzip_headers")), 0);
    CHECK_EQ(int32_t(call(lib, "stream_details")), 0);
    CHECK_EQ(int32_t(call(lib, "gzip_files", {data})), 0);
    CHECK_EQ(int32_t(call(lib, "stream_scanf", {data})), 0);
  });
  with_library("libaa_arm64regex.so", "regex", [&](const elf::Library& lib) {
    CHECK_EQ(int32_t(call(lib, "regular_expressions")), 0);
  });
}
