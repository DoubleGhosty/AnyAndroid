// /proc/cpuinfo (arch/x86/kernel/cpu/proc.c, arch/arm64/kernel/cpuinfo.c) and /sys/devices/system/cpu
// (drivers/base/cpu.c, drivers/base/topology.c, drivers/cpufreq/cpufreq.c) of Linux 6.12, from CPUID and what Windows
// says of the processors.
#include "vfs/cpu_info.h"

#include <cpuid.h>
#include <windows.h>
#include <powrprof.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <string_view>
#include <thread>
#include <utility>

#include "vfs/process_view.h"
#include "vfs/text_file.h"
#include "vfs/vfs.h"

namespace aa::vfs {

namespace {

// --- The processors ------------------------------------------------------------------------------

struct Registers {
  uint32_t a = 0, b = 0, c = 0, d = 0;
};
Registers cpuid(uint32_t leaf, uint32_t sub = 0) {
  Registers r;
  if (__get_cpuid_max(leaf & 0x80000000u, nullptr) >= leaf) __cpuid_count(leaf, sub, r.a, r.b, r.c, r.d);
  return r;
}

struct Processor {
  uint32_t package = 0, core = 0, apic = 0;  // `core`: its number in the package
  std::vector<uint32_t> threads, in_package;  // those of the same core, of the same package, itself included
  uint32_t cores_in_package = 1;
};

// The number of a processor of Windows' groups: they follow one another.
uint32_t number_of(WORD group, int bit) {
  uint32_t n = uint32_t(bit);
  for (WORD g = 0; g < group; ++g) n += GetActiveProcessorCount(g);
  return n;
}

std::vector<Processor> read_processors() {
  std::vector<Processor> cpus(processor_count());
  DWORD size = 0;
  GetLogicalProcessorInformationEx(RelationAll, nullptr, &size);
  std::vector<uint8_t> buffer(size);
  auto* first = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data());
  if (!size || !GetLogicalProcessorInformationEx(RelationAll, first, &size)) size = 0;
  auto each = [&](LOGICAL_PROCESSOR_RELATIONSHIP wanted, auto found) {
    for (DWORD at = 0; at < size;) {
      const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + at);
      if (info->Relationship == wanted) {
        std::vector<uint32_t> members;
        for (WORD g = 0; g < info->Processor.GroupCount; ++g) {
          const GROUP_AFFINITY& mask = info->Processor.GroupMask[g];
          for (int bit = 0; bit < 64; ++bit) {
            const uint32_t n = number_of(mask.Group, bit);
            if ((mask.Mask >> bit & 1) && n < cpus.size()) members.push_back(n);
          }
        }
        std::sort(members.begin(), members.end());
        found(members);
      }
      at += info->Size;
    }
  };
  uint32_t package = 0;
  each(RelationProcessorPackage, [&](const std::vector<uint32_t>& members) {
    for (uint32_t n : members) cpus[n].package = package, cpus[n].in_package = members;
    ++package;
  });
  std::vector<uint32_t> cores(std::max<uint32_t>(package, 1));
  each(RelationProcessorCore, [&](const std::vector<uint32_t>& members) {
    if (members.empty()) return;
    const uint32_t core = cores[cpus[members[0]].package]++;
    for (uint32_t n : members) cpus[n].core = core, cpus[n].threads = members;
  });
  for (uint32_t n = 0; n < cpus.size(); ++n) {
    Processor& cpu = cpus[n];
    if (cpu.threads.empty()) cpu.threads = {n};
    if (cpu.in_package.empty()) cpu.in_package = {n};
    cpu.cores_in_package = std::max<uint32_t>(cores[cpu.package], 1);
    cpu.apic = n;
  }
  // Each one's APIC number is known to itself alone.
  std::thread([&] {
    const bool extended = cpuid(0xB).b != 0;
    uint32_t n = 0;
    for (WORD g = 0; g < GetActiveProcessorGroupCount(); ++g) {
      for (DWORD bit = 0; bit < GetActiveProcessorCount(g); ++bit, ++n) {
        GROUP_AFFINITY one{};
        one.Group = g;
        one.Mask = KAFFINITY(1) << bit;
        if (n >= cpus.size() || !SetThreadGroupAffinity(GetCurrentThread(), &one, nullptr)) continue;
        cpus[n].apic = extended ? cpuid(0xB).d : cpuid(1).b >> 24;
      }
    }
  }).join();
  return cpus;
}
const std::vector<Processor>& processors() {
  static const std::vector<Processor> cpus = read_processors();
  return cpus;
}

