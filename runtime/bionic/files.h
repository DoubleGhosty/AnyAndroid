#pragma once

// What the file functions of the C library share: descriptors (files.cpp), paths (paths.cpp),
// directories (directories.cpp, glob.cpp, file_tree.cpp) and terminals (terminals.cpp).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "bionic/bionic.h"
#include "bionic/internal.h"
#include "vfs/vfs.h"

namespace aa::bionic {

// fcntl.h: the AT_* constants of the kernel.
constexpr int kAtFdCwd = -100, kAtSymlinkNoFollow = 0x100, kAtRemoveDir = 0x200, kAtSymlinkFollow = 0x400,
              kAtNoAutomount = 0x800, kAtEmptyPath = 0x1000;

// bionic's struct stat on x86_64 (sys/stat.h, __STAT64_BODY): 144 bytes.
struct LinuxStat {
  uint64_t st_dev, st_ino, st_nlink;
  uint32_t st_mode, st_uid, st_gid, pad0;
  uint64_t st_rdev;
  int64_t st_size, st_blksize, st_blocks;
  int64_t st_atime, st_atime_nsec, st_mtime, st_mtime_nsec, st_ctime, st_ctime_nsec;
  int64_t pad3[3];
};
static_assert(sizeof(LinuxStat) == 144);
// On arm64 (asm-generic/stat.h): 128 bytes, the fields in another order.
struct Arm64Stat {
  uint64_t st_dev, st_ino;
  uint32_t st_mode, st_nlink, st_uid, st_gid;
  uint64_t st_rdev, pad1;
  int64_t st_size;
  int32_t st_blksize, pad2;
  int64_t st_blocks;
  int64_t st_atime, st_atime_nsec, st_mtime, st_mtime_nsec, st_ctime, st_ctime_nsec;
  uint32_t unused[2];
};
static_assert(sizeof(Arm64Stat) == 128);
void fill(LinuxStat* out, const vfs::VStat& s);
Arm64Stat to_arm64(const LinuxStat& s);

// Whose struct stat a function that walks files hands to the .so: an arm64 one reads its own.
enum class StatLayout { kX86, kArm64 };
void copy_stat(void* out, const LinuxStat& s, StatLayout layout);

inline bool is_std(int fd) { return fd >= 0 && fd <= 2; }  // the host's standard streams

// A path given by the .so, absolute: from the current directory, or from the directory `dirfd` is
// open on (AT_FDCWD: the current one). Throws VfsError as the kernel fails: EFAULT for null, ENOENT
// for "", EBADF and ENOTDIR for the descriptor of a relative path. Inside on_vfs.
std::string absolute(const char* path);
std::string absolute_at(vfs::Vfs& v, int dirfd, const char* path);

// fstatat, fchdir, open(2) at a directory: -1 with errno.
int stat_at(int dirfd, const char* path, LinuxStat* out, int flags);
int change_directory(int fd);
int open_at(int dirfd, const char* path, int flags, uint32_t mode);
int make_directory(const char* path, uint32_t mode);

// Runs `f` on the VFS: 0, or -1 with errno.
template <typename F>
int done(F f) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    f(v);
    return 0;
  });
}

// bionic's struct dirent on LP64, the same on both architectures.
struct LinuxDirent {
  uint64_t d_ino;
  int64_t d_off;
  uint16_t d_reclen;
  uint8_t d_type;
  char d_name[256];
};
static_assert(sizeof(LinuxDirent) == 280);
// dirent.h, for the functions that walk directories.
struct Dir;
Dir* open_directory(const char* path);
LinuxDirent* read_directory(Dir* d);
int close_directory(Dir* d);
int directory_descriptor(const Dir* d);

// The functions of fts.h, ftw.h and glob.h that give or take a struct stat, for an arm64 library
// (file_tree.cpp, glob.cpp); null for another name.
void* arm64_file_tree_function(std::string_view name);
void* arm64_glob_function(std::string_view name);

}  // namespace aa::bionic
