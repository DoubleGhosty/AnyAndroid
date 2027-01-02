// See guest_abi.h. Values from bionic (libc/kernel/uapi/asm-generic and asm-x86) at
// android-17.0.0_r1.
#include "arm64/guest_abi.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "arm64/arm64.h"
#include "bionic/bionic.h"
#include "bionic/files.h"
#include "elf/elf_loader.h"
#include "elf/elf_tls.h"
#include "vfs/process_view.h"

namespace aa::arm64 {

namespace {

// The shim of `name` (x86_64 ABI).
template <typename F>
F shim(const char* name) {
  return reinterpret_cast<F>(bionic::lookup(name));
}

// --- struct stat ---------------------------------------------------------------------------------

// The shims fill x86_64's (144 bytes), arm64's has 128 (bionic/files.h).
using X86Stat = bionic::LinuxStat;
void to_arm64(const X86Stat& x, void* out) { bionic::copy_stat(out, x, bionic::StatLayout::kArm64); }

int AA_SYSV g_stat(const char* path, void* out) {
  X86Stat x;
  int r = shim<int(AA_SYSV*)(const char*, X86Stat*)>("stat")(path, &x);
  if (r == 0) to_arm64(x, out);
  return r;
}
int AA_SYSV g_lstat(const char* path, void* out) {
  X86Stat x;
  int r = shim<int(AA_SYSV*)(const char*, X86Stat*)>("lstat")(path, &x);
  if (r == 0) to_arm64(x, out);
  return r;
}
int AA_SYSV g_fstat(int fd, void* out) {
  X86Stat x;
  int r = shim<int(AA_SYSV*)(int, X86Stat*)>("fstat")(fd, &x);
  if (r == 0) to_arm64(x, out);
  return r;
}
int AA_SYSV g_fstatat(int dirfd, const char* path, void* out, int flags) {
  X86Stat x;
  int r = shim<int(AA_SYSV*)(int, const char*, X86Stat*, int)>("fstatat")(dirfd, path, &x, flags);
  if (r == 0) to_arm64(x, out);
  return r;
}

// Walks and glob give the library's own functions a struct stat.
uintptr_t file_tree_function(std::string_view name) {
  if (void* f = bionic::arm64_file_tree_function(name)) return reinterpret_cast<uintptr_t>(f);
  return reinterpret_cast<uintptr_t>(bionic::arm64_glob_function(name));
}

// --- open flags ----------------------------------------------------------------------------------

// The four flags whose bits differ (asm-generic/fcntl.h for arm64, asm-x86 for x86_64).
constexpr uint32_t kArmDirectory = 040000, kArmNofollow = 0100000, kArmDirect = 0200000, kArmLargefile = 0400000;
constexpr uint32_t kX86Direct = 040000, kX86Largefile = 0100000, kX86Directory = 0200000, kX86Nofollow = 0400000;
constexpr uint32_t kMoved = 040000 | 0100000 | 0200000 | 0400000;

int to_x86_flags(int flags) {
  uint32_t f = uint32_t(flags), r = f & ~kMoved;
  if (f & kArmDirectory) r |= kX86Directory;
  if (f & kArmNofollow) r |= kX86Nofollow;
  if (f & kArmDirect) r |= kX86Direct;
  if (f & kArmLargefile) r |= kX86Largefile;
  return int(r);
}
int to_arm64_flags(int flags) {
  uint32_t f = uint32_t(flags), r = f & ~kMoved;
  if (f & kX86Directory) r |= kArmDirectory;
  if (f & kX86Nofollow) r |= kArmNofollow;
  if (f & kX86Direct) r |= kArmDirect;
  if (f & kX86Largefile) r |= kArmLargefile;
  return int(r);
}

using OpenFn = int(AA_SYSV*)(const char*, int, ...);
using OpenatFn = int(AA_SYSV*)(int, const char*, int, ...);
int AA_SYSV g_open(const char* path, int flags, unsigned mode) {
  return shim<OpenFn>("open")(path, to_x86_flags(flags), mode);
}
int AA_SYSV g_openat(int dirfd, const char* path, int flags, unsigned mode) {
  return shim<OpenatFn>("openat")(dirfd, path, to_x86_flags(flags), mode);
}
// The thread's area (TPIDR_EL0) is the translator's: sixteen slots, the stack guard in the sixth.
void AA_SYSV g_static_tls_bounds(void** begin, void** end) {
  *begin = reinterpret_cast<void*>(uintptr_t(thread_pointer()));
  *end = static_cast<void**>(*begin) + 16;
}
void AA_SYSV g_reset_stack_guards() {
  elf::reset_stack_guard();
  reinterpret_cast<uint64_t*>(uintptr_t(thread_pointer()))[5] = elf::stack_guard();
}
// pthread_getattr_np: the stack of the calling thread is the one its AArch64 code runs on, not Windows' (a garbage
// collector looks for its roots from the stack pointer to there).
int AA_SYSV g_getattr_np(uint64_t thread, uint8_t* attributes) {
  using Get = int(AA_SYSV*)(uint64_t, uint8_t*);
  using Self = uint64_t(AA_SYSV*)();
  static const auto get = reinterpret_cast<Get>(bionic::lookup("pthread_getattr_np"));
  static const auto self = reinterpret_cast<Self>(bionic::lookup("pthread_self"));
  const int error = get(thread, attributes);
  if (!error && thread == self()) {
    const auto [base, size] = guest_stack();
    std::memcpy(attributes + 8, &base, 8);  // pthread_attr_t: flags, then stack_base, stack_size
    std::memcpy(attributes + 16, &size, 8);
  }
  return error;
}
// nsdispatch: the callbacks take a va_list, here AAPCS64's, all of its arguments on the "stack" it points to.
int AA_SYSV g_nsdispatch(void* result, const void* table, const char* database, const char* method, const void* sources,
                         uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
  if (!database || !method || !sources) return 2;  // NS_UNAVAIL
  const uint64_t arguments[] = {a0, a1, a2, a3, a4, a5, a6, a7};
  const struct {
    const void *stack, *gr_top, *vr_top;
    int32_t gr_offs, vr_offs;
  } list{arguments, nullptr, nullptr, 0, 0};
  return shim<int(AA_SYSV*)(void*, const void*, const void*, const void*, size_t)>("nsdispatch$va")(result, table, sources, &list,
                                                                                                   sizeof list);
}
int AA_SYSV g_spawn_addopen(void* actions, int fd, const char* path, int flags, unsigned mode) {
  return shim<int(AA_SYSV*)(void*, int, const char*, int, unsigned)>("posix_spawn_file_actions_addopen")(
      actions, fd, path, to_x86_flags(flags), mode);
}
int AA_SYSV g_open_2(const char* path, int flags) {
  return shim<int(AA_SYSV*)(const char*, int)>("__open_2")(path, to_x86_flags(flags));
}
int AA_SYSV g_openat_2(int dirfd, const char* path, int flags) {
  return shim<int(AA_SYSV*)(int, const char*, int)>("__openat_2")(dirfd, path, to_x86_flags(flags));
}

// fcntl: F_GETFL's result and F_SETFL's argument carry the flags.
constexpr int kFGetfl = 3, kFSetfl = 4;
int AA_SYSV g_fcntl(int fd, int cmd, uint64_t arg) {
  auto real = shim<int(AA_SYSV*)(int, int, ...)>("fcntl");
  if (cmd == kFSetfl) return real(fd, cmd, uint64_t(uint32_t(to_x86_flags(int(arg)))));
  int r = real(fd, cmd, arg);
  return cmd == kFGetfl && r >= 0 ? to_arm64_flags(r) : r;
}

// --- epoll_event ---------------------------------------------------------------------------------

// Packed (12 bytes) on x86_64, naturally aligned (16 bytes) on arm64.
#pragma pack(push, 4)
struct X86Epoll {
  uint32_t events;
  uint64_t data;
};
#pragma pack(pop)
struct Arm64Epoll {
  uint32_t events, pad;
  uint64_t data;
};
static_assert(sizeof(X86Epoll) == 12 && sizeof(Arm64Epoll) == 16);

int AA_SYSV g_epoll_ctl(int epfd, int op, int fd, const Arm64Epoll* event) {
  X86Epoll x{};
  if (event) x = {event->events, event->data};
  return shim<int(AA_SYSV*)(int, int, int, X86Epoll*)>("epoll_ctl")(epfd, op, fd, event ? &x : nullptr);
}
int expand(int n, const std::vector<X86Epoll>& x, Arm64Epoll* out) {
  for (int i = 0; i < n; ++i) out[i] = {x[size_t(i)].events, 0, x[size_t(i)].data};
  return n;
}
int AA_SYSV g_epoll_wait(int epfd, Arm64Epoll* events, int max, int timeout) {
  std::vector<X86Epoll> x(size_t(max > 0 ? max : 1));
  int n = shim<int(AA_SYSV*)(int, X86Epoll*, int, int)>("epoll_wait")(epfd, x.data(), max, timeout);
  return n > 0 ? expand(n, x, events) : n;
}
int AA_SYSV g_epoll_pwait(int epfd, Arm64Epoll* events, int max, int timeout, const void* sigmask) {
  std::vector<X86Epoll> x(size_t(max > 0 ? max : 1));
  int n = shim<int(AA_SYSV*)(int, X86Epoll*, int, int, const void*)>("epoll_pwait")(epfd, x.data(), max, timeout, sigmask);
  return n > 0 ? expand(n, x, events) : n;
}
int AA_SYSV g_epoll_pwait2(int epfd, Arm64Epoll* events, int max, const void* timeout, const void* sigmask) {
  std::vector<X86Epoll> x(size_t(max > 0 ? max : 1));
  int n = shim<int(AA_SYSV*)(int, X86Epoll*, int, const void*, const void*)>("epoll_pwait2")(epfd, x.data(), max, timeout, sigmask);
  return n > 0 ? expand(n, x, events) : n;
}

// --- syscall -------------------------------------------------------------------------------------

// bionic's syscall(): the raw call (guest_syscall), a result in [-4095, -1] turned into -1 and
// errno (libc/arch-arm64/bionic/syscall.S: cmn x0, #(MAX_ERRNO + 1)).
int64_t AA_SYSV g_syscall(int64_t number, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
  const uint64_t args[6] = {a1, a2, a3, a4, a5, a6};
  const int64_t r = guest_syscall(number, args);
  if (r < 0 && r >= -4095) {
    bionic::error_number() = int(-r);
    return -1;
  }
  return r;
}

// --- Floating-point environment ------------------------------------------------------------------

// bionic's libm/fenv-arm64.c reads and writes FPCR and FPSR: AArch64 code, so that the guest's own
// registers are the environment. Values of bits/fenv_arm.h: rounding modes 0-3 (FPCR.RMode, bits
// 22-23: TONEAREST 0, UPWARD 1, DOWNWARD 2, TOWARDZERO 3), exceptions FPSR's cumulative flags
// (INVALID 1, DIVBYZERO 2, OVERFLOW 4, UNDERFLOW 8, INEXACT 0x10, DENORMAL 0x80; FE_ALL_EXCEPT
// 0x9f); fenv_t {uint32 fpcr; uint32 fpsr}. Traps are not supported (feenableexcept -1), as there.
//
//   fegetenv:        mrs x1, fpcr; mrs x2, fpsr; stp w1, w2, [x0]; mov w0, #0; ret
//   fesetenv:        ldp w1, w2, [x0]; msr fpcr, x1; msr fpsr, x2; mov w0, #0; ret
//   feclearexcept:   mov w2, #0x9f; and w0, w0, w2; mrs x1, fpsr; bic w1, w1, w0; msr fpsr, x1; ...
//   fegetexceptflag: (masked excepts) mrs x3, fpsr; and w3, w3, w1; str w3, [x0]; ...
//   fesetexceptflag: (masked excepts) ldr w4, [x0]; mrs x3, fpsr; bic w3, w3, w1; and w4, w4, w1;
//                    orr w3, w3, w4; msr fpsr, x3; ...
//   feraiseexcept:   (masked excepts) mrs x3, fpsr; orr w3, w3, w0; msr fpsr, x3; ...
//   fetestexcept:    (masked excepts) mrs x3, fpsr; and w0, w0, w3; ret
//   fegetround:      mrs x0, fpcr; ubfx w0, w0, #22, #2; ret
//   fesetround:      cmp w0, #3; b.hi 1f; mrs x1, fpcr; bfi w1, w0, #22, #2; msr fpcr, x1;
//                    mov w0, #0; ret; 1: mov w0, #-1; ret
//   feholdexcept:    mrs x1, fpcr; mrs x2, fpsr; stp w1, w2, [x0]; mov w3, #0x9f;
//                    bic w2, w2, w3; msr fpsr, x2; ...
//   feupdateenv:     mrs x3, fpsr; mov w2, #0x9f; and w3, w3, w2; ldp w1, w4, [x0]; msr fpcr, x1;
//                    orr w4, w4, w3; msr fpsr, x4; ...
//   feenableexcept:  mov w0, #-1; ret        fedisableexcept, fegetexcept: mov w0, #0; ret
constexpr uint32_t kFenvCode[] = {
    0xd53b4401, 0xd53b4422, 0x29000801, 0x52800000, 0xd65f03c0,                                       // 0x00 fegetenv
    0x29400801, 0xd51b4401, 0xd51b4422, 0x52800000, 0xd65f03c0,                                       // 0x14 fesetenv
    0x528013e2, 0x0a020000, 0xd53b4421, 0x0a200021, 0xd51b4421, 0x52800000, 0xd65f03c0,               // 0x28 feclearexcept
    0x528013e2, 0x0a020021, 0xd53b4423, 0x0a010063, 0xb9000003, 0x52800000, 0xd65f03c0,               // 0x44 fegetexceptflag
    0x528013e2, 0x0a020021, 0xb9400004, 0xd53b4423, 0x0a210063, 0x0a010084, 0x2a040063, 0xd51b4423,   // 0x60 fesetexceptflag
    0x52800000, 0xd65f03c0,
    0x528013e2, 0x0a020000, 0xd53b4423, 0x2a000063, 0xd51b4423, 0x52800000, 0xd65f03c0,               // 0x88 feraiseexcept
    0x528013e2, 0x0a020000, 0xd53b4423, 0x0a030000, 0xd65f03c0,                                       // 0xa4 fetestexcept
    0xd53b4400, 0x53165c00, 0xd65f03c0,                                                               // 0xb8 fegetround
    0x71000c1f, 0x540000c8, 0xd53b4401, 0x330a0401, 0xd51b4401, 0x52800000, 0xd65f03c0, 0x12800000,   // 0xc4 fesetround
    0xd65f03c0,
    0xd53b4401, 0xd53b4422, 0x29000801, 0x528013e3, 0x0a230042, 0xd51b4422, 0x52800000, 0xd65f03c0,   // 0xe8 feholdexcept
    0xd53b4423, 0x528013e2, 0x0a020063, 0x29401001, 0xd51b4401, 0x2a030084, 0xd51b4424, 0x52800000,   // 0x108 feupdateenv
    0xd65f03c0,
    0x12800000, 0xd65f03c0,                                                                           // 0x12c feenableexcept
    0x52800000, 0xd65f03c0,                                                                           // 0x134 fedisableexcept
};
static_assert(sizeof kFenvCode == 0x13c);
struct FenvEntry {
  std::string_view name;
  size_t offset;
};
constexpr FenvEntry kFenvEntries[] = {
    {"fegetenv", 0x00},         {"fesetenv", 0x14},       {"feclearexcept", 0x28},  {"fegetexceptflag", 0x44},
    {"fesetexceptflag", 0x60},  {"feraiseexcept", 0x88},  {"fetestexcept", 0xa4},   {"fegetround", 0xb8},
    {"fesetround", 0xc4},       {"feholdexcept", 0xe8},   {"feupdateenv", 0x108},   {"feenableexcept", 0x12c},
    {"fedisableexcept", 0x134}, {"fegetexcept", 0x134},
};
// FE_DFL_ENV (&__fe_dfl_env, data of libm): FPCR and FPSR at 0.
const uint32_t kDefaultFenv[2] = {0, 0};

// --- setjmp and longjmp ----------------------------------------------------------------------------

// They save and restore the guest's own registers, so they are AArch64 code (assembled by clang
// from the source below; the translator reads them in a page of their own), in a GuestJmpBuf; the
// translator does the rest (kSaveMaskSvc, kLongjmpSvc). setjmp saves the signal mask, _setjmp does not.
//
//   g_setjmp:    mov x1, #1                       g__setjmp:  mov x1, #0
//   g_sigsetjmp: str x1, [x0]                                 b g_sigsetjmp
//                stp x19, x20, [x0, #16]          g_longjmp:  svc #3
//                ... stp x29, x30, [x0, #96]                  ret
//                mov x2, sp; str x2, [x0, #112]
//                stp d8, d9, [x0, #120] ... d14, d15
//                svc #4; mov x0, #0; ret
constexpr uint32_t kJmpCode[] = {
    0xd2800021, 0xf9000001, 0xa9015013, 0xa9025815, 0xa9036017, 0xa9046819, 0xa905701b, 0xa906781d,  // setjmp
    0x910003e2, 0xf9003802, 0x6d07a408, 0x6d08ac0a, 0x6d09b40c, 0x6d0abc0e, 0xd4000081, 0xd2800000,
    0xd65f03c0, 0xd2800001, 0x17ffffef, 0xd4000061, 0xd65f03c0,  // the end of setjmp, _setjmp, longjmp
};
constexpr size_t kSetjmp = 0, kSigsetjmp = 4, kNoMaskSetjmp = 68, kLongjmp = 76;  // byte offsets
static_assert(offsetof(GuestJmpBuf, x19) == 16 && offsetof(GuestJmpBuf, sp) == 112 && offsetof(GuestJmpBuf, d8) == 120 &&
              sizeof(GuestJmpBuf) <= 32 * 8);
constexpr size_t kFenv = 256;  // kFenvCode in the same page
static_assert(sizeof kJmpCode <= kFenv && kFenv + sizeof kFenvCode <= 4096);

// --- the unwinder's entries -------------------------------------------------------------------------

// _Unwind_RaiseException and its kin capture their caller's registers and may leave others in their place
// (bionic/unwind.cpp): 41 words on the stack, X0-X30, SP, PC, D8-D15, whose address is the host function's fourth
// argument, loaded back when it returns (assembled by clang). An entry gives the function in X16.
//
//   entry:  ldr x16, 1f; b common; 1: .quad <the function's trampoline>
//   common: sub sp, sp, #336                      ldp d8, d9, [sp, #264] ... d14, d15
//           stp x19, x20, [sp, #152] ...          ldp x19, x20, [sp, #152] ... x29, x30
//           stp x29, x30, [sp, #232]              ldp x0, x1, [sp]
//           add x17, sp, #336                     ldp x16, x17, [sp, #248]
//           stp x17, x30, [sp, #248]              mov sp, x16
//           stp d8, d9, [sp, #264] ... d14, d15   br x17
//           mov x3, sp; blr x16
constexpr uint32_t kUnwindCode[] = {
    0xd10543ff, 0xa909d3f3, 0xa90adbf5, 0xa90be3f7, 0xa90cebf9, 0xa90df3fb, 0xa90efbfd, 0x910543f1,
    0xa90ffbf1, 0x6d10a7e8, 0x6d11afea, 0x6d12b7ec, 0x6d13bfee, 0x910003e3, 0xd63f0200, 0x6d50a7e8,
    0x6d51afea, 0x6d52b7ec, 0x6d53bfee, 0xa949d3f3, 0xa94adbf5, 0xa94be3f7, 0xa94cebf9, 0xa94df3fb,
    0xa94efbfd, 0xa94007e0, 0xa94fc7f0, 0x9100021f, 0xd61f0220,
};
constexpr std::string_view kUnwindEntries[] = {"_Unwind_RaiseException", "_Unwind_Resume",    "_Unwind_Resume_or_Rethrow",
                                               "_Unwind_ForcedUnwind",   "_Unwind_Backtrace", "backtrace"};
constexpr size_t kUnwind = 1024, kUnwindEntry = kUnwind + sizeof kUnwindCode + 4, kUnwindEntrySize = 16;
static_assert(kFenv + sizeof kFenvCode <= kUnwind && kUnwindEntry % 8 == 0);

// The page of the translator's own AArch64 stand-ins: kJmpCode at 0, kFenvCode at kFenv, kUnwindCode at kUnwind.
uintptr_t stand_in_code() {
  static const uintptr_t at = [] {
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page) throw std::runtime_error("arm64 : page de setjmp impossible");
    std::memcpy(page, kJmpCode, sizeof kJmpCode);
    std::memcpy(static_cast<uint8_t*>(page) + kFenv, kFenvCode, sizeof kFenvCode);
    std::memcpy(static_cast<uint8_t*>(page) + kUnwind, kUnwindCode, sizeof kUnwindCode);
    for (size_t i = 0; i < std::size(kUnwindEntries); ++i) {
      const std::string name = std::string(kUnwindEntries[i]) + "$arm64";
      const size_t entry = kUnwindEntry + i * kUnwindEntrySize;
      const uint32_t code[] = {0x58000050, 0x14000000u | (uint32_t(int32_t(kUnwind) - int32_t(entry + 4)) / 4 & 0x3ffffff)};
      const uint64_t called = elf::aarch64_translator()->import(reinterpret_cast<uintptr_t>(bionic::lookup(name)), name);
      std::memcpy(static_cast<uint8_t*>(page) + entry, code, sizeof code);
      std::memcpy(static_cast<uint8_t*>(page) + entry + 8, &called, sizeof called);
    }
    DWORD old;
    VirtualProtect(page, 4096, PAGE_READONLY, &old);
    add_own_code(reinterpret_cast<uintptr_t>(page), reinterpret_cast<uintptr_t>(page) + 4096);
    return reinterpret_cast<uintptr_t>(page);
  }();
  return at;
}

// --- getauxval -----------------------------------------------------------------------------------

uint64_t AA_SYSV g_getauxval(uint64_t type) {
  if (const std::optional<uint64_t> value = bionic::auxiliary_value(type, true)) return *value;
  bionic::error_number() = 2;  // ENOENT, as bionic for an absent entry
  return 0;
}

// --- complex numbers ---------------------------------------------------------------------------------

// AAPCS64 passes and returns a _Complex as a homogeneous aggregate, each part in a vector register
// of its own. System V packs a float _Complex into one register and keeps a long double _Complex
// in memory; a double _Complex is the same on both sides.
__extension__ typedef __complex__ float ComplexFloat;
__extension__ typedef __complex__ float __attribute__((mode(TC))) ComplexQuad;  // of __float128, as quadmath.h
struct TwoRegisters {  // returned in %xmm0 and %xmm1
  double first, second;
};
template <typename C, typename T>
C complex_of(T re, T im) {
  C z;
  __real__ z = re;
  __imag__ z = im;
  return z;
}
TwoRegisters two_registers(ComplexFloat z) {
  const float parts[2] = {__real__ z, __imag__ z};
  TwoRegisters r{};
  std::memcpy(&r.first, &parts[0], 4);
  std::memcpy(&r.second, &parts[1], 4);
  return r;
}
// No C type returns two binary128 in %xmm0 and %xmm1: the last thing the function does.
#define AA_RETURN_QUADS(value)                              \
  const ComplexQuad result = value;                         \
  __asm__ volatile("movdqu %0, %%xmm0\n\tmovdqu %1, %%xmm1" \
                   : : "m"(__real__ result), "m"(__imag__ result) : "xmm0", "xmm1")
#define AA_COMPLEX_FUNCTIONS(X) \
  X(cacos) X(cacosh) X(casin) X(casinh) X(catan) X(catanh) X(ccos) X(ccosh) X(cexp) X(clog) X(csin) X(csinh) \
  X(csqrt) X(ctan) X(ctanh) X(cproj) X(conj)
#define AA_REAL_FUNCTIONS(X) X(cabs) X(carg) X(creal) X(cimag)
#define X(name)                                                                                                   \
  TwoRegisters AA_SYSV g_##name##f(float re, float im) {                                                          \
    return two_registers(shim<ComplexFloat(AA_SYSV*)(ComplexFloat)>(#name "f")(complex_of<ComplexFloat>(re, im))); \
  }                                                                                                               \
  void AA_SYSV g_##name##l(__float128 re, __float128 im) {                                                        \
    AA_RETURN_QUADS(shim<ComplexQuad(AA_SYSV*)(ComplexQuad)>(#name "l")(complex_of<ComplexQuad>(re, im)));         \
  }
AA_COMPLEX_FUNCTIONS(X)
#undef X
#define X(name)                                                                                         \
  float AA_SYSV g_##name##f(float re, float im) {                                                       \
    return shim<float(AA_SYSV*)(ComplexFloat)>(#name "f")(complex_of<ComplexFloat>(re, im));             \
  }                                                                                                     \
  __float128 AA_SYSV g_##name##l(__float128 re, __float128 im) {                                        \
    return shim<__float128(AA_SYSV*)(ComplexQuad)>(#name "l")(complex_of<ComplexQuad>(re, im));          \
  }
AA_REAL_FUNCTIONS(X)
#undef X
TwoRegisters AA_SYSV g_cpowf(float re, float im, float power_re, float power_im) {
  return two_registers(shim<ComplexFloat(AA_SYSV*)(ComplexFloat, ComplexFloat)>("cpowf")(
      complex_of<ComplexFloat>(re, im), complex_of<ComplexFloat>(power_re, power_im)));
}
void AA_SYSV g_cpowl(__float128 re, __float128 im, __float128 power_re, __float128 power_im) {
  AA_RETURN_QUADS(shim<ComplexQuad(AA_SYSV*)(ComplexQuad, ComplexQuad)>("cpowl")(
      complex_of<ComplexQuad>(re, im), complex_of<ComplexQuad>(power_re, power_im)));
}

}  // namespace

uint64_t guest_hwcap() {
  // HWCAP_FP | HWCAP_ASIMD | HWCAP_AES | HWCAP_PMULL | HWCAP_SHA1 | HWCAP_SHA2 | HWCAP_CRC32
  static_assert(vfs::kAarch64Hwcap == ((1u << 0) | (1u << 1) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 7)));
  return vfs::kAarch64Hwcap;
}

uintptr_t guest_override(std::string_view name) {
  static const std::unordered_map<std::string, uintptr_t> kOverrides = [] {
    auto f = [](auto fn) { return reinterpret_cast<uintptr_t>(fn); };
    return std::unordered_map<std::string, uintptr_t>{
        {"stat", f(&g_stat)},           {"stat64", f(&g_stat)},           {"lstat", f(&g_lstat)},
        {"lstat64", f(&g_lstat)},       {"fstat", f(&g_fstat)},           {"fstat64", f(&g_fstat)},
        {"fstatat", f(&g_fstatat)},     {"fstatat64", f(&g_fstatat)},     {"open", f(&g_open)},
        {"open64", f(&g_open)},         {"openat", f(&g_openat)},         {"openat64", f(&g_openat)},
        {"posix_spawn_file_actions_addopen", f(&g_spawn_addopen)},
        {"nsdispatch", f(&g_nsdispatch)},
        {"pthread_getattr_np", f(&g_getattr_np)},
        {"__libc_get_static_tls_bounds", f(&g_static_tls_bounds)},
        {"android_reset_stack_guards", f(&g_reset_stack_guards)},
        {"__open_2", f(&g_open_2)},     {"__openat_2", f(&g_openat_2)},   {"fcntl", f(&g_fcntl)},
        {"epoll_ctl", f(&g_epoll_ctl)}, {"epoll_wait", f(&g_epoll_wait)}, {"epoll_pwait", f(&g_epoll_pwait)},
        {"epoll_pwait64", f(&g_epoll_pwait)}, {"epoll_pwait2", f(&g_epoll_pwait2)}, {"epoll_pwait2_64", f(&g_epoll_pwait2)},
        {"syscall", f(&g_syscall)},     {"getauxval", f(&g_getauxval)},
#define X(name) {#name "f", f(&g_##name##f)}, {#name "l", f(&g_##name##l)},
        AA_COMPLEX_FUNCTIONS(X) AA_REAL_FUNCTIONS(X) X(cpow)
#undef X
    };
  }();
  auto it = kOverrides.find(std::string(name));
  if (it != kOverrides.end()) return it->second;
  if (const uintptr_t f = file_tree_function(name)) return f;
  // AArch64 code (the translator runs it like the library's own).
  if (name == "setjmp") return stand_in_code() + kSetjmp;
  if (name == "_setjmp") return stand_in_code() + kNoMaskSetjmp;
  if (name == "sigsetjmp") return stand_in_code() + kSigsetjmp;
  if (name == "longjmp" || name == "_longjmp" || name == "siglongjmp") return stand_in_code() + kLongjmp;
  for (const FenvEntry& e : kFenvEntries) {
    if (e.name == name) return stand_in_code() + kFenv + e.offset;
  }
  for (size_t i = 0; i < std::size(kUnwindEntries); ++i) {
    if (kUnwindEntries[i] == name) return stand_in_code() + kUnwindEntry + i * kUnwindEntrySize;
  }
  // Data.
  if (name == "__fe_dfl_env") return reinterpret_cast<uintptr_t>(kDefaultFenv);
  return 0;
}

bool guest_indirect_result(std::string_view name) { return name == "mallinfo"; }

ByValue guest_by_value(std::string_view name) {
  // media_status_t (AMediaCodec*, AMediaCodecOnAsyncNotifyCallback /* four pointers */, void*)
  if (name == "AMediaCodec_setAsyncNotifyCallback") return {1, 4};
  if (name == "ns_msg_getflag") return {0, 10};  // ns_msg
  return {};
}

// Arm64's numbers (asm-generic/unistd.h) to the shims; futex, gettid and getrandom through the
// shim's syscall, at x86_64's numbers (asm-x86/unistd_64.h: 202, 186, 318).
int64_t guest_syscall(int64_t number, const uint64_t args[6]) {
  return bionic::system_call(number, args, true, [](std::string_view name) {
    const uintptr_t own = guest_override(name);
    return own ? own : reinterpret_cast<uintptr_t>(bionic::lookup(name));
  });
}

}  // namespace aa::arm64