struct Frequency {  // in MHz
  uint32_t nominal = 0, highest = 0, lowest = 0, current = 0;
};
std::vector<Frequency> frequencies() {
  struct PowerInformation {  // PROCESSOR_POWER_INFORMATION, which the SDK documents without declaring it
    ULONG number, max_mhz, current_mhz, mhz_limit, max_idle_state, current_idle_state;
  };
  std::vector<PowerInformation> info(processor_count());
  if (CallNtPowerInformation(ProcessorInformation, nullptr, 0, info.data(), ULONG(info.size() * sizeof info[0])) != 0) {
    info.assign(info.size(), {});
  }
  // The lowest: the minimum processor state of Windows' power plan, a percentage.
  static const uint32_t least = [] {
    DWORD percent = 5;
    GUID* plan = nullptr;
    static constexpr GUID kProcessor = {0x54533251, 0x82be, 0x4824, {0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00}};
    static constexpr GUID kMinimum = {0x893dee8e, 0x2bef, 0x41e0, {0x89, 0xc6, 0xb5, 0x5d, 0x09, 0x29, 0x96, 0x4c}};
    if (PowerGetActiveScheme(nullptr, &plan) == ERROR_SUCCESS) {
      PowerReadACValueIndex(nullptr, plan, &kProcessor, &kMinimum, &percent);
      LocalFree(plan);
    }
    return std::clamp<uint32_t>(percent, 1, 100);
  }();
  const uint32_t turbo = cpuid(0x16).b & 0xFFFF;  // Intel's
  std::vector<Frequency> out;
  for (const PowerInformation& p : info) {
    // Of the first group only on a machine with several: the others are alike.
    const uint32_t nominal = p.max_mhz ? p.max_mhz : info[0].max_mhz ? info[0].max_mhz : 1000;
    Frequency f{nominal, std::max(nominal, turbo), std::max<uint32_t>(nominal * least / 100, 1), p.current_mhz};
    f.current = std::clamp(f.current ? f.current : nominal, f.lowest, f.highest);
    out.push_back(f);
  }
  return out;
}

// --- /proc/cpuinfo -------------------------------------------------------------------------------

enum Word {
  kLeaf1Edx, kExt1Edx, kLeaf1Ecx, kExt1Ecx, kLeaf7Ebx, kLeafDEax, kLeaf71Eax, kExt8Ebx, kLeaf6Eax, kExtAEdx, kLeaf7Ecx,
  kExt7Ebx, kLeaf7Edx, kExt1fEax, kDerived, kDerivedToo, kVirtual, kWords
};
struct FlagWord {
  int order;  // the kernel's number for the word: the order of the line
  Word word;
  std::vector<std::pair<int, const char*>> names;
};

