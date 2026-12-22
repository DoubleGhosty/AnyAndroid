// AArch64 libraries by translation (runtime/arm64, ADR-013). A1: a library built by clang for
// aarch64-linux-android26 is loaded by the ELF loader (AArch64 relocations, pages not executable
// for the host), its constructor runs through the translator, and its functions are called with
// integer and pointer arguments, reading and writing the host's memory. A2: its imports of
// bionic's shims go through trampolines (AAPCS64 to System V, variadic calls, va_list, doubles).
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "arm64/arm64.h"
#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "test.h"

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
  CHECK(elf::aarch64_runner() != nullptr);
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

  // A fault of the guest is reported, the translator stays usable.
  bool faulted = false;
  try {
    const uint64_t zero = 0;
    uint32_t udf = 0;  // UDF #0
    arm64::call(reinterpret_cast<uintptr_t>(&udf), std::span<const uint64_t>(&zero, 1));
  } catch (const std::exception&) {
    faulted = true;
  }
  CHECK(faulted);
  CHECK_EQ(call(*lib, "fib", {10}), uint64_t(55));
}

namespace {

// A host function with mixed arguments: seven integers (the last on the stack in System V) and
// three doubles.
double AA_SYSV host_mix(long long a, double b, long long c, double d, long long e, long long f, long long g, long long h,
                        long long i, double j) {
  return double(a) + 2 * b + 3 * double(c) + 4 * d + 5 * double(e) + 6 * double(f) + 7 * double(g) + 8 * double(h) +
         9 * double(i) + 10 * j;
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
