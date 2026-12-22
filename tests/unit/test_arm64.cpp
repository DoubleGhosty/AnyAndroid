// AArch64 libraries by translation (runtime/arm64, ADR-013, A1): a library built by clang for
// aarch64-linux-android26 is loaded by the ELF loader (AArch64 relocations, pages not executable
// for the host), its constructor runs through the translator, and its functions are called with
// integer and pointer arguments, reading and writing the host's memory.
#include <windows.h>

#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "arm64/arm64.h"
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