// arch/x86/include/asm/cpufeatures.h: the names an application reads, by the bits of CPUID they come from; then those
// the kernel derives and that can be told from here. Absent: what only the kernel's own settings or MSRs say (pti,
// ibrs, ssbd...).
const std::vector<FlagWord>& flag_words() {
  static const std::vector<FlagWord> words = [] {
    std::vector<FlagWord> all = {
    {0, kLeaf1Edx, {{0, "fpu"}, {1, "vme"}, {2, "de"}, {3, "pse"}, {4, "tsc"}, {5, "msr"}, {6, "pae"}, {7, "mce"},
        {8, "cx8"}, {9, "apic"}, {11, "sep"}, {12, "mtrr"}, {13, "pge"}, {14, "mca"}, {15, "cmov"}, {16, "pat"},
        {17, "pse36"}, {18, "pn"}, {19, "clflush"}, {21, "dts"}, {22, "acpi"}, {23, "mmx"}, {24, "fxsr"},
        {25, "sse"}, {26, "sse2"}, {27, "ss"}, {28, "ht"}, {29, "tm"}, {30, "ia64"}, {31, "pbe"}}},
    {1, kExt1Edx, {{11, "syscall"}, {20, "nx"}, {22, "mmxext"}, {25, "fxsr_opt"}, {26, "pdpe1gb"}, {27, "rdtscp"},
        {29, "lm"}, {30, "3dnowext"}, {31, "3dnow"}}},
    {4, kLeaf1Ecx, {{0, "pni"}, {1, "pclmulqdq"}, {2, "dtes64"}, {3, "monitor"}, {4, "ds_cpl"}, {5, "vmx"},
        {6, "smx"}, {7, "est"}, {8, "tm2"}, {9, "ssse3"}, {10, "cid"}, {11, "sdbg"}, {12, "fma"}, {13, "cx16"},
        {14, "xtpr"}, {15, "pdcm"}, {17, "pcid"}, {18, "dca"}, {19, "sse4_1"}, {20, "sse4_2"}, {21, "x2apic"},
        {22, "movbe"}, {23, "popcnt"}, {24, "tsc_deadline_timer"}, {25, "aes"}, {26, "xsave"}, {28, "avx"},
        {29, "f16c"}, {30, "rdrand"}, {31, "hypervisor"}}},
    {6, kExt1Ecx, {{0, "lahf_lm"}, {1, "cmp_legacy"}, {2, "svm"}, {3, "extapic"}, {4, "cr8_legacy"}, {5, "abm"},
        {6, "sse4a"}, {7, "misalignsse"}, {8, "3dnowprefetch"}, {9, "osvw"}, {10, "ibs"}, {11, "xop"},
        {12, "skinit"}, {13, "wdt"}, {15, "lwp"}, {16, "fma4"}, {17, "tce"}, {19, "nodeid_msr"}, {21, "tbm"},
        {22, "topoext"}, {23, "perfctr_core"}, {24, "perfctr_nb"}, {26, "bpext"}, {27, "ptsc"}, {28, "perfctr_llc"},
        {29, "mwaitx"}}},
    {9, kLeaf7Ebx, {{0, "fsgsbase"}, {1, "tsc_adjust"}, {2, "sgx"}, {3, "bmi1"}, {4, "hle"}, {5, "avx2"},
        {7, "smep"}, {8, "bmi2"}, {9, "erms"}, {10, "invpcid"}, {11, "rtm"}, {12, "cqm"}, {14, "mpx"}, {15, "rdt_a"},
        {16, "avx512f"}, {17, "avx512dq"}, {18, "rdseed"}, {19, "adx"}, {20, "smap"}, {21, "avx512ifma"},
        {23, "clflushopt"}, {24, "clwb"}, {25, "intel_pt"}, {26, "avx512pf"}, {27, "avx512er"}, {28, "avx512cd"},
        {29, "sha_ni"}, {30, "avx512bw"}, {31, "avx512vl"}}},
    {10, kLeafDEax, {{0, "xsaveopt"}, {1, "xsavec"}, {2, "xgetbv1"}, {3, "xsaves"}}},
    {12, kLeaf71Eax, {{4, "avx_vnni"}, {5, "avx512_bf16"}, {17, "fred"}, {26, "lam"}}},
    {13, kExt8Ebx, {{0, "clzero"}, {1, "irperf"}, {2, "xsaveerptr"}, {4, "rdpru"}, {9, "wbnoinvd"}, {23, "amd_ppin"},
        {25, "virt_ssbd"}, {27, "cppc"}, {31, "brs"}}},
    {14, kLeaf6Eax, {{0, "dtherm"}, {1, "ida"}, {2, "arat"}, {4, "pln"}, {6, "pts"}, {7, "hwp"}, {8, "hwp_notify"},
        {9, "hwp_act_window"}, {10, "hwp_epp"}, {11, "hwp_pkg_req"}, {19, "hfi"}}},
    {15, kExtAEdx, {{0, "npt"}, {1, "lbrv"}, {2, "svm_lock"}, {3, "nrip_save"}, {4, "tsc_scale"}, {5, "vmcb_clean"},
        {6, "flushbyasid"}, {7, "decodeassists"}, {10, "pausefilter"}, {12, "pfthreshold"}, {13, "avic"},
        {15, "v_vmsave_vmload"}, {16, "vgif"}, {18, "x2avic"}, {20, "v_spec_ctrl"}, {25, "vnmi"}}},
    {16, kLeaf7Ecx, {{1, "avx512vbmi"}, {2, "umip"}, {3, "pku"}, {4, "ospke"}, {5, "waitpkg"}, {6, "avx512_vbmi2"},
        {8, "gfni"}, {9, "vaes"}, {10, "vpclmulqdq"}, {11, "avx512_vnni"}, {12, "avx512_bitalg"}, {13, "tme"},
        {14, "avx512_vpopcntdq"}, {16, "la57"}, {22, "rdpid"}, {24, "bus_lock_detect"}, {25, "cldemote"},
        {27, "movdiri"}, {28, "movdir64b"}, {29, "enqcmd"}, {30, "sgx_lc"}}},
    {17, kExt7Ebx, {{0, "overflow_recov"}, {1, "succor"}, {3, "smca"}}},
    {18, kLeaf7Edx, {{2, "avx512_4vnniw"}, {3, "avx512_4fmaps"}, {4, "fsrm"}, {8, "avx512_vp2intersect"},
        {10, "md_clear"}, {14, "serialize"}, {16, "tsxldtrk"}, {18, "pconfig"}, {19, "arch_lbr"}, {20, "ibt"},
        {22, "amx_bf16"}, {23, "avx512_fp16"}, {24, "amx_tile"}, {25, "amx_int8"}, {28, "flush_l1d"},
        {29, "arch_capabilities"}}},
    {19, kExt1fEax, {{0, "sme"}, {1, "sev"}, {3, "sev_es"}, {4, "sev_snp"}, {14, "debug_swap"}, {28, "svsm"}}},
    {3, kDerived, {{8, "constant_tsc"}, {16, "rep_good"}, {20, "nopl"}, {22, "xtopology"}, {24, "nonstop_tsc"},
        {25, "cpuid"}, {28, "aperfmperf"}}},
    {7, kDerivedToo, {{2, "cpb"}, {8, "hw_pstate"}}},
    {8, kVirtual, {{15, "vmmcall"}}}};
    std::sort(all.begin(), all.end(), [](const FlagWord& a, const FlagWord& b) { return a.order < b.order; });
    return all;
  }();
  return words;
}

