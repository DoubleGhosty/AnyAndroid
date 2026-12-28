// AArch64 code of Android's native libraries (lib/arm64-v8a) on an x86_64 host, by dynamic
// translation (ADR-013): dynarmic's A64 frontend, one translator per thread. Guest code and data
// live at their host addresses (the ELF loader maps the AArch64 objects as it maps the x86_64
// ones); a guest call runs on a stack of its thread and ends when it returns to a sentinel.
//
// A1: calls of AArch64 functions with integer arguments and result. A2: imports of the host's
// functions through trampolines (SVC #1 then RET; the entry's index follows), AAPCS64 converted to
// System V by host_call.S: X0-X5 to the six integer registers, X6, X7 and eight words of the
// guest's stack to the host's stack, V0-V7 to XMM0-7 (%al = 8 for variadic callees); a va_list of
// the printf and scanf families is rebuilt from its format; RAX, RDX, XMM0, XMM1 go back to X0, X1,
// V0, V1.
// A3: the host calls AArch64 functions (callbacks such as qsort's comparator, pthread_create's
// routine) as System V code: their pages are not executable, the fault resumes in a stub that runs
// the translator; each thread has a translator per nesting level (guest -> host -> guest) and a
// TLS block for TPIDR_EL0 (stack guard at slot 5); R_AARCH64_TLSDESC resolves through the
// translator to the ELF TLS blocks of elf_tls.h.
// A4 (part): LDXR/STXR through dynarmic's global monitor (STXR as a host compare-and-swap), the
// LSE atomics dynarmic does not decode emulated with host atomics, and branches into host code
// (function pointers of the host: JNI tables, dlsym) turned into host calls; the imports whose arm64
// ABI differs bind to stand-ins (guest_abi.h); a log of changed code ranges (libraries mapped and
// unmapped, IC IVAU) invalidates every translator's stale translations. Direct system calls
// (SVC #0) go to guest_syscall; fenv works on the guest's FPCR and FPSR, one environment per thread
// across nesting levels; a structure returned in memory (X8) is passed as System V's hidden first
// argument; printf positions (`%n$`) in a va_list are resolved before the host's printf.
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
// The same for a function whose result is a double (D0).
double call_double(uintptr_t fn, std::span<const uint64_t> args);
// Whether `fn` is AArch64 code: a function of a library loaded by the translator.
bool is_code(const void* fn);
// Calls a native method (JNI) of AArch64 code: X0-X7, D0-D7, the words of its stack arguments; the
// result is D0's bits when `fp`, X0 otherwise. A fault that no handler takes ends the process.
uint64_t call_method(const void* fn, const uint64_t* x, const uint64_t* d, const uint64_t* stack, size_t words, bool fp);
// The calling thread's TPIDR_EL0: its block of bionic's arm64 TLS slots.
uint64_t thread_pointer();

// A host function, reached by AArch64 code through a pointer (a JNIEnv slot), whose argument
// `va_arg` is a va_list of JNI arguments: those of the method its argument `method_arg` (a
// jmethodID) names. The AAPCS64 va_list is rebuilt as a System V one from the method's signature.
// `variadic`: the function that takes the same arguments as "...", from `va_arg` on (CallIntMethod
// for CallIntMethodV); AArch64 code calling it reaches `fn`, its arguments found the same way,
// whatever their number.
void register_jni_va_function(uintptr_t fn, uintptr_t variadic, uint8_t method_arg, uint8_t va_arg);
// The JNI signature ("(IJ)V") of a jmethodID, for register_jni_va_function.
void set_jni_signature(const char* (*signature)(uint64_t method));

}  // namespace aa::arm64
