#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// What /proc shows of this process that the layers above the file system know: the native code's mappings, limits,
// environment. Each is absent until bionic gives it (bionic::publish_process_view).
namespace aa::vfs {

// AT_HWCAP of the AArch64 processor the translator stands for (runtime/arm64), and the Features line of its cpuinfo:
// fp asimd aes pmull sha1 sha2 crc32.
inline constexpr uint64_t kAarch64Hwcap = 0xFB;

// Memory an Android process would have under this name in /proc/self/maps. Page-aligned.
struct MappedPart {
  uint64_t begin = 0, end = 0;
  std::string name;  // a path of the VFS, or "[anon:...]"
  uint64_t offset = 0, inode = 0, device = 0;
  bool shared = false;
  bool code = false;  // AArch64 code: pages that Windows has as readable only
};

struct ResourceLimit {
  uint64_t soft, hard;  // ~0: unlimited
};

struct ProcessView {
  bool aarch64 = false;  // the application's native code is AArch64's (mount_application)
  std::function<std::vector<std::string>()> arguments;  // of a program run as such, before anything names the process
  std::function<std::string()> current_directory;
  std::function<std::vector<std::pair<std::string, std::string>>()> environment;  // the one the process started with
  std::function<std::vector<std::pair<uint64_t, uint64_t>>()> auxiliary_vector;   // without AT_NULL
  std::function<std::vector<MappedPart>()> mappings;                              // in any order, without overlap
  std::function<ResourceLimit(int)> limit;                                        // by RLIMIT_*
  std::function<uint32_t()> umask;
};
ProcessView& process_view();

}  // namespace aa::vfs