// The state the system saves for a thread (XCR0): without it, the kernel takes the instructions' flags away.
uint64_t saved_state() {
  if (!(cpuid(1).c >> 27 & 1)) return 0;  // OSXSAVE
  uint32_t low = 0, high = 0;
  __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
  return uint64_t(high) << 32 | low;
}

std::string flags_line(bool amd) {
  const Registers ext7 = cpuid(0x80000007);
  std::array<uint32_t, kWords> w{};
  w[kLeaf1Edx] = cpuid(1).d;
  w[kLeaf1Ecx] = cpuid(1).c;
  w[kExt1Edx] = cpuid(0x80000001).d;
  w[kExt1Ecx] = cpuid(0x80000001).c;
  w[kLeaf7Ebx] = cpuid(7).b;
  w[kLeaf7Ecx] = cpuid(7).c;
  w[kLeaf7Edx] = cpuid(7).d;
  if (cpuid(7).a >= 1) w[kLeaf71Eax] = cpuid(7, 1).a;
  w[kLeafDEax] = cpuid(0xD, 1).a;
  w[kLeaf6Eax] = cpuid(6).a;
  w[kExt7Ebx] = ext7.b;
  w[kExt8Ebx] = cpuid(0x80000008).b;
  w[kExtAEdx] = cpuid(0x8000000A).d;
  w[kExt1fEax] = cpuid(0x8000001F).a;
  const uint32_t invariant = ext7.d >> 8 & 1;
  w[kDerived] = invariant << 8 | 1u << 16 | 1u << 20 | (cpuid(0xB).b ? 1u << 22 : 0) | invariant << 24 | 1u << 25 |
                (cpuid(6).c & 1) << 28;
  if (amd) {
    w[kDerivedToo] = (ext7.d >> 9 & 1) << 2 | (ext7.d >> 7 & 1) << 8;
    w[kVirtual] = 1u << 15;
  } else {
    w[kExt1Edx] &= ~(1u << 25 | 1u << 22 | 3u << 30);  // AMD's alone
  }
  const uint64_t state = saved_state();
  const bool ymm = (state & 6) == 6, zmm = (state & 0xE6) == 0xE6, tiles = (state >> 17 & 3) == 3;
  std::string line = "flags\t\t:";
  for (const FlagWord& word : flag_words()) {
    for (const auto& [bit, text] : word.names) {
      if (!(w[word.word] >> bit & 1)) continue;
      const std::string_view name = text;
      static const std::set<std::string_view> kWide = {"fma", "f16c", "fma4", "xop", "vaes", "vpclmulqdq"};
      if (name.starts_with("avx512") ? !zmm : (name.starts_with("avx") || kWide.count(name)) && !ymm) continue;
      if (name.starts_with("amx") && !tiles) continue;
      if ((name.starts_with("xsave") || name == "xgetbv1") && !state) continue;
      line += " " + std::string(name);
    }
  }
  return line + "\n";
}

