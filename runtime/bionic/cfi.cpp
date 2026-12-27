// Control flow integrity between libraries (libdl's __cfi_slowpath): a library built with -fsanitize=cfi and
// -fsanitize-cfi-cross-dso asks, before it calls a function of another library through a pointer, whether the
// function has the type it expects. After libdl/libdl_cfi.cpp and linker/linker_cfi.cpp at android-17.0.0_r1: the
// library that holds the function answers with its __cfi_check, which stops the process when the type is wrong;
// one without __cfi_check lets anything in it be called. An address that is in no library is refused by the
// __cfi_check of the caller. bionic finds them in a shadow of the address space; here each thread remembers the
// ranges it met, until a library comes or goes. Code that the application generated itself is not refused, as it
// would be there.
#include <windows.h>

#include <array>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

using CfiCheck = void(AA_SYSV*)(uint64_t type, void* function, void* diagnostics);

// Addresses that the same __cfi_check answers for; null: they may all be called.
struct Range {
  uintptr_t from = 0, to = 0;
  CfiCheck check = nullptr;
};

CfiCheck check_of(const elf::Library& library) { return reinterpret_cast<CfiCheck>(library.symbol("__cfi_check")); }

// The range that holds `address`, empty for one that is no code.
Range range_at(uintptr_t address) {
  thread_local std::array<Range, 8> recent;
  thread_local size_t oldest = 0;
  thread_local uint64_t changes = 0;
  if (const uint64_t now = elf::library_changes(); now != changes) {
    recent = {};
    changes = now;
  }
  for (const Range& r : recent) {
    if (address >= r.from && address < r.to) return r;
  }
  Range range;
  elf::Linker* l = process().linker;
  if (const elf::Library* library = l ? under_lock([&] { return l->library_at(address); }) : nullptr) {
    range = {library->start(), library->start() + library->size(), check_of(*library)};
  } else {
    // The shims, and what stands for them for AArch64 code: Android's libc.so has no __cfi_check either.
    MEMORY_BASIC_INFORMATION mbi{};
    constexpr DWORD kExecutable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (!VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return {};
    const elf::AArch64Translator* translator = elf::aarch64_translator();
    if (!(mbi.Protect & kExecutable) && !(translator && translator->is_code(address))) return {};
    range.from = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    range.to = range.from + mbi.RegionSize;
  }
  recent[oldest++ % recent.size()] = range;
  return range;
}

void slow_path(uint64_t type, void* function, void* diagnostics, uintptr_t return_address) {
  const Range range = range_at(reinterpret_cast<uintptr_t>(function));
  CfiCheck check = range.check;
  if (!range.to) {
    elf::Linker* l = process().linker;
    const uintptr_t translated = aarch64_return_address();
    const elf::Library* caller = l ? under_lock([&] {
      const elf::Library* here = l->library_at(return_address);
      return here || !translated ? here : l->library_at(translated);
    }) : nullptr;
    check = caller ? check_of(*caller) : nullptr;
    if (!check) __builtin_trap();
  }
  if (check) check(type, function, diagnostics);
}

void AA_SYSV bi_cfi_slowpath(uint64_t type, void* function) {
  slow_path(type, function, nullptr, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
}
void AA_SYSV bi_cfi_slowpath_diag(uint64_t type, void* function, void* diagnostics) {
  slow_path(type, function, diagnostics, reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
}
// The size of the shadow, 0 while no library uses these checks.
size_t AA_SYSV bi_cfi_shadow_size() {
  constexpr size_t kShadowSize = 0xffffffffffff >> 17;
  elf::Linker* l = process().linker;
  const bool used = l && under_lock([&] {
    for (const auto& library : l->libraries()) {
      if (library->symbol("__cfi_check")) return true;
    }
    return false;
  });
  return used ? kShadowSize : 0;
}

}  // namespace

void add_cfi(Table& t) {
  t["__cfi_slowpath"] = addr(&bi_cfi_slowpath);
  t["__cfi_slowpath_diag"] = addr(&bi_cfi_slowpath_diag);
  t["__cfi_shadow_size"] = addr(&bi_cfi_shadow_size);
}

}  // namespace aa::bionic
