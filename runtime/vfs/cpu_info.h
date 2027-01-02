#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// The machine's processors as the kernel describes them: /proc/cpuinfo and /sys/devices/system/cpu.
namespace aa::vfs {

class Mount;

// How many there are: what sysconf, sched_getaffinity and Runtime.availableProcessors say too.
uint32_t processor_count();
// Numbers as the kernel prints a set of processors: "0-3,8" and, in groups of 32 bits for `count` processors,
// "ffffffff,0000000f" (%*pbl, %*pb).
std::string processor_list(const std::vector<uint32_t>& cpus);
std::string processor_mask(const std::vector<uint32_t>& cpus, uint32_t count);

// /proc/cpuinfo: of the processor the application's native code runs on, this one or the translator's AArch64.
std::string cpuinfo_text(bool aarch64);

// /sys: the processors' directory, the only one an application reads; the others are there, closed.
std::unique_ptr<Mount> sys_mount();

}  // namespace aa::vfs