// The microcode's revision, from what Windows' kernel noted of it: in the upper half for most.
uint32_t microcode() {
  uint8_t value[8] = {};
  DWORD size = sizeof value;
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"Update Revision", RRF_RT_REG_BINARY,
                   nullptr, value, &size) != ERROR_SUCCESS) {
    return 0;
  }
  uint32_t low, high;
  std::memcpy(&low, value, 4);
  std::memcpy(&high, value + 4, 4);
  return high ? high : low;
}

template <class... A>
std::string format(const char* pattern, A... values) {
  char text[256];
  std::snprintf(text, sizeof text, pattern, values...);
  return text;
}

// The part of an x86 processor's description that is the same for all.
struct X86 {
  std::string head, tail;
  uint32_t cache_kb = 0;
};
const X86& x86() {
  static const X86 description = [] {
    X86 out;
    const Registers zero = cpuid(0), one = cpuid(1);
    char vendor[13] = {};
    std::memcpy(vendor, &zero.b, 4);
    std::memcpy(vendor + 4, &zero.d, 4);
    std::memcpy(vendor + 8, &zero.c, 4);
    const bool amd = std::string_view(vendor) == "AuthenticAMD" || std::string_view(vendor) == "HygonGenuine";
    uint32_t family = one.a >> 8 & 15, model = one.a >> 4 & 15;  // x86_family, x86_model
    if (family == 15) family += one.a >> 20 & 255;
    if (family >= 6) model += (one.a >> 16 & 15) << 4;
    char brand[49] = {};
    for (uint32_t i = 0; i < 3; ++i) {
      const Registers part = cpuid(0x80000002 + i);
      std::memcpy(brand + 16 * i, &part, 16);
    }
    std::string name = brand;
    name.erase(0, name.find_first_not_of(' '));
    name.erase(name.find_last_not_of(' ') + 1);
    out.head = format("vendor_id\t: %s\ncpu family\t: %u\nmodel\t\t: %u\n", vendor, family, model) + "model name\t: " +
               (name.empty() ? "unknown" : name) + format("\nstepping\t: %u\n", one.a & 15);
    if (const uint32_t revision = microcode()) out.head += format("microcode\t: 0x%x\n", revision);
    const Registers ext6 = cpuid(0x80000006);
    if (amd) {
      out.cache_kb = ext6.c >> 16;  // the second level
    } else {
      for (uint32_t i = 0; i < 8; ++i) {  // Intel: the last one
        const Registers level = cpuid(4, i);
        if (!(level.a & 31)) break;
        out.cache_kb = uint32_t(uint64_t((level.b >> 22) + 1) * ((level.b >> 12 & 1023) + 1) * ((level.b & 4095) + 1) * (level.c + 1) / 1024);
      }
    }
    const uint32_t line = one.d >> 19 & 1 ? (one.b >> 8 & 255) * 8 : 64;
    const Registers sizes = cpuid(0x80000008);
    const uint32_t mhz = frequencies()[0].nominal;
    out.tail = format("fpu\t\t: yes\nfpu_exception\t: yes\ncpuid level\t: %u\nwp\t\t: yes\n", zero.a) + flags_line(amd) +
               format("bugs\t\t:\nbogomips\t: %u.00\n", mhz * 2);
    const uint32_t tlb = (ext6.b >> 16 & 0xFFF) + (ext6.b & 0xFFF);
    if (amd && tlb) out.tail += format("TLB size\t: %u 4K pages\n", tlb);
    out.tail += format("clflush size\t: %u\ncache_alignment\t: %u\naddress sizes\t: %u bits physical, %u bits virtual\n", line, line,
                       sizes.a & 255, sizes.a >> 8 & 255);
    out.tail += "power management:";
    static constexpr const char* kPower[] = {"ts",          "fid",      "vid", "ttp", "tm",          "stc",
                                             "100mhzsteps", "hwpstate", "",    "cpb", "eff_freq_ro", "proc_feedback", "acc_power"};
    for (uint32_t i = 0, power = cpuid(0x80000007).d; i < 32; ++i) {
      if (!(power >> i & 1)) continue;
      if (i >= std::size(kPower)) out.tail += format(" [%u]", i);
      else if (*kPower[i]) out.tail += format(" %s", kPower[i]);
    }
    out.tail += "\n\n";
    return out;
  }();
  return description;
}

