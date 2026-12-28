// Thread-local storage of Android x86_64 libraries (runtime/elf/elf_tls.h, G4-J8):
// libaa_elftls.so, built by clang and lld from tests/native/elf/tls.c with -fstack-protector-all
// and ELF TLS (-fno-emulated-tls), loaded by the Linker on the bionic shims. Its functions read
// bionic's %fs slots, which fault on Windows and are patched on their first run, and its __thread
// variables through __tls_get_addr, one block per thread.
#include <windows.h>

#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "elf/elf_tls.h"
#include "test.h"

using namespace aa;

namespace {

std::vector<uint8_t> read_lib(const std::string& name) {
  std::ifstream in(std::string(AA_ELF_TEST_DIR) + "/" + name, std::ios::binary);
  if (!in) return {};
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

template <typename F>
F fn(elf::Library& lib, const char* name) {
  return reinterpret_cast<F>(lib.symbol(name));
}

std::optional<elf::FsAccess> decode(std::vector<uint8_t> bytes) {
  return elf::decode_fs_access(bytes.data(), bytes.size());
}

}  // namespace

// The forms compilers and bionic emit, and those left alone.
TEST(elf_tls_decodes_fs_accesses) {
  auto mov = decode({0x64, 0x48, 0x8b, 0x04, 0x25, 0x28, 0, 0, 0});  // mov %fs:0x28,%rax
  CHECK(mov && mov->prefix == 0 && mov->displacement == 5 && mov->width == 4 && mov->address == 0x28 && mov->length == 9);
  auto sub = decode({0x64, 0x4c, 0x2b, 0x0c, 0x25, 0x28, 0, 0, 0});  // sub %fs:0x28,%r9
  CHECK(sub && sub->address == 0x28 && sub->length == 9);
  auto self = decode({0x64, 0x48, 0x8b, 0x14, 0x25, 0, 0, 0, 0});  // mov %fs:0,%rdx
  CHECK(self && self->address == 0);
  auto movzx = decode({0x64, 0x0f, 0xb6, 0x04, 0x25, 0x08, 0, 0, 0});  // movzbl %fs:8,%eax
  CHECK(movzx && movzx->displacement == 5 && movzx->address == 8);
  auto moffs = decode({0x64, 0x48, 0xa1, 0x28, 0, 0, 0, 0, 0, 0, 0});  // movabs %fs:0x28,%rax
  CHECK(moffs && moffs->displacement == 3 && moffs->width == 8 && moffs->address == 0x28 && moffs->length == 11);
  auto negative = decode({0x64, 0x8b, 0x04, 0x25, 0xfc, 0xff, 0xff, 0xff});  // local-exec: %fs:-4
  CHECK(negative && negative->address == uint64_t(-4));
  CHECK(!decode({0x64, 0x48, 0x8b, 0x00}));                    // mov %fs:(%rax),%rax
  CHECK(!decode({0x48, 0x8b, 0x04, 0x25, 0x28, 0, 0, 0}));     // no %fs
  CHECK(!decode({0x64, 0x48, 0x8b, 0x04, 0x25, 0x28, 0, 0}));  // truncated
}

TEST(elf_tls_slots_stack_protector_and_thread_variables) {
  elf::Linker linker{[](const std::string& name) { return read_lib(name); },
                     [](std::string_view sym) { return bionic::lookup(sym); },
                     [](std::string_view name) { return bionic::is_system_library(name); }};
  elf::Library& lib = linker.load("libaa_elftls.so");
  elf::attach_thread();
  // bionic's slots: SELF is the thread area, whose first word is itself; the stack guard is the
  // process's, whatever form reads it.
  void* self = fn<void*(AA_SYSV*)()>(lib, "tls_self")();
  CHECK(self == reinterpret_cast<void*>(elf::thread_pointer()));
  CHECK(*static_cast<void**>(self) == self);
  CHECK(elf::stack_guard() != 0);
  CHECK_EQ(fn<uint64_t(AA_SYSV*)()>(lib, "tls_guard")(), elf::stack_guard());
  CHECK_EQ(fn<uint64_t(AA_SYSV*)()>(lib, "tls_guard_moffs")(), elf::stack_guard());
  // Every function reads %fs:0x28 twice: each site faults once, then runs patched.
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "protected_sum")("abc"), 294);
  size_t sites = elf::patched_fs_sites();
  CHECK(sites >= 5);
  CHECK_EQ(fn<int(AA_SYSV*)(const char*)>(lib, "protected_sum")("Bonjour"), 735);
  CHECK_EQ(elf::patched_fs_sites(), sites);

  // ELF TLS: initialized and zeroed data, one block per thread.
  auto get = fn<int(AA_SYSV*)()>(lib, "get_per_thread");
  auto bump = fn<int(AA_SYSV*)(int)>(lib, "bump");
  CHECK_EQ(get(), 3);
  CHECK_EQ(bump(4), 7);
  CHECK_EQ(std::string(fn<const char*(AA_SYSV*)()>(lib, "tls_text")()), std::string("initial"));
  int64_t* zeroed = fn<int64_t*(AA_SYSV*)()>(lib, "tls_zeroed")();
  CHECK(zeroed[0] == 0 && zeroed[3] == 0);
  int other_before = 0, other_after = 0;
  void* other_self = nullptr;
  uint64_t other_guard = 0;
  int64_t* other_zeroed = nullptr;
  std::thread t([&] {
    elf::attach_thread();  // as the runtime does before a native method
    other_before = get();
    other_after = bump(10);
    other_self = fn<void*(AA_SYSV*)()>(lib, "tls_self")();
    other_guard = fn<uint64_t(AA_SYSV*)()>(lib, "tls_guard")();
    other_zeroed = fn<int64_t*(AA_SYSV*)()>(lib, "tls_zeroed")();
    fn<int(AA_SYSV*)(const char*)>(lib, "protected_sum")("fil");
  });
  t.join();
  CHECK_EQ(other_before, 3);
  CHECK_EQ(other_after, 13);
  CHECK(other_self != nullptr && other_self != self);
  CHECK_EQ(other_guard, elf::stack_guard());
  CHECK(other_zeroed != zeroed);
  CHECK_EQ(get(), 7);
}

