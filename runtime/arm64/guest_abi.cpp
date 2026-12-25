// See guest_abi.h. Values from bionic (libc/kernel/uapi/asm-generic and asm-x86) at
// android-17.0.0_r1.
#include "arm64/guest_abi.h"

#include <windows.h>

#include <malloc.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "bionic/bionic.h"

#define AA_SYSV __attribute__((sysv_abi))

namespace aa::arm64 {

namespace {

// The shim of `name` (x86_64 ABI).
template <typename F>
F shim(const char* name) {
  return reinterpret_cast<F>(bionic::lookup(name));
}

// --- struct stat ---------------------------------------------------------------------------------

// x86_64 (asm-x86/asm/stat.h): 144 bytes.
struct X86Stat {
  uint64_t dev, ino, nlink;
  uint32_t mode, uid, gid, pad0;
  uint64_t rdev;
  int64_t size, blksize, blocks;
  int64_t atime, atime_nsec, mtime, mtime_nsec, ctime, ctime_nsec;
  int64_t unused[3];
};
static_assert(sizeof(X86Stat) == 144);
// arm64 (asm-generic/stat.h): 128 bytes.
struct Arm64Stat {
  uint64_t dev, ino;
  uint32_t mode, nlink, uid, gid;
  uint64_t rdev, pad1;
  int64_t size;
  int32_t blksize, pad2;
  int64_t blocks;
  int64_t atime, atime_nsec, mtime, mtime_nsec, ctime, ctime_nsec;
  uint32_t unused[2];
};
static_assert(sizeof(Arm64Stat) == 128);

void to_arm64(const X86Stat& x, void* out) {
  Arm64Stat a{};
  a.dev = x.dev;
  a.ino = x.ino;
  a.mode = x.mode;
  a.nlink = uint32_t(x.nlink);
  a.uid = x.uid;
  a.gid = x.gid;
  a.rdev = x.rdev;
  a.size = x.size;
  a.blksize = int32_t(x.blksize);
  a.blocks = x.blocks;
  a.atime = x.atime;
  a.atime_nsec = x.atime_nsec;
  a.mtime = x.mtime;
  a.mtime_nsec = x.mtime_nsec;
  a.ctime = x.ctime;
  a.ctime_nsec = x.ctime_nsec;
  std::memcpy(out, &a, sizeof a);
}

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

// --- mallinfo ------------------------------------------------------------------------------------

// bionic's struct mallinfo (malloc.h; mallinfo2 is the same symbol): ten size_t, 80 bytes,
// returned in memory.
struct Mallinfo {
  uint64_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost;
};
static_assert(sizeof(Mallinfo) == 80);

// The shims' malloc is the C runtime's, on its heap: the committed bytes of its regions (arena),
// the blocks in use (uordblks; those outside every region, allocated apart by the system, also in
// hblkhd), the free blocks (fordblks, their count in ordblks). The unused fields stay 0.
Mallinfo* AA_SYSV g_mallinfo(Mallinfo* out) {
  Mallinfo m{};
  HANDLE heap = reinterpret_cast<HANDLE>(_get_heap_handle());
  if (HeapLock(heap)) {
    PROCESS_HEAP_ENTRY e{};
    uintptr_t first = 0, last = 0;  // the current region's blocks
    while (HeapWalk(heap, &e)) {
      const uintptr_t at = reinterpret_cast<uintptr_t>(e.lpData);
      if (e.wFlags & PROCESS_HEAP_REGION) {
        m.arena += e.Region.dwCommittedSize;
        first = reinterpret_cast<uintptr_t>(e.Region.lpFirstBlock);
        last = reinterpret_cast<uintptr_t>(e.Region.lpLastBlock);
      } else if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY) {
        m.uordblks += e.cbData;
        if (at < first || at >= last) m.hblkhd += e.cbData;
      } else if (!(e.wFlags & PROCESS_HEAP_UNCOMMITTED_RANGE)) {
        m.fordblks += e.cbData;
        ++m.ordblks;
      }
    }
    HeapUnlock(heap);
  }
  m.usmblks = m.arena + m.hblkhd;
  std::memcpy(out, &m, sizeof m);
  return out;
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
// from the source below; the translator reads them in a page of their own). jmp_buf: [0] the
// savemask of sigsetjmp, x19-x30 at words 2-13, sp at 14, d8-d15 at 15-22, inside bionic's 32
// words. The signal mask is neither saved nor restored (sigsetjmp's savemask is only kept).
//
//   g_setjmp:    mov x1, #1                  g_longjmp:   ldp x19, x20, [x0, #16]
//   g_sigsetjmp: str x1, [x0]                             ... ldp x29, x30, [x0, #96]
//                stp x19, x20, [x0, #16]                  ldr x2, [x0, #112]; mov sp, x2
//                ... stp x29, x30, [x0, #96]              ldp d8, d9, [x0, #120] ... d14, d15
//                mov x2, sp; str x2, [x0, #112]           cmp w1, #0
//                stp d8, d9, [x0, #120] ... d14, d15      csinc w0, w1, wzr, ne   (0 -> 1)
//                mov x0, #0; ret                          ret
constexpr uint32_t kJmpCode[] = {
    0xd2800021, 0xf9000001, 0xa9015013, 0xa9025815, 0xa9036017, 0xa9046819, 0xa905701b, 0xa906781d,  // setjmp
    0x910003e2, 0xf9003802, 0x6d07a408, 0x6d08ac0a, 0x6d09b40c, 0x6d0abc0e, 0xd2800000, 0xd65f03c0,
    0xa9415013, 0xa9425815, 0xa9436017, 0xa9446819, 0xa945701b, 0xa946781d, 0xf9403802, 0x9100005f,  // longjmp
    0x6d47a408, 0x6d48ac0a, 0x6d49b40c, 0x6d4abc0e, 0x7100003f, 0x1a9f1420, 0xd65f03c0,
};
constexpr size_t kSetjmp = 0, kSigsetjmp = 4, kLongjmp = 64;  // byte offsets
constexpr size_t kFenv = 256;  // kFenvCode in the same page
static_assert(sizeof kJmpCode <= kFenv && kFenv + sizeof kFenvCode <= 4096);

// The page of the translator's own AArch64 stand-ins: kJmpCode at 0, kFenvCode at kFenv.
uintptr_t stand_in_code() {
  static const uintptr_t at = [] {
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page) throw std::runtime_error("arm64 : page de setjmp impossible");
    std::memcpy(page, kJmpCode, sizeof kJmpCode);
    std::memcpy(static_cast<uint8_t*>(page) + kFenv, kFenvCode, sizeof kFenvCode);
    DWORD old;
    VirtualProtect(page, 4096, PAGE_READONLY, &old);
    return reinterpret_cast<uintptr_t>(page);
  }();
  return at;
}

// --- getauxval -----------------------------------------------------------------------------------

constexpr uint64_t kAtPagesz = 6, kAtHwcap = 16, kAtHwcap2 = 26;
uint64_t AA_SYSV g_getauxval(uint64_t type) {
  if (type == kAtHwcap) return guest_hwcap();
  if (type == kAtPagesz) return 4096;
  if (type == kAtHwcap2) return 0;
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
  return (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 7);
}

uintptr_t guest_override(std::string_view name) {
  static const std::unordered_map<std::string, uintptr_t> kOverrides = [] {
    auto f = [](auto fn) { return reinterpret_cast<uintptr_t>(fn); };
    return std::unordered_map<std::string, uintptr_t>{
        {"stat", f(&g_stat)},           {"stat64", f(&g_stat)},           {"lstat", f(&g_lstat)},
        {"lstat64", f(&g_lstat)},       {"fstat", f(&g_fstat)},           {"fstat64", f(&g_fstat)},
        {"fstatat", f(&g_fstatat)},     {"fstatat64", f(&g_fstatat)},     {"open", f(&g_open)},
        {"open64", f(&g_open)},         {"openat", f(&g_openat)},         {"openat64", f(&g_openat)},
        {"__open_2", f(&g_open_2)},     {"__openat_2", f(&g_openat_2)},   {"fcntl", f(&g_fcntl)},
        {"epoll_ctl", f(&g_epoll_ctl)}, {"epoll_wait", f(&g_epoll_wait)}, {"epoll_pwait", f(&g_epoll_pwait)},
        {"syscall", f(&g_syscall)},     {"getauxval", f(&g_getauxval)},   {"mallinfo", f(&g_mallinfo)},
#define X(name) {#name "f", f(&g_##name##f)}, {#name "l", f(&g_##name##l)},
        AA_COMPLEX_FUNCTIONS(X) AA_REAL_FUNCTIONS(X) X(cpow)
#undef X
    };
  }();
  auto it = kOverrides.find(std::string(name));
  if (it != kOverrides.end()) return it->second;
  // AArch64 code (the translator runs it like the library's own).
  if (name == "setjmp" || name == "_setjmp") return stand_in_code() + kSetjmp;
  if (name == "sigsetjmp") return stand_in_code() + kSigsetjmp;
  if (name == "longjmp" || name == "_longjmp" || name == "siglongjmp") return stand_in_code() + kLongjmp;
  for (const FenvEntry& e : kFenvEntries) {
    if (e.name == name) return stand_in_code() + kFenv + e.offset;
  }
  // Data.
  if (name == "__fe_dfl_env") return reinterpret_cast<uintptr_t>(kDefaultFenv);
  return 0;
}

bool guest_indirect_result(std::string_view name) { return name == "mallinfo"; }

ByValue guest_by_value(std::string_view name) {
  // media_status_t (AMediaCodec*, AMediaCodecOnAsyncNotifyCallback /* four pointers */, void*)
  if (name == "AMediaCodec_setAsyncNotifyCallback") return {1, 4};
  return {};
}

// Arm64's numbers (asm-generic/unistd.h) to the shims; futex, gettid and getrandom through the
// shim's syscall, at x86_64's numbers (asm-x86/unistd_64.h: 202, 186, 318).
int64_t guest_syscall(int64_t number, const uint64_t a[6]) {
  constexpr int64_t kOpenat = 56, kClose = 57, kRead = 63, kWrite = 64, kExitGroup = 94, kFutex = 98, kNanosleep = 101,
                    kClockGettime = 113, kSchedYield = 124, kGetpid = 172, kGettid = 178, kGetrandom = 278;
  constexpr int64_t kEnosys = 38;
  auto p = [](uint64_t v) { return reinterpret_cast<void*>(uintptr_t(v)); };
  using Syscall = int64_t(AA_SYSV*)(int64_t, ...);
  int& error = bionic::error_number();
  const int saved = error;
  int64_t r;
  switch (number) {
    case kOpenat: r = g_openat(int(a[0]), static_cast<const char*>(p(a[1])), int(a[2]), unsigned(a[3])); break;
    case kClose: r = shim<int(AA_SYSV*)(int)>("close")(int(a[0])); break;
    case kRead: r = shim<int64_t(AA_SYSV*)(int, void*, size_t)>("read")(int(a[0]), p(a[1]), size_t(a[2])); break;
    case kWrite: r = shim<int64_t(AA_SYSV*)(int, const void*, size_t)>("write")(int(a[0]), p(a[1]), size_t(a[2])); break;
    case kExitGroup: shim<void(AA_SYSV*)(int)>("_exit")(int(a[0])); return 0;  // does not return
    case kFutex: r = shim<Syscall>("syscall")(202, a[0], a[1], a[2], a[3], a[4], a[5]); break;
    case kNanosleep: r = shim<int(AA_SYSV*)(const void*, void*)>("nanosleep")(p(a[0]), p(a[1])); break;
    case kClockGettime: r = shim<int(AA_SYSV*)(int, void*)>("clock_gettime")(int(a[0]), p(a[1])); break;
    case kSchedYield: r = shim<int(AA_SYSV*)()>("sched_yield")(); break;
    case kGetpid: r = shim<int(AA_SYSV*)()>("getpid")(); break;
    case kGettid: r = shim<Syscall>("syscall")(186); break;
    case kGetrandom: r = shim<Syscall>("syscall")(318, a[0], a[1], a[2]); break;
    default: return -kEnosys;
  }
  if (r == -1) r = -int64_t(error);  // the shims fail as libc does: -1 and errno
  error = saved;
  return r;
}

}  // namespace aa::arm64