// The AArch64 processor of the translator: no maker's (implementer 0 is left to software), its counter at 600 MHz.
std::string aarch64_cpuinfo() {
  static constexpr const char* kNames[] = {"fp", "asimd", "evtstrm", "aes", "pmull", "sha1", "sha2", "crc32"};
  static_assert(kAarch64Hwcap < (1u << std::size(kNames)));
  std::string features;
  for (size_t i = 0; i < std::size(kNames); ++i) {
    if (kAarch64Hwcap >> i & 1) features += std::string(" ") + kNames[i];
  }
  std::string s;
  for (uint32_t i = 0; i < processor_count(); ++i) {
    s += "processor\t: " + std::to_string(i) + "\nBogoMIPS\t: 1200.00\nFeatures\t:" + features +
         "\nCPU implementer\t: 0x00\nCPU architecture: 8\nCPU variant\t: 0x0\nCPU part\t: 0x000\nCPU revision\t: 0\n\n";
  }
  return s;
}

// --- /sys ----------------------------------------------------------------------------------------

constexpr const char* kCpu = "/devices/system/cpu";

class SysMount final : public Mount {
 public:
  std::optional<VStat> lstat(const std::string& rel) override {
    const Node n = node(rel);
    if (n.kind == Kind::kNone) return std::nullopt;
    if (n.kind == Kind::kClosed) throw VfsError{kEACCES, rel};
    VStat v;
    v.ino = std::hash<std::string>{}(rel) | 1;
    v.type = n.kind == Kind::kFile ? NodeType::kFile : n.kind == Kind::kLink ? NodeType::kSymlink : NodeType::kDirectory;
    v.mode = n.kind == Kind::kFile ? kRegularBit | 0444 : n.kind == Kind::kLink ? kLinkBit | 0777 : kDirectoryBit | 0755;
    v.size = n.kind == Kind::kFile ? 4096 : 0;  // sysfs: a page, whatever there is to read
    if (v.type == NodeType::kDirectory) v.nlink = 2;
    return v;
  }
  std::string readlink(const std::string& rel) override {
    if (!lstat(rel)) throw VfsError{kENOENT, rel};
    const Node n = node(rel);
    if (n.kind != Kind::kLink) throw VfsError{kEINVAL, rel};
    return n.text;
  }
  std::vector<std::string> list(const std::string& rel) override {
    if (!lstat(rel)) throw VfsError{kENOENT, rel};
    const Node n = node(rel);
    if (n.kind == Kind::kPassage) throw VfsError{kEACCES, rel};
    if (n.kind != Kind::kDirectory) throw VfsError{kENOTDIR, rel};
    return n.names;
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t) override {
    const std::optional<VStat> st = lstat(rel);
    if (!st) throw VfsError{(flags & kO_CREAT) ? kEACCES : kENOENT, rel};
    const Node n = node(rel);
    const bool directory = st->type == NodeType::kDirectory;
    if ((flags & kO_ACCMODE) != kO_RDONLY) throw VfsError{directory ? kEISDIR : kEACCES, rel};
    if ((flags & kO_DIRECTORY) && !directory) throw VfsError{kENOTDIR, rel};
    if (n.kind == Kind::kPassage) throw VfsError{kEACCES, rel};
    return std::make_unique<TextFile>(*st, n.text);
  }
  void require_readable(const std::string& rel) override {
    if (node(rel).kind == Kind::kPassage) throw VfsError{kEACCES, rel};
  }

