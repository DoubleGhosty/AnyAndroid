// See guest_abi.h. Values from bionic (libc/kernel/uapi/asm-generic and asm-x86) at
// android-17.0.0_r1.
#include "arm64/guest_abi.h"

#include <windows.h>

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

// The numbers the shim's syscall knows, arm64's (asm-generic/unistd.h) to x86_64's; any other is
// ENOSYS there too.
int64_t AA_SYSV g_syscall(int64_t number, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
  static const std::unordered_map<int64_t, int64_t> kNumbers = {
      {98, 202},   // futex
      {178, 186},  // gettid
      {278, 318},  // getrandom
  };
  auto it = kNumbers.find(number);
  int64_t x86 = it != kNumbers.end() ? it->second : -1;
  return shim<int64_t(AA_SYSV*)(int64_t, ...)>("syscall")(x86, a1, a2, a3, a4, a5, a6);
}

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

uintptr_t jmp_code() {
  static const uintptr_t at = [] {
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page) throw std::runtime_error("arm64 : page de setjmp impossible");
    std::memcpy(page, kJmpCode, sizeof kJmpCode);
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
        {"syscall", f(&g_syscall)},     {"getauxval", f(&g_getauxval)},
    };
  }();
  auto it = kOverrides.find(std::string(name));
  if (it != kOverrides.end()) return it->second;
  // AArch64 code (the translator runs it like the library's own).
  if (name == "setjmp" || name == "_setjmp") return jmp_code() + kSetjmp;
  if (name == "sigsetjmp") return jmp_code() + kSigsetjmp;
  if (name == "longjmp" || name == "_longjmp" || name == "siglongjmp") return jmp_code() + kLongjmp;
  return 0;
}

}  // namespace aa::arm64
