#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The memory of this process as /proc/self/maps, statm and smaps_rollup show it.
namespace aa::vfs {

struct MemoryRegion {
  uint64_t begin = 0, end = 0;
  bool read = false, write = false, execute = false, shared = false;
  uint64_t offset = 0, inode = 0, device = 0;
  std::string name;
};

// Every range that Windows has reserved or committed, in order. Names: process_view().mappings' for the application's
// libraries and mapped files, the threads' stacks, "[anon:host]" for the images and files of the host, whose paths
// are not the application's to know.
std::vector<MemoryRegion> memory_map();
// The same as the kernel prints it.
std::string maps_text(const std::vector<MemoryRegion>& regions);

// "[stack]", or "[anon:stack_and_tls:<tid>]" as bionic names those of the other threads.
std::string stack_name(uint32_t tid);
struct Stack {
  uint64_t low = 0, high = 0;  // low: of what is reserved for it
};
Stack stack_of_thread(uint32_t tid);

// What of the memory is present, in bytes.
struct ResidentMemory {
  uint64_t total = 0, anonymous = 0;  // anonymous: this process's alone; the rest is files, its own or the host's
  uint64_t proportional = 0;          // Pss: a shared page counted for its part
  uint64_t shared = 0;                // pages another process has too
};
ResidentMemory resident_memory();

}  // namespace aa::vfs