 private:
  // SELinux (android-17.0.0_r1, untrusted_app): of sysfs an application may only go through the directories and read
  // the links (kPassage), but for the processors', whose type it reads. kClosed: refused, stat included.
  enum class Kind { kNone, kClosed, kPassage, kDirectory, kFile, kLink };
  struct Node {
    Kind kind = Kind::kNone;
    std::string text = {};  // a file's, a link's target
    std::vector<std::string> names = {};
  };

  static Node file(const std::string& text) { return {Kind::kFile, text + "\n"}; }
  static Node node(const std::string& rel) {
    static const std::set<std::string> kPassages = {"/",       "/block", "/bus",    "/class", "/dev",     "/devices", "/devices/system",
                                                    "/devices/virtual", "/firmware", "/fs", "/kernel", "/module", "/power"};
    static const std::set<std::string> kRefused = {"/class/net", "/class/thermal", "/class/power_supply", "/devices/virtual/net",
                                                   "/devices/virtual/thermal", "/power/state", "/power/wake_lock"};
    if (kPassages.count(rel)) return {Kind::kPassage};
    for (const std::string& closed : kRefused) {
      if (rel == closed || rel.starts_with(closed + "/")) return {Kind::kClosed};
    }
    const std::string root = kCpu;
    if (rel == root) {
      Node n{Kind::kDirectory, {}, {"cpufreq", "isolated", "kernel_max", "offline", "online", "possible", "present"}};
      for (uint32_t i = 0; i < processor_count(); ++i) n.names.push_back("cpu" + std::to_string(i));
      return n;
    }
    if (!rel.starts_with(root + "/")) return {};
    std::string name = rel.substr(root.size() + 1), rest;
    if (const size_t slash = name.find('/'); slash != name.npos) rest = name.substr(slash + 1), name.resize(slash);
    const uint32_t count = processor_count();
    if (name == "cpufreq") {
      if (rest.empty()) {
        Node n{Kind::kDirectory};
        for (uint32_t i = 0; i < count; ++i) n.names.push_back("policy" + std::to_string(i));
        return n;
      }
      std::string policy = rest, leaf;
      if (const size_t slash = rest.find('/'); slash != rest.npos) leaf = rest.substr(slash + 1), policy.resize(slash);
      const std::optional<uint32_t> cpu = numbered(policy, "policy");
      return cpu ? frequency(*cpu, leaf) : Node{};
    }
    if (const std::optional<uint32_t> cpu = numbered(name, "cpu")) return processor(*cpu, rest);
    if (!rest.empty()) return {};
    std::vector<uint32_t> all(count);
    for (uint32_t i = 0; i < count; ++i) all[i] = i;
    if (name == "possible" || name == "present" || name == "online") return file(processor_list(all));
    if (name == "offline" || name == "isolated") return file("");
    if (name == "kernel_max") return file(std::to_string(std::max<uint32_t>(count, 32) - 1));  // NR_CPUS - 1, 32 in Android's kernels
    return {};
  }
  // "cpu12" after its prefix, as written by the kernel, when there is such a processor.
  static std::optional<uint32_t> numbered(const std::string& name, const std::string& prefix) {
    if (!name.starts_with(prefix) || name.size() == prefix.size() || name.size() > prefix.size() + 5) return std::nullopt;
    uint32_t n = 0;
    for (char c : name.substr(prefix.size())) {
      if (c < '0' || c > '9') return std::nullopt;
      n = n * 10 + uint32_t(c - '0');
    }
    if (n >= processor_count() || name != prefix + std::to_string(n)) return std::nullopt;
    return n;
  }
  static Node processor(uint32_t cpu, const std::string& leaf) {
    const bool aarch64 = process_view().aarch64;
    if (leaf.empty()) {
      Node n{Kind::kDirectory, {}, {"cpufreq", "topology"}};
      if (aarch64) n.names.push_back("cpu_capacity");  // drivers/base/arch_topology.c, which x86 does not have
      return n;
    }
    if (leaf == "cpu_capacity" && aarch64) return file("1024");
    if (leaf == "cpufreq") return {Kind::kLink, "../cpufreq/policy" + std::to_string(cpu)};
    if (leaf != "topology" && !leaf.starts_with("topology/")) return {};
    const Processor& p = processors()[cpu];
    std::vector<std::pair<const char*, std::string>> files = {{"physical_package_id", std::to_string(p.package)},
                                                              {"core_id", std::to_string(p.core)}};
    auto set = [&](const char* mask, const char* list, const std::vector<uint32_t>& cpus) {
      files.emplace_back(mask, processor_mask(cpus, processor_count()));
      files.emplace_back(list, processor_list(cpus));
    };
    set("thread_siblings", "thread_siblings_list", p.threads);
    set("core_cpus", "core_cpus_list", p.threads);
    set("core_siblings", "core_siblings_list", p.in_package);
    set("package_cpus", "package_cpus_list", p.in_package);
    if (leaf == "topology") {
      Node n{Kind::kDirectory};
      for (const auto& f : files) n.names.push_back(f.first);
      return n;
    }
    for (const auto& [name, text] : files) {
      if (leaf.substr(9) == name) return file(text);
    }
    return {};
  }
  static Node frequency(uint32_t cpu, const std::string& leaf) {
    static const std::vector<std::string> kNames = {"affected_cpus",    "cpuinfo_max_freq", "cpuinfo_min_freq", "related_cpus",
                                                    "scaling_cur_freq", "scaling_max_freq", "scaling_min_freq"};
    if (leaf.empty()) return {Kind::kDirectory, {}, kNames};
    if (std::find(kNames.begin(), kNames.end(), leaf) == kNames.end()) return {};
    if (leaf.ends_with("_cpus")) return file(std::to_string(cpu));
    const Frequency f = frequencies()[cpu];
    return file(std::to_string(uint64_t(leaf.ends_with("max_freq") ? f.highest : leaf.ends_with("min_freq") ? f.lowest : f.current) * 1000));
  }
};

}  // namespace

