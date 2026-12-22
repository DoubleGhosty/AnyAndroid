// AArch64 code of Android's native libraries (lib/arm64-v8a) on an x86_64 host, by dynamic
// translation (ADR-013): dynarmic's A64 frontend, one translator per thread. Guest code and data
// live at their host addresses (the ELF loader maps the AArch64 objects as it maps the x86_64
// ones); a guest call runs on a stack of its thread and ends when it returns to a sentinel.
//
// A1 (this module so far): calls of AArch64 functions with integer arguments and result.
#pragma once

#include <cstdint>
#include <span>

namespace aa::arm64 {

// Installs the translator in the ELF loader (elf::set_aarch64_runner): AArch64 objects are then
// loaded, and their initializers run through `call`.
void install();

// Calls the AArch64 function at `fn` with up to eight integer or pointer arguments (X0-X7, as
// AAPCS64 passes them) and returns X0.
uint64_t call(uintptr_t fn, std::span<const uint64_t> args);

}  // namespace aa::arm64