// The stack a library may count on: every page of it is there, whichever is written first, and Windows goes on adding
// pages below when it is all used.
size_t use_stack(size_t bytes) {
  volatile char frame[2048];
  frame[0] = 1;
  return bytes <= sizeof frame ? size_t(frame[0]) : size_t(frame[0]) + use_stack(bytes - sizeof frame);
}
TEST(elf_threads_have_their_stack_committed) {
  bool committed = true, deeper = false, caught = false;
  std::thread([&] {
    elf::attach_thread();
    const uintptr_t here = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    for (size_t down = (size_t(1) << 20) - 8192; down >= 4096; down -= 4096) {
      MEMORY_BASIC_INFORMATION page{};
      VirtualQuery(reinterpret_cast<const void*>(here - down), &page, sizeof page);
      committed = committed && page.State == MEM_COMMIT && page.Protect == PAGE_READWRITE;
    }
    if (committed) *reinterpret_cast<volatile char*>(here - (size_t(1) << 20) + 8192) = 1;
    deeper = use_stack(size_t(4) << 20) >= 2048;
    try {
      throw 1;
    } catch (int) {
      caught = true;
    }
  }).join();
  CHECK(committed);
  CHECK(deeper);
  CHECK(caught);
}

// A TLS variable defined by a dependency: the user's relocations name the dependency's module,
// both libraries reach the same variable of the thread.
TEST(elf_tls_variable_of_another_library) {
  elf::Linker linker{[](const std::string& name) { return read_lib(name); },
                     [](std::string_view sym) { return bionic::lookup(sym); },
                     [](std::string_view name) { return bionic::is_system_library(name); }};
  elf::Library& user = linker.load("libaa_elftls_user.so");
  elf::Library* dep = linker.find_loaded("libaa_elftls_dep.so");
  CHECK(dep != nullptr);
  auto bump = fn<int(AA_SYSV*)()>(user, "user_bump");
  auto read = fn<int(AA_SYSV*)()>(*dep, "dep_counter");
  CHECK_EQ(read(), 5);
  CHECK_EQ(bump(), 6);
  CHECK_EQ(read(), 6);
  // dlsym gives the calling thread's.
  const auto variable = [&] { return static_cast<int*>(linker.symbol(user, "shared_counter")); };
  int* const mine = variable();
  CHECK_EQ(*mine, 6);
  bool own = false;
  std::thread([&] { own = variable() != mine && *variable() == 5; }).join();
  CHECK(own);
  int other = 0;
  std::thread t([&] { other = bump(); });
  t.join();
  CHECK_EQ(other, 6);
  CHECK_EQ(read(), 6);
}