ProcessView& process_view() {
  static auto* view = new ProcessView();
  return *view;
}

uint32_t processor_count() {
  static const uint32_t count = std::max<uint32_t>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS), 1);
  return count;
}

std::string processor_list(const std::vector<uint32_t>& cpus) {
  std::string s;
  for (size_t i = 0; i < cpus.size();) {
    size_t last = i;
    while (last + 1 < cpus.size() && cpus[last + 1] == cpus[last] + 1) ++last;
    s += (s.empty() ? "" : ",") + std::to_string(cpus[i]);
    if (last > i) s += "-" + std::to_string(cpus[last]);
    i = last + 1;
  }
  return s;
}

std::string processor_mask(const std::vector<uint32_t>& cpus, uint32_t count) {
  std::vector<uint32_t> words((std::max<uint32_t>(count, 1) + 31) / 32);
  for (uint32_t n : cpus) {
    if (n / 32 < words.size()) words[n / 32] |= 1u << (n % 32);
  }
  std::string s;
  for (size_t i = words.size(); i-- > 0;) {
    const uint32_t bits = i + 1 == words.size() && count % 32 ? count % 32 : 32;
    s += format("%0*x", int(bits + 3) / 4, words[i]) + (i ? "," : "");
  }
  return s;
}

std::string cpuinfo_text(bool aarch64) {
  if (aarch64) return aarch64_cpuinfo();
  const X86& same = x86();
  const std::vector<Processor>& cpus = processors();
  const std::vector<Frequency> mhz = frequencies();
  std::string s;
  for (uint32_t i = 0; i < cpus.size(); ++i) {
    const Processor& p = cpus[i];
    s += format("processor\t: %u\n", i) + same.head + format("cpu MHz\t\t: %u.000\n", mhz[i].current);
    if (same.cache_kb) s += format("cache size\t: %u KB\n", same.cache_kb);
    s += format("physical id\t: %u\nsiblings\t: %u\ncore id\t\t: %u\ncpu cores\t: %u\napicid\t\t: %u\ninitial apicid\t: %u\n", p.package,
                uint32_t(p.in_package.size()), p.core, p.cores_in_package, p.apic, p.apic) + same.tail;
  }
  return s;
}

std::unique_ptr<Mount> sys_mount() { return std::make_unique<SysMount>(); }

}  // namespace aa::vfs
