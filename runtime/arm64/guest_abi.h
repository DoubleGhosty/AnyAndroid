// What differs between bionic's arm64 ABI and its x86_64 one, for the imports of AArch64 code
// (ADR-013): structure layouts, flag values, system call numbers, the floating-point environment
// (FPCR and FPSR of the guest) and structures returned in memory. The shims implement x86_64's;
// these functions stand in front of them for AArch64 callers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace aa::arm64 {

// The calling thread's stack for AArch64 code (arm64.cpp): its lowest address and its size.
std::pair<uintptr_t, size_t> guest_stack();

// What an AArch64 import of `name` binds to instead of the shim (0: the shim itself): a host
// function, AArch64 code of the translator's own (setjmp and longjmp, the floating-point
// environment), or data (__fe_dfl_env).
uintptr_t guest_override(std::string_view name);

// The system calls of that code. SVC #3 is longjmp (X0 the buffer, W1 the value): the frame it leads to may be
// one of an outer nesting level, below host functions. SVC #4: sigsetjmp's signal mask, when word 0 asks for it.
constexpr uint32_t kLongjmpSvc = 3, kSaveMaskSvc = 4;
// jmp_buf, inside bionic's 32 words: the savemask, the mask, X19-X30, SP, D8-D15.
struct GuestJmpBuf {
  uint64_t save_mask, mask, x19[12], sp, d8[8];
};

// Whether the import `name` returns a structure in memory (larger than 16 bytes): AAPCS64 passes
// the result's address in X8, System V as a hidden first argument (mallinfo).
bool guest_indirect_result(std::string_view name);

// The argument of the import `name` that is a structure larger than 16 bytes passed by value:
// AAPCS64 passes the address of a copy, System V the structure itself, on the stack. `index`: its
// place among the integer arguments; `words`: its size in 8-byte words, 0 when there is none.
struct ByValue {
  uint8_t index = 0, words = 0;
};
constexpr uint8_t kMaxByValueWords = 10;
ByValue guest_by_value(std::string_view name);

// A system call of AArch64 code (SVC #0: the number in X8, the arguments in X0-X5) with the
// kernel's convention: the result, or a negative errno (errno itself is left untouched). Numbers
// without a stand-in give -ENOSYS.
int64_t guest_syscall(int64_t number, const uint64_t args[6]);

// AT_HWCAP of the translated CPU: what dynarmic executes (FP, ASIMD, AES, PMULL, SHA1, SHA2, CRC32),
// not LSE atomics (emulated, slower than LDXR/STXR loops).
uint64_t guest_hwcap();

// arm64.cpp: AArch64 code of the translator's own, which guest code may run.
void add_own_code(uintptr_t begin, uintptr_t end);

}  // namespace aa::arm64
