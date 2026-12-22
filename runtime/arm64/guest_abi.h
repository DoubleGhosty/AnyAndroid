// What differs between bionic's arm64 ABI and its x86_64 one, for the imports of AArch64 code
// (ADR-013): structure layouts, flag values and system call numbers. The shims implement x86_64's;
// these functions stand in front of them for AArch64 callers.
#pragma once

#include <cstdint>
#include <string_view>

namespace aa::arm64 {

// What an AArch64 import of `name` binds to instead of the shim (0: the shim itself): a host
// function, or AArch64 code of the translator's own (setjmp and longjmp).
uintptr_t guest_override(std::string_view name);

// AT_HWCAP of the translated CPU: what dynarmic executes (FP, ASIMD, AES, PMULL, SHA1, SHA2, CRC32),
// not LSE atomics (emulated, slower than LDXR/STXR loops).
uint64_t guest_hwcap();

}  // namespace aa::arm64
