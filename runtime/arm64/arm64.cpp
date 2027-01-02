// See arm64.h.
#include "arm64/arm64.h"

#include "common/log.h"
#include "elf/elf_loader.h"
#include "elf/elf_tls.h"
#include "vfs/memory_map.h"
#include "vfs/process_view.h"
#include "arm64/guest_abi.h"
#include "arm64/signal_frame.h"
#include "bionic/bionic.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <unordered_map>
#include <vector>

#include <dynarmic/interface/A64/a64.h>
#include <dynarmic/interface/A64/config.h>
#include <dynarmic/interface/exclusive_monitor.h>
#include <dynarmic/interface/halt_reason.h>

extern "C" __attribute__((sysv_abi)) void aa_arm64_host_call(void* call);
extern "C" __attribute__((sysv_abi)) void aa_arm64_host_leave(void* call);
// signals.cpp, for setjmp.S: the thread's signal mask in word 9, put back when word 8 is not 0.
extern "C" __attribute__((sysv_abi)) void aa_arm64_deliver_signals();
extern "C" __attribute__((sysv_abi)) void aa_bionic_save_mask(uint64_t* env);
extern "C" __attribute__((sysv_abi)) void aa_bionic_restore_mask(const uint64_t* env);
extern "C" void aa_arm64_guest_entry();

// memory.S: one access to the guest's memory. `fault` 0: done; `value` is then 1 for an exchange that was written,
// else the address the processor refused.
struct Access {
  uint64_t fault, value;
};
extern "C" {
void aa_arm64_memory();
void aa_arm64_memory_end();
void aa_arm64_exchange16();
void aa_arm64_memory_fault();
void aa_arm64_exchange16_fault();
}

namespace aa::arm64 {

namespace {

// A system call of the guest: SVC #0, the number in X8 (guest_syscall).
constexpr uint32_t kSyscallSvc = 0;
// The return address of a call from the host: SVC #0xFFFF, which stops the translator.
constexpr uint32_t kReturnSvc = 0xFFFF;
constexpr uint32_t kSvcReturn = 0xD4000001u | (kReturnSvc << 5);  // SVC #imm16: 0xD4000001 | imm16 << 5
// An import: SVC #1, then the entry's index in the word after the RET that follows.
constexpr uint32_t kImportSvc = 1;
// R_AARCH64_TLSDESC's resolver: SVC #2 then RET.
constexpr uint32_t kTlsDescriptorSvc = 2;
constexpr uint32_t kRet = 0xD65F03C0u;
constexpr size_t kStackSize = 8u << 20;   // 8 MiB, a thread's default
constexpr size_t kStackGuard = 64u << 10;  // of it, at the bottom: no access, an overflow is a fault
// Room kept above the guest's first frame: an import copies a few words beyond the guest's SP as
// its possible stack arguments.
constexpr size_t kStackTopRoom = 256;
// Stack words passed to a host function beyond X6 and X7 (its arguments past the eighth integer
// one); the signature of an import is not known, a callee reads only what it takes. The printf and
// scanf families, which may take any number, go through their va_list functions (kVariadic).
constexpr size_t kExtraStackWords = 8;

// --- Imports --------------------------------------------------------------------------------------

// How an import takes a va_list (AAPCS64's then, System V's for the host): the indexes of the
// format and of the va_list among its arguments.
// kJni: a JNI function whose va_list holds the arguments of the method named by its jmethodID
// argument (format_arg).
enum class VaKind : uint8_t { kNone, kPrintf, kWidePrintf, kScanf, kWideScanf, kJni };
// indirect_result: the function returns a structure in memory (guest_indirect_result), at the
// address AAPCS64 passes in X8 and System V as a hidden first argument.
// by_value: an argument that is a structure on the stack for System V (guest_by_value).
// variadic: the guest calls the "..." function, `host` is the one that takes a va_list instead.
// function: the host's function under the symbol's name (`host`, unless variadic).
struct Import {
  uintptr_t host = 0, function = 0;
  VaKind va = VaKind::kNone;
  uint8_t format_arg = 0, va_arg = 0;
  bool variadic = false;
  bool indirect_result = false;
  ByValue by_value;
  std::string name;
};

// Host functions reached through pointers (not imports by name) that take a va_list: the JNI
// functions Call*MethodV and NewObjectV, and their variadic forms Call*Method and NewObject.
struct VaFunctions {
  std::mutex lock;
  std::unordered_map<uintptr_t, Import> by_address;
  const char* (*jni_signature)(uint64_t method) = nullptr;
};
VaFunctions& va_functions() {
  static auto* v = new VaFunctions();
  return *v;
}
Import host_function(uintptr_t address) {
  VaFunctions& v = va_functions();
  std::lock_guard<std::mutex> guard(v.lock);
  auto it = v.by_address.find(address);
  if (it != v.by_address.end()) return it->second;
  Import im;
  im.host = address;
  return im;
}

struct VaFunction {
  std::string_view name;
  VaKind kind;
  uint8_t format_arg, va_arg;
};
// The va_list functions of bionic and liblog that the shims export.
constexpr VaFunction kVaFunctions[] = {
    {"vprintf", VaKind::kPrintf, 0, 1},          {"vfprintf", VaKind::kPrintf, 1, 2},
    {"vsprintf", VaKind::kPrintf, 1, 2},         {"vsnprintf", VaKind::kPrintf, 2, 3},
    {"vasprintf", VaKind::kPrintf, 1, 2},        {"vdprintf", VaKind::kPrintf, 1, 2},
    {"__vsnprintf_chk", VaKind::kPrintf, 4, 5},  {"__vsprintf_chk", VaKind::kPrintf, 3, 4},
    {"__android_log_vprint", VaKind::kPrintf, 2, 3}, {"vsyslog", VaKind::kPrintf, 1, 2},
    {"vswprintf", VaKind::kWidePrintf, 2, 3},    {"vsscanf", VaKind::kScanf, 1, 2},
    {"vfscanf", VaKind::kScanf, 1, 2},           {"vscanf", VaKind::kScanf, 0, 1},
    {"gzvprintf", VaKind::kPrintf, 1, 2},        {"vfwprintf", VaKind::kWidePrintf, 1, 2},
    {"vwprintf", VaKind::kWidePrintf, 0, 1},     {"vswscanf", VaKind::kWideScanf, 1, 2},
    {"vfwscanf", VaKind::kWideScanf, 1, 2},      {"vwscanf", VaKind::kWideScanf, 0, 1},
    {"vwarn", VaKind::kPrintf, 0, 1},            {"vwarnx", VaKind::kPrintf, 0, 1},
    {"verr", VaKind::kPrintf, 1, 2},             {"verrx", VaKind::kPrintf, 1, 2},
    {"error$va", VaKind::kPrintf, 2, 3},         {"error_at_line$va", VaKind::kPrintf, 4, 5},
};
// The variadic functions and those that take a va_list in their place: the arguments past the
// registers are found by the format, whatever their number, and in System V's order (which differs
// once doubles are on the stack before the seventh integer; a long double is always there).
constexpr std::pair<std::string_view, std::string_view> kVariadic[] = {
    {"printf", "vprintf"},
    {"fprintf", "vfprintf"},
    {"sprintf", "vsprintf"},
    {"snprintf", "vsnprintf"},
    {"asprintf", "vasprintf"},
    {"dprintf", "vdprintf"},
    {"__snprintf_chk", "__vsnprintf_chk"},
    {"__sprintf_chk", "__vsprintf_chk"},
    {"__android_log_print", "__android_log_vprint"},
    {"syslog", "vsyslog"},
    {"swprintf", "vswprintf"},
    {"sscanf", "vsscanf"},
    {"fscanf", "vfscanf"},
    {"scanf", "vscanf"},
    {"gzprintf", "gzvprintf"},
    {"fwprintf", "vfwprintf"},
    {"wprintf", "vwprintf"},
    {"swscanf", "vswscanf"},
    {"fwscanf", "vfwscanf"},
    {"wscanf", "vwscanf"},
    {"warn", "vwarn"},
    {"warnx", "vwarnx"},
    {"err", "verr"},
    {"errx", "verrx"},
    {"error", "error$va"},
    {"error_at_line", "error_at_line$va"},
};

constexpr size_t kTrampolineChunk = 64 * 1024, kTrampolineSize = 16;
struct Imports {
  std::mutex lock;
  std::vector<Import> entries;
  std::unordered_map<uintptr_t, uintptr_t> trampolines;  // host function -> trampoline
  std::vector<uint8_t*> chunks;                          // of kTrampolineChunk bytes; the last one is filled
  size_t used = kTrampolineChunk;                        // of the last chunk
};
Imports& imports() {
  static Imports* i = new Imports();  // used by threads until the process ends
  return *i;
}

// AArch64 code: the libraries', what the application generates (mmap and mprotect with PROT_EXEC, mman.cpp), the
// trampolines and own_code. Its pages are not executable for Windows: the host calling it faults, and the fault
// becomes a call of the translator. Elsewhere there is nothing the translator may run, as without PROT_EXEC.
struct CodeRanges {
  std::mutex lock;
  std::map<uintptr_t, uintptr_t> ranges;  // begin, end; apart from each other
  std::atomic<uint64_t> version{1};
};
CodeRanges& code_ranges() {
  static CodeRanges* r = new CodeRanges();
  return *r;
}
// The range that holds `address`, else an empty one.
std::pair<uintptr_t, uintptr_t> guest_code_at(uintptr_t address) {
  CodeRanges& c = code_ranges();
  std::lock_guard<std::mutex> guard(c.lock);
  auto it = c.ranges.upper_bound(address);
  if (it == c.ranges.begin() || (--it)->second <= address) return {0, 0};
  return *it;
}
bool guest_code(uintptr_t address) { return guest_code_at(address).second != 0; }
void set_guest_code(uintptr_t begin, uintptr_t end, bool code) {
  CodeRanges& c = code_ranges();
  std::lock_guard<std::mutex> guard(c.lock);
  auto it = c.ranges.upper_bound(begin);
  if (it != c.ranges.begin()) {
    const auto before = std::prev(it);
    if (code && before->second >= end) return;  // all of it already
    if (before->second > begin || (code && before->second == begin)) it = before;
  }
  uintptr_t from = begin, to = end;
  bool changed = code;
  while (it != c.ranges.end() && (it->first < end || (code && it->first == end))) {
    const auto [first, last] = *it;
    it = c.ranges.erase(it);
    changed = true;
    if (code) {
      from = std::min(from, first), to = std::max(to, last);
      continue;
    }
    if (first < begin) c.ranges.emplace(first, begin);
    if (last > end) it = c.ranges.emplace(end, last).first, ++it;
  }
  if (code) c.ranges.emplace(from, to);
  if (changed) ++c.version;
}

// Whether `address` is code of the host (or of an x86_64 library): an executable page.
bool host_code(uintptr_t address) {
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
  return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// The address AArch64 code uses for the host's symbol `name` at `host` (0: the host has none): a
// trampoline for a function, the object itself for data. A function whose arm64 ABI differs from
// the shim's x86_64 one binds to its stand-in (guest_abi.h), also when the host has no such symbol.
uintptr_t import_symbol(uintptr_t host, std::string_view name) {
  if (uintptr_t stand_in = guest_override(name)) host = stand_in;
  if (!host || !host_code(host)) return host;
  std::string_view va_name = name;
  uintptr_t called = host;
  for (const auto& [variadic, va] : kVariadic) {
    // Only the shims' own functions, not one of the same name in a library of the application.
    if (name != variadic || reinterpret_cast<uintptr_t>(bionic::lookup(name)) != host) continue;
    if (const auto fn = reinterpret_cast<uintptr_t>(bionic::lookup(va))) called = fn, va_name = va;
  }
  Imports& im = imports();
  std::lock_guard<std::mutex> guard(im.lock);
  if (auto it = im.trampolines.find(host); it != im.trampolines.end()) return it->second;
  Import entry;
  entry.host = called;
  entry.function = host;
  entry.variadic = called != host;
  entry.name = std::string(name);
  entry.indirect_result = guest_indirect_result(name);
  entry.by_value = guest_by_value(name);
  for (const VaFunction& f : kVaFunctions) {
    if (f.name == va_name) {
      entry.va = f.kind;
      entry.format_arg = f.format_arg;
      entry.va_arg = f.va_arg;
    }
  }
  if (im.used == kTrampolineChunk) {
    void* chunk = VirtualAlloc(nullptr, kTrampolineChunk, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!chunk) throw std::runtime_error("arm64 : mémoire des trampolines impossible");
    set_guest_code(reinterpret_cast<uintptr_t>(chunk), reinterpret_cast<uintptr_t>(chunk) + kTrampolineChunk, true);
    im.chunks.push_back(static_cast<uint8_t*>(chunk));
    im.used = 0;
  }
  uint8_t* t = im.chunks.back() + im.used;
  im.used += kTrampolineSize;
  const uint32_t svc = 0xD4000001u | (kImportSvc << 5);
  const uint64_t index = im.entries.size();
  std::memcpy(t, &svc, 4);
  std::memcpy(t + 4, &kRet, 4);
  std::memcpy(t + 8, &index, 8);
  im.entries.push_back(std::move(entry));
  uintptr_t at = reinterpret_cast<uintptr_t>(t);
  im.trampolines.emplace(host, at);
  return at;
}

Import import_at(uint64_t index) {
  Imports& im = imports();
  std::lock_guard<std::mutex> guard(im.lock);
  if (index >= im.entries.size()) throw std::runtime_error("arm64 : import inconnu");
  return im.entries[index];
}

// The host's function behind the trampoline at `address`, 0 if there is none: AArch64 code gives
// the trampoline's address where the C library calls a function back (qsort(..., strcmp)).
uintptr_t function_at(uintptr_t address) {
  Imports& im = imports();
  std::lock_guard<std::mutex> guard(im.lock);
  for (const uint8_t* chunk : im.chunks) {
    const uintptr_t at = address - reinterpret_cast<uintptr_t>(chunk);
    if (at >= (chunk == im.chunks.back() ? im.used : kTrampolineChunk)) continue;  // or before it: a huge number
    if (at % kTrampolineSize != 0) return 0;
    uint64_t index;
    std::memcpy(&index, chunk + at + 8, sizeof index);
    return im.entries[index].function;
  }
  return 0;
}

// --- va_list ------------------------------------------------------------------------------------

// AAPCS64's va_list (Procedure Call Standard for the Arm 64-bit Architecture, "Definition of
// va_list"): the general and vector register save areas, then the stack.
struct A64VaList {
  uint64_t stack, gr_top, vr_top;
  int32_t gr_offs, vr_offs;
};
// System V's: everything is read from overflow_arg_area once gp_offset is 48 and fp_offset 176.
struct SysvVaList {
  uint32_t gp_offset, fp_offset;
  uint64_t overflow_arg_area, reg_save_area;
};

class VaConverter {
 public:
  explicit VaConverter(uint64_t list) { std::memcpy(&a_, reinterpret_cast<const void*>(uintptr_t(list)), sizeof a_); }
  explicit VaConverter(const A64VaList& list) : a_(list) {}

  // The next argument, read where AAPCS64 put it, appended to the System V slots.
  void integer() { slots_.push_back(read_integer()); }
  void floating() { slots_.push_back(read_floating()); }

  // The arguments a printf format takes (the shims' own reading of it), in their order, that of
  // their numbers with positions (%1$d): the order the shims read them in as well.
  void printf_arguments(const std::vector<bionic::FormatArgument>& arguments) {
    for (const bionic::FormatArgument argument : arguments) {
      switch (argument) {
        case bionic::FormatArgument::kInteger: integer(); break;
        case bionic::FormatArgument::kDouble: floating(); break;
        case bionic::FormatArgument::kQuad: {
          if (slots_.size() % 2) slots_.push_back(0);  // the overflow area keeps it 16-byte aligned
          const std::array<uint64_t, 2> v = read_quad();
          slots_.insert(slots_.end(), v.begin(), v.end());
          break;
        }
      }
    }
  }
  // The parameters of a JNI method signature, "(...)R": doubles and floats (promoted to double, as
  // varargs) from the vector registers, everything else (int, long, references) 8-byte slots.
  void jni_signature(const char* s) {
    if (!s || *s != '(') return;
    for (++s; *s && *s != ')'; ++s) {
      if (*s == 'D' || *s == 'F') {
        floating();
        continue;
      }
      integer();
      while (*s == '[') ++s;
      if (*s == 'L') {
        while (*s && *s != ';') ++s;
      }
    }
  }
  // scanf: one pointer per conversion not suppressed by `*`.
  template <typename Char>
  void scanf_format(const Char* f) {
    while (*f) {
      if (*f++ != '%') continue;
      if (*f == '%') {
        ++f;
        continue;
      }
      bool suppressed = *f == '*';
      while (*f && !((*f >= 'a' && *f <= 'z' && *f != 'h' && *f != 'l' && *f != 'j' && *f != 'z' && *f != 't' &&
                      *f != 'q' && *f != 'w' && !(*f == 'm' && sizeof(Char) == 1)) || (*f >= 'A' && *f <= 'Z' && *f != 'L') || *f == '[')) {
        ++f;
      }
      if (!*f) break;
      if (*f == '[') {  // a scan set: up to its closing bracket (a first ']' belongs to the set)
        ++f;
        if (*f == '^') ++f;
        if (*f == ']') ++f;
        while (*f && *f != ']') ++f;
      }
      if (*f) ++f;
      if (!suppressed) integer();
    }
  }

  SysvVaList* list() {
    sysv_ = {48, 176, reinterpret_cast<uintptr_t>(slots_.data()), 0};
    return &sysv_;
  }

 private:
  uint64_t read_integer() {
    uint64_t v;
    if (a_.gr_offs < 0) {
      std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a_.gr_top + int64_t(a_.gr_offs))), 8);
      a_.gr_offs += 8;
    } else {
      std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a_.stack)), 8);
      a_.stack += 8;
    }
    return v;
  }
  uint64_t read_floating() {
    uint64_t v;
    if (a_.vr_offs < 0) {
      std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a_.vr_top + int64_t(a_.vr_offs))), 8);
      a_.vr_offs += 16;
    } else {
      std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a_.stack)), 8);
      a_.stack += 8;
    }
    return v;
  }
  // long double: binary128 on both (a whole vector register; 16-byte aligned in memory).
  std::array<uint64_t, 2> read_quad() {
    std::array<uint64_t, 2> v;
    if (a_.vr_offs < 0) {
      std::memcpy(v.data(), reinterpret_cast<const void*>(uintptr_t(a_.vr_top + int64_t(a_.vr_offs))), 16);
      a_.vr_offs += 16;
    } else {
      a_.stack = (a_.stack + 15) & ~uint64_t(15);
      std::memcpy(v.data(), reinterpret_cast<const void*>(uintptr_t(a_.stack)), 16);
      a_.stack += 16;
    }
    return v;
  }

  A64VaList a_;
  std::vector<uint64_t> slots_;
  SysvVaList sysv_{};
};

// See host_call.S.
struct HostCall {
  uint64_t fn;
  uint64_t gpr[6];
  uint64_t frame;
  uint64_t xmm[8][2];
  const uint64_t* stack;
  uint64_t count;
  uint64_t rax, rdx;
  uint64_t xmm0[2], xmm1[2];
  const std::atomic<bool>* signals_wait;
};
static_assert(offsetof(HostCall, xmm) == 64 && offsetof(HostCall, stack) == 192 && offsetof(HostCall, rax) == 208 &&
              offsetof(HostCall, xmm0) == 224 && offsetof(HostCall, signals_wait) == 256 && sizeof(HostCall) <= 272 &&
              sizeof(std::atomic<bool>) == 1);

// The guest code of the translator itself, shared by every thread (read by the translator only):
// the sentinel at 0, the TLS descriptor resolver at 16.
uintptr_t own_code() {
  static const uintptr_t at = [] {
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page) throw std::runtime_error("arm64 : page de code du traducteur impossible");
    const uint32_t code[] = {kSvcReturn, 0, 0, 0, 0xD4000001u | (kTlsDescriptorSvc << 5), kRet};
    std::memcpy(page, code, sizeof code);
    DWORD old;
    VirtualProtect(page, 4096, PAGE_READONLY, &old);
    set_guest_code(reinterpret_cast<uintptr_t>(page), reinterpret_cast<uintptr_t>(page) + 4096, true);
    return reinterpret_cast<uintptr_t>(page);
  }();
  return at;
}
uintptr_t sentinel() { return own_code(); }
uintptr_t tls_descriptor_code() { return own_code() + 16; }

template <typename T>
T load(uint64_t at) {
  T v;
  std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(at)), sizeof v);
  return v;
}

// --- Accesses that may fault ----------------------------------------------------------------------

// What Access::fault says (on_exception).
enum : uint64_t { kDone = 0, kRefused = 1, kMisaligned = 2, kPageError = 3 };

// The functions of memory.S, called without declaring them: a call of a System V function would save the ten XMM
// registers this ABI keeps around each access, which costs more than the access.
#define AA_ACCESS(name, second, third)                                                                  \
  __asm__ volatile("call " name : "=a"(a.fault), "=d"(a.value) : "D"(at), "S"(second), "1"(third) \
                   : "rcx", "r8", "xmm0", "cc", "memory")

template <size_t kSize>
Access load_at(uint64_t at, void* to) {
  Access a;
  if constexpr (kSize == 1) AA_ACCESS("aa_arm64_load1", to, uint64_t(0));
  if constexpr (kSize == 2) AA_ACCESS("aa_arm64_load2", to, uint64_t(0));
  if constexpr (kSize == 4) AA_ACCESS("aa_arm64_load4", to, uint64_t(0));
  if constexpr (kSize == 8) AA_ACCESS("aa_arm64_load8", to, uint64_t(0));
  if constexpr (kSize == 16) AA_ACCESS("aa_arm64_load16", to, uint64_t(0));
  return a;
}
template <size_t kSize>
Access store_at(uint64_t at, const void* from) {
  Access a;
  if constexpr (kSize == 1) AA_ACCESS("aa_arm64_store1", from, uint64_t(0));
  if constexpr (kSize == 2) AA_ACCESS("aa_arm64_store2", from, uint64_t(0));
  if constexpr (kSize == 4) AA_ACCESS("aa_arm64_store4", from, uint64_t(0));
  if constexpr (kSize == 8) AA_ACCESS("aa_arm64_store8", from, uint64_t(0));
  if constexpr (kSize == 16) AA_ACCESS("aa_arm64_store16", from, uint64_t(0));
  return a;
}
// A sequentially consistent compare-and-exchange (LOCK CMPXCHG; of 16 bytes too, which every x86-64 CPU Windows
// runs on has). `expected` becomes what the memory held.
template <size_t kSize>
Access exchange_at(uint64_t at, void* expected, const void* value) {
  Access a;
  if constexpr (kSize == 1) AA_ACCESS("aa_arm64_exchange1", expected, value);
  if constexpr (kSize == 2) AA_ACCESS("aa_arm64_exchange2", expected, value);
  if constexpr (kSize == 4) AA_ACCESS("aa_arm64_exchange4", expected, value);
  if constexpr (kSize == 8) AA_ACCESS("aa_arm64_exchange8", expected, value);
  if constexpr (kSize == 16) AA_ACCESS("aa_arm64_exchange16", expected, value);
  return a;
}
#undef AA_ACCESS

constexpr int kSigIll = 4, kSigTrap = 5, kSigBus = 7, kSigSegv = 11;

// The signal of a data access the processor refused at `at` (arch/arm64/mm/fault.c): SIGSEGV; SIGBUS for a
// misaligned atomic access and for a page that cannot be read in. With ESR_EL1 as a level 0 abort: its class (a
// data abort), IL, WnR and the status code.
bionic::Fault data_fault(uint64_t at, const Access& a, bool write) {
  constexpr uint64_t kDataAbort = (uint64_t(0x24) << 26) | (1u << 25);
  bionic::Fault f;
  f.sig = kSigSegv;
  f.address = a.value;
  uint64_t status = 0x07;  // a translation fault, level 3
  if (a.fault == kMisaligned) {
    f.address = at;
    if (at >> 47) {  // no address of a process: x86 says no more of it than of a misaligned one
      f.code = 1;
      status = 0x04;  // level 0
    } else {
      f.sig = kSigBus;
      f.code = 1;     // BUS_ADRALN
      status = 0x21;  // alignment
    }
  } else if (a.fault == kPageError) {
    f.sig = kSigBus;
    f.code = 2;     // BUS_ADRERR
    status = 0x10;  // external abort
  } else {
    f.code = bionic::segv_code(f.address);
    if (f.code == 2) status = 0x0F;  // a permission fault, level 3
  }
  f.syndrome = kDataAbort | (write ? 0x40 : 0) | status;
  return f;
}

// --- Exclusive accesses and atomics -----------------------------------------------------------

// LDXR/STXR: dynarmic's global monitor, one processor id per translator (threads and nesting
// levels), the store done by a compare-and-swap with the value LDXR read (another thread's store in
// between fails it, as it clears the reservation on a real core).
constexpr size_t kProcessors = 1024;
Dynarmic::ExclusiveMonitor& monitor() {
  static auto* m = new Dynarmic::ExclusiveMonitor(kProcessors);
  return *m;
}
struct ProcessorIds {
  std::mutex lock;
  std::vector<bool> used = std::vector<bool>(kProcessors, false);
};
ProcessorIds& processor_ids() {
  static auto* p = new ProcessorIds();
  return *p;
}
size_t acquire_processor() {
  ProcessorIds& p = processor_ids();
  std::lock_guard<std::mutex> guard(p.lock);
  for (size_t i = 0; i < kProcessors; ++i) {
    if (!p.used[i]) {
      p.used[i] = true;
      return i;
    }
  }
  throw std::runtime_error("arm64 : trop de traducteurs simultanés");
}
void release_processor(size_t id) {
  ProcessorIds& p = processor_ids();
  std::lock_guard<std::mutex> guard(p.lock);
  p.used[id] = false;
}

// The new value of an ARMv8.1 atomic (LSE) that dynarmic does not decode: LD<op> (ADD, CLR, EOR, SET, SMAX, SMIN,
// UMAX, UMIN) and SWP.
template <typename T>
T lse_value(unsigned op, bool swap, T old, T v) {
  using S = std::make_signed_t<T>;
  if (swap) return v;
  switch (op) {
    case 0: return T(old + v);
    case 1: return T(old & ~v);
    case 2: return T(old ^ v);
    case 3: return T(old | v);
    case 4: return S(old) > S(v) ? old : v;
    case 5: return S(old) < S(v) ? old : v;
    case 6: return old > v ? old : v;
    default: return old < v ? old : v;
  }
}

// --- Invalidation ------------------------------------------------------------------------------

// Code that changes under the translators: a library mapped or unmapped (another may later be
// mapped at the same addresses), IC IVAU (guest code writing code). Each change is a range in a
// log numbered by epoch; every translator applies the ranges it has not seen before it runs and
// after each host call (the host may have loaded or unloaded a library meanwhile).
struct CodeLog {
  std::mutex lock;
  std::atomic<uint64_t> epoch{0};
  std::deque<std::pair<uint64_t, std::pair<uint64_t, uint64_t>>> ranges;  // epoch, [begin, end)
};
constexpr size_t kCodeLogSize = 4096;
CodeLog& code_log() {
  static auto* l = new CodeLog();
  return *l;
}
void code_changed(uint64_t begin, uint64_t end) {
  CodeLog& l = code_log();
  std::lock_guard<std::mutex> guard(l.lock);
  uint64_t e = l.epoch.load() + 1;
  l.ranges.emplace_back(e, std::make_pair(begin, end));
  if (l.ranges.size() > kCodeLogSize) l.ranges.pop_front();
  l.epoch.store(e);
}

// The guest's registers at a call (from the host) and its results.
struct GuestRegs {
  uint64_t x[8] = {};
  Dynarmic::A64::Vector v[8] = {};
  const uint64_t* stack = nullptr;  // words passed on the guest's stack
  size_t stack_words = 0;
  uint64_t frame = 0;               // X29: the frame record of the caller, 0 for none
  uint64_t x0 = 0, x1 = 0;
  Dynarmic::A64::Vector v0 = {}, v1 = {};
};

class Thread;

// One translator of a thread, for one nesting level (guest -> host -> guest runs the inner call
// on the next level: a Jit is not re-entrant). Guest memory is the host's, at the same addresses.
class Translator final : public Dynarmic::A64::UserCallbacks {
 public:
  explicit Translator(Thread& thread, uint64_t* tpidr_el0);
  ~Translator() override {
    jit_.reset();
    release_processor(processor_);
  }

  // Runs `fn` from `sp` until it returns to the sentinel, or leaves by a longjmp (Thread::leave).
  void run(uintptr_t fn, uint64_t sp, GuestRegs& r);
  uint64_t sp() const { return jit_->GetSP(); }
  uint64_t return_address() const { return jit_->GetRegister(30); }
  uint64_t first_sp() const { return first_sp_; }  // of the function it runs
  // The call of a host function it waits for, null when there is none.
  HostCall* host_call() const { return host_call_ && host_call_->frame ? host_call_ : nullptr; }
  // Makes the code stop before its next block.
  void halt() { jit_->HaltExecution(); }
  GuestState state() const;
  void set_state(const GuestState& s);
  void land(const GuestJmpBuf& at, uint32_t value);
  // The floating-point environment (FPCR, FPSR): one per thread, carried between nesting levels.
  std::pair<uint32_t, uint32_t> fp_state() const { return {jit_->GetFpcr(), jit_->GetFpsr()}; }
  void set_fp_state(std::pair<uint32_t, uint32_t> s) {
    jit_->SetFpcr(s.first);
    jit_->SetFpsr(s.second);
  }

  // Memory: the host's, at the same address. The translated code reads and writes it itself; an access the processor
  // refuses comes here (dynarmic's handler of the exception), and that instruction's next ones too. If it is refused
  // again, it stops the code at its instruction (HaltReason::MemoryAbort: the registers as they were before it) and
  // becomes a signal (stop).
  std::uint8_t MemoryRead8(Dynarmic::A64::VAddr vaddr) override { return read<uint8_t>(vaddr); }
  std::uint16_t MemoryRead16(Dynarmic::A64::VAddr vaddr) override { return read<uint16_t>(vaddr); }
  std::uint32_t MemoryRead32(Dynarmic::A64::VAddr vaddr) override { return read<uint32_t>(vaddr); }
  std::uint64_t MemoryRead64(Dynarmic::A64::VAddr vaddr) override { return read<uint64_t>(vaddr); }
  Dynarmic::A64::Vector MemoryRead128(Dynarmic::A64::VAddr vaddr) override { return read<Dynarmic::A64::Vector>(vaddr); }
  void MemoryWrite8(Dynarmic::A64::VAddr vaddr, std::uint8_t value) override { write(vaddr, value); }
  void MemoryWrite16(Dynarmic::A64::VAddr vaddr, std::uint16_t value) override { write(vaddr, value); }
  void MemoryWrite32(Dynarmic::A64::VAddr vaddr, std::uint32_t value) override { write(vaddr, value); }
  void MemoryWrite64(Dynarmic::A64::VAddr vaddr, std::uint64_t value) override { write(vaddr, value); }
  void MemoryWrite128(Dynarmic::A64::VAddr vaddr, Dynarmic::A64::Vector value) override { write(vaddr, value); }

  bool MemoryWriteExclusive8(Dynarmic::A64::VAddr a, std::uint8_t v, std::uint8_t e) override { return exchange(a, e, v); }
  bool MemoryWriteExclusive16(Dynarmic::A64::VAddr a, std::uint16_t v, std::uint16_t e) override { return exchange(a, e, v); }
  bool MemoryWriteExclusive32(Dynarmic::A64::VAddr a, std::uint32_t v, std::uint32_t e) override { return exchange(a, e, v); }
  bool MemoryWriteExclusive64(Dynarmic::A64::VAddr a, std::uint64_t v, std::uint64_t e) override { return exchange(a, e, v); }
  bool MemoryWriteExclusive128(Dynarmic::A64::VAddr a, Dynarmic::A64::Vector v, Dynarmic::A64::Vector e) override {
    return exchange(a, e, v);
  }

  void InterpreterFallback(Dynarmic::A64::VAddr pc, size_t) override {
    const uint32_t instruction = load<uint32_t>(pc);
    if (emulate(instruction)) {
      jit_->SetPC(guest_fault_ ? pc : pc + 4);
      return;
    }
    // One this translator does not know: SIGILL for a program that asked for it (it may be trying what the
    // processor can do), else said plainly.
    unknown_ = "arm64 : instruction non traduite à 0x" + hex(pc) + " (" + hex(instruction) + ")";
    raise_at(pc, kSigIll, 1);
  }
  void CallSVC(std::uint32_t swi) override;
  void ExceptionRaised(Dynarmic::A64::VAddr pc, Dynarmic::A64::Exception exception) override {
    // A branch to host code (a function pointer of the host: JNI tables, dlsym...): a host call,
    // then back to the caller (X30).
    if (exception == Dynarmic::A64::Exception::NoExecuteFault && host_code(pc)) {
      try {
        call_host(host_function(pc));
        jit_->SetPC(jit_->GetRegister(30));
        return;
      } catch (const std::exception& e) {
        fault_ = e.what();
      }
    } else {
      switch (exception) {
        case Dynarmic::A64::Exception::NoExecuteFault: {  // a branch to where there is no code
          raise_at(pc, kSigSegv, bionic::segv_code(pc));
          jit_->InvalidateCacheRange(pc, 4);  // the page may be given PROT_EXEC later
          // An instruction abort: a permission or a translation fault, level 3.
          guest_fault_->syndrome = (uint64_t(0x20) << 26) | (1u << 25) | (guest_fault_->code == 2 ? 0x0F : 0x07);
          break;
        }
        case Dynarmic::A64::Exception::Breakpoint: raise_at(pc, kSigTrap, 1); break;  // BRK: TRAP_BRKPT
        default: raise_at(pc, kSigIll, 1); break;                                     // ILL_ILLOPC
      }
      return;
    }
    jit_->HaltExecution();
  }
  // Instruction fetch: guest code is read where it is; anything else is not AArch64 code that can be run (nullopt:
  // the NoExecuteFault above).
  std::optional<std::uint32_t> MemoryReadCode(Dynarmic::A64::VAddr vaddr) override {
    if (const uint64_t version = code_ranges().version.load(); version != code_version_ || vaddr < code_.first || vaddr >= code_.second) {
      code_ = guest_code_at(vaddr);
      code_version_ = version;
      if (!code_.second) return std::nullopt;
    }
    uint32_t instruction;
    if (load_at<4>(vaddr, &instruction).fault) return std::nullopt;
    return instruction;
  }
  // IC IVAU: the cache line (64 bytes, CTR_EL0 below) for every translator.
  void InstructionCacheOperationRaised(Dynarmic::A64::InstructionCacheOperation op, Dynarmic::A64::VAddr value) override {
    if (op != Dynarmic::A64::InstructionCacheOperation::InvalidateByVAToPoU) {  // IC IALLU, IALLUIS
      code_changed(0, ~uint64_t(0));
    } else {
      code_changed(value & ~uint64_t(63), (value & ~uint64_t(63)) + 64);
    }
    sync_code();
  }
  void AddTicks(std::uint64_t) override {}
  std::uint64_t GetTicksRemaining() override { return 1u << 20; }
  std::uint64_t GetCNTPCT() override {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return uint64_t(now.QuadPart);
  }

 private:
  bool call(HostCall& c);
  void jump(const GuestJmpBuf* buffer, uint32_t value);
  void stop();

  // One access, by `one` (an Access of the address); false when it faults, which ends the instruction. The top byte
  // of an address is a tag the processor ignores (TBI, which Linux gives every process).
  template <typename One>
  bool access(uint64_t at, bool writes, One&& one) {
    Access a = one(at);
    if (a.fault == kDone) [[likely]] return true;
    if (const uint64_t untagged = at << 8 >> 8; untagged != at) {
      at = untagged;
      a = one(at);
      if (a.fault == kDone) return true;
    }
    guest_fault_ = data_fault(at, a, writes);
    jit_->HaltExecution(Dynarmic::HaltReason::MemoryAbort);
    return false;
  }
  template <typename T>
  T read(uint64_t at) {
    T v{};
    access(at, false, [&](uint64_t a) { return load_at<sizeof(T)>(a, &v); });
    return v;
  }
  template <typename T>
  void write(uint64_t at, const T& v) {
    access(at, true, [&](uint64_t a) { return store_at<sizeof(T)>(a, &v); });
  }
  // A compare-and-exchange; `expected` becomes what the memory held.
  template <typename T>
  bool exchange(uint64_t at, T& expected, const T& value) {
    bool done = false;
    access(at, true, [&](uint64_t a) {
      const Access r = exchange_at<sizeof(T)>(a, &expected, &value);
      done = !r.fault && r.value;
      return r;
    });
    return done;
  }
  // The instruction at `pc` is one the processor refuses.
  void raise_at(uint64_t pc, int sig, int32_t code) {
    guest_fault_ = bionic::Fault{sig, code, pc, pc, 0};
    jit_->SetPC(pc);
    jit_->HaltExecution();
  }
  static std::string hex(uint64_t v) {
    char buf[20];
    std::snprintf(buf, sizeof buf, "%llx", static_cast<unsigned long long>(v));
    return buf;
  }
  void call_host(const Import& im);
  void tls_descriptor();
  // Applies the code log's ranges not seen yet (a full clear when the log no longer has them).
  void sync_code() {
    CodeLog& l = code_log();
    if (seen_epoch_ == l.epoch.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> guard(l.lock);
    if (l.ranges.empty() || l.ranges.front().first > seen_epoch_ + 1) {
      jit_->ClearCache();
    } else {
      for (const auto& [e, r] : l.ranges) {
        if (e <= seen_epoch_) continue;
        if (r.second - r.first > (uint64_t(1) << 40)) {
          jit_->ClearCache();
        } else {
          jit_->InvalidateCacheRange(r.first, size_t(r.second - r.first));
        }
      }
    }
    seen_epoch_ = l.epoch.load();
  }
  bool emulate(uint32_t instruction);
  uint64_t reg(unsigned n) const { return n == 31 ? 0 : jit_->GetRegister(n); }  // XZR
  uint64_t base(unsigned n) const { return n == 31 ? jit_->GetSP() : jit_->GetRegister(n); }
  void set_reg(unsigned n, uint64_t v) {
    if (n != 31) jit_->SetRegister(n, v);
  }

  Thread& thread_;
  uint64_t* tpidr_el0_;
  size_t processor_ = acquire_processor();
  uint64_t seen_epoch_ = code_log().epoch.load();
  std::pair<uintptr_t, uintptr_t> code_{};  // the guest code last read from, of that version of code_ranges
  uint64_t code_version_ = 0;
  uint64_t tpidrro_el0_ = 0;
  std::unique_ptr<Dynarmic::A64::Jit> jit_;
  uint64_t first_sp_ = 0;
  HostCall* host_call_ = nullptr;
  bool returned_ = false;
  std::optional<std::string> fault_;
  std::optional<bionic::Fault> guest_fault_;  // of the instruction at PC: a signal, once the code has stopped
  std::string unknown_;                       // what to say of it when nothing handles SIGILL
  std::atomic<bool>& signals_wait_;           // the thread's, below
};

// The signals of a thread that is in translated code wait for it to stop: true once there is one.
thread_local std::atomic<bool> t_signals_wait{false};

// A thread's guest state: its stack, its thread pointer block (bionic's TLS slots for arm64:
// TPIDR_EL0 points to them, the stack guard at slot 5, [TPIDR_EL0 + 40]), its translators.
class Thread {
 public:
  Thread() {
    stack_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, kStackSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    DWORD old;
    if (!stack_ || !VirtualProtect(stack_, kStackGuard, PAGE_NOACCESS, &old)) {
      throw std::runtime_error("arm64 : pile de l'invité impossible");
    }
    const uint32_t tid = GetCurrentThreadId();
    vfs::MappedPart part;
    part.name = vfs::stack_name(tid);
    bionic::note_mapping(reinterpret_cast<uintptr_t>(stack_), kStackSize, std::move(part));
    slots_[kSlotThreadId] = reinterpret_cast<uintptr_t>(this);
    slots_[kSlotStackGuard] = elf::stack_guard();
    tpidr_el0_ = reinterpret_cast<uintptr_t>(slots_);
  }
  ~Thread() {
    translators_.clear();
    bionic::forget_mapping(reinterpret_cast<uintptr_t>(stack_), kStackSize);
    VirtualFree(stack_, 0, MEM_RELEASE);
  }

  // Calls `fn` on the next level: below the guest frames of the levels running (their SP), or
  // from the top of the stack. Stack arguments are copied at the new SP.
  void enter(uintptr_t fn, GuestRegs& r) {
    const uint64_t sp = (this->sp() - kStackTopRoom - r.stack_words * 8) & ~uint64_t(15);
    if (on_stack(sp) && sp < reinterpret_cast<uintptr_t>(stack_) + kStackGuard + 64 * 1024) {
      throw std::runtime_error("arm64 : pile de l'invité épuisée");
    }
    if (r.stack_words) std::memcpy(reinterpret_cast<void*>(uintptr_t(sp)), r.stack, r.stack_words * 8);
    enter_at(fn, sp, r);
  }
  void enter_at(uintptr_t fn, uint64_t sp, GuestRegs& r) {
    if (depth_ == translators_.size()) {
      const bionic::SignalsDeferred deferred;  // whose handler would come here too
      translators_.push_back(std::make_unique<Translator>(*this, &tpidr_el0_));
    }
    Translator& t = *translators_[depth_];
    // The floating-point environment is the thread's: the inner level starts with the outer one's
    // and gives it back (fesetround in a callback holds after it).
    if (depth_) t.set_fp_state(translators_[depth_ - 1]->fp_state());
    ++depth_;  // from here on the thread is in translated code (running)
    try {
      t.run(fn, sp, r);
    } catch (...) {
      --depth_;
      throw;
    }
    --depth_;
    if (depth_) translators_[depth_ - 1]->set_fp_state(t.fp_state());
    if (t_signals_wait.exchange(false)) bionic::deliver_signals();  // after the code's last stop
  }

  // --- Signals (bionic::GuestSignals) ---

  // In translated code, or in the translator for it, not in a host function it called: its signals wait for the
  // next stop.
  bool running() const {
    if (!depth_ || translators_[depth_ - 1]->host_call()) return false;
    t_signals_wait = true;
    translators_[depth_ - 1]->halt();
    return true;
  }
  // Runs an AArch64 handler on the next level, under the signal's frame, and gives the code it interrupts the
  // registers it leaves there.
  void handle(bionic::HandlerRun& run) {
    Translator* const below = depth_ ? translators_[depth_ - 1].get() : nullptr;
    GuestState state = below ? below->state() : GuestState{};
    state.sp = sp();
    uint64_t top = state.sp;
    const bool there = top > run.stack && top - run.stack <= run.stack_size;
    if (run.on_stack && run.stack_size && !there) top = run.stack + run.stack_size;
    const uint64_t frame = (top - kSignalFrameSize) & ~uint64_t(15);
    // No room for it (the stack that overflowed, say): the kernel ends the process.
    uint8_t byte = 0;
    for (uint64_t at = frame; at < frame + kSignalFrameSize; at += 2048) {
      if (load_at<1>(at, &byte).fault || store_at<1>(at, &byte).fault) {
        die(run.fault ? *run.fault : bionic::Fault{kSigSegv, 0x80, 0, state.pc, 0}, state);  // SI_KERNEL
      }
    }
    write_signal_frame(frame, run, state);
    const SignalFrame at = signal_frame_at(frame);
    GuestRegs r;
    r.x[0] = uint64_t(run.sig);
    r.x[1] = at.info;
    r.x[2] = at.context;
    r.frame = at.record;
    enter_at(uintptr_t(run.handler), frame, r);
    read_signal_frame(frame, state, run.mask);
    if (below) below->set_state(state);
  }
  bool entered() const { return depth_ > 0; }
  uint64_t return_address() const { return depth_ ? translators_[depth_ - 1]->return_address() : 0; }
  uint64_t sp() const { return depth_ ? translators_[depth_ - 1]->sp() : reinterpret_cast<uintptr_t>(stack_) + kStackSize; }
  // The end of the process by a fault nothing handles.
  [[noreturn]] static void die(const bionic::Fault& f, const GuestState& s);
  std::pair<uintptr_t, size_t> stack() const {
    return {reinterpret_cast<uintptr_t>(stack_) + kStackGuard, kStackSize - kStackGuard};
  }

  // A longjmp to a frame of an outer level: the levels above that one end without returning, and so do the host
  // functions between them, whose frames are left as they are (libc's own on a phone, qsort's for one). Each
  // translator stops (run) before the host call of the level below, which called it, is made to return.
  //
  // The level whose frames `sp` is among: the running one for a stack that is not this thread's.
  size_t level_of(uint64_t sp) const {
    size_t level = depth_ - 1;
    if (!on_stack(sp)) return level;
    // A level that started elsewhere is a signal handler's, on sigaltstack's stack.
    while (level > 0 && (!on_stack(translators_[level]->first_sp()) || translators_[level]->first_sp() < sp)) --level;
    return level;
  }
  size_t level() const { return depth_ - 1; }
  // False when the levels above `level` were not all called by host functions.
  bool jump(size_t level, const GuestJmpBuf& at, uint32_t value) {
    for (size_t i = level; i + 1 < depth_; ++i) {
      if (!translators_[i]->host_call()) return false;
    }
    jump_.emplace(Jump{level, at, value});
    return true;
  }
  bool leaving() const { return jump_.has_value(); }
  [[noreturn]] void leave();
  // The host call of the running level was left: true when the jump ends there.
  bool arrive() {
    if (jump_->level != level()) return false;
    const Jump j = *jump_;
    jump_.reset();
    translators_[depth_ - 1]->land(j.at, j.value);
    return true;
  }

  uint64_t tpidr_el0() const { return tpidr_el0_; }

 private:
  static constexpr size_t kSlotThreadId = 1, kSlotStackGuard = 5;  // tls_defines.h, arm64
  bool on_stack(uint64_t sp) const {
    const auto bottom = reinterpret_cast<uintptr_t>(stack_);
    return sp > bottom && sp <= bottom + kStackSize;
  }

  uint8_t* stack_ = nullptr;
  alignas(16) uint64_t slots_[16] = {};
  uint64_t tpidr_el0_ = 0;
  std::vector<std::unique_ptr<Translator>> translators_;
  size_t depth_ = 0;
  struct Jump {
    size_t level;
    GuestJmpBuf at;
    uint32_t value;
  };
  std::optional<Jump> jump_;
};

thread_local Thread* t_thread = nullptr;  // the calling thread's, null before it runs any AArch64 code
Thread& thread() {
  if (t_thread) return *t_thread;
  const bionic::SignalsDeferred deferred;
  struct Entry {
    Thread thread;
    ~Entry() { t_thread = nullptr; }
  };
  thread_local Entry entry;
  return *(t_thread = &entry.thread);
}

void Thread::die(const bionic::Fault& f, const GuestState& s) {
  static const char* const kNames[31] = {"x0",  "x1",  "x2",  "x3",  "x4",  "x5",  "x6",  "x7",  "x8",  "x9",  "x10",
                                         "x11", "x12", "x13", "x14", "x15", "x16", "x17", "x18", "x19", "x20", "x21",
                                         "x22", "x23", "x24", "x25", "x26", "x27", "x28", "x29", "lr"};
  std::vector<std::pair<const char*, uint64_t>> registers;
  for (size_t i = 0; i < 31; ++i) registers.emplace_back(kNames[i], s.x[i]);
  registers.emplace_back("sp", s.sp);
  bionic::die_of_fault(f, registers);
}

Translator::Translator(Thread& thread, uint64_t* tpidr_el0) : thread_(thread), tpidr_el0_(tpidr_el0), signals_wait_(t_signals_wait) {
  Dynarmic::A64::UserConfig config;
  config.callbacks = this;
  config.tpidr_el0 = tpidr_el0_;
  config.tpidrro_el0 = &tpidrro_el0_;
  config.enable_cycle_counting = false;
  config.global_monitor = &monitor();
  config.processor_id = processor_;
  config.check_halt_on_memory_access = true;  // an access that faults is the last thing the code does
  config.fastmem_pointer = 0;  // guest addresses are the host's
  config.fastmem_address_space_bits = 64;
  // LDXR notes the value and STXR is a LOCK CMPXCHG with it, as QEMU does: no lock shared by every thread. A store
  // of another thread that puts the same value back goes unseen, which a compare-and-swap does not see either.
  config.fastmem_exclusive_access = true;
  config.unsafe_optimizations = true;  // for this one only
  config.optimizations |= Dynarmic::OptimizationFlag::Unsafe_IgnoreGlobalMonitor;
  jit_ = std::make_unique<Dynarmic::A64::Jit>(config);
}

GuestState Translator::state() const {
  GuestState s;
  const auto x = jit_->GetRegisters();
  std::copy(x.begin(), x.end(), s.x);
  const auto v = jit_->GetVectors();
  std::copy(v.begin(), v.end(), s.v);
  s.sp = jit_->GetSP();
  s.pc = jit_->GetPC();
  s.pstate = jit_->GetPstate();
  s.fpsr = jit_->GetFpsr();
  s.fpcr = jit_->GetFpcr();
  return s;
}
void Translator::set_state(const GuestState& s) {
  std::array<uint64_t, 31> x;
  std::copy(std::begin(s.x), std::end(s.x), x.begin());
  jit_->SetRegisters(x);
  std::array<Dynarmic::A64::Vector, 32> v;
  std::copy(std::begin(s.v), std::end(s.v), v.begin());
  jit_->SetVectors(v);
  jit_->SetSP(s.sp);
  jit_->SetPC(s.pc);
  jit_->SetPstate(s.pstate);
  jit_->SetFpsr(s.fpsr);
  jit_->SetFpcr(s.fpcr);
  jit_->ClearExclusiveState();  // as an exception return does
}

// An instruction that dynarmic does not decode; false when it is not known here either. One that faults leaves
// guest_fault_.
bool Translator::emulate(uint32_t i) {
  const unsigned size = i >> 30, rs = (i >> 16) & 31, rn = (i >> 5) & 31, rt = i & 31;
  // `f` with a value of the type of `size`.
  auto sized = [&](auto f) {
    switch (size) {
      case 0: f(uint8_t{}); break;
      case 1: f(uint16_t{}); break;
      case 2: f(uint32_t{}); break;
      default: f(uint64_t{}); break;
    }
  };
  // LD<op> / SWP: size 111 0 00 A R 1 Rs o3 opc 00 Rn Rt (o3 opc = 1 100 is LDAPR: a load). Sequentially
  // consistent, which covers the acquire and release forms.
  if ((i & 0x3F200C00u) == 0x38200000u) {
    const unsigned o3 = (i >> 15) & 1, opc = (i >> 12) & 7;
    const uint64_t a = base(rn), v = reg(rs);
    if (o3 && opc == 4) {  // LDAPR: an acquire load (TSO covers it)
      sized([&](auto zero) {
        const uint64_t loaded = read<decltype(zero)>(a);
        if (!guest_fault_) set_reg(rt, loaded);
      });
      return true;
    }
    if (o3 && opc != 0) return false;
    sized([&](auto zero) {
      using T = decltype(zero);
      T old = read<T>(a);
      while (!guest_fault_) {
        if (exchange<T>(a, old, lse_value<T>(opc, o3, old, T(v)))) {
          set_reg(rt, old);
          break;
        }
      }
    });
    return true;
  }
  // CAS: size 001000 1 L 1 Rs o0 11111 Rn Rt.
  if ((i & 0x3FA07C00u) == 0x08A07C00u) {
    const uint64_t a = base(rn), expected = reg(rs), value = reg(rt);
    sized([&](auto zero) {
      using T = decltype(zero);
      T old = T(expected);
      exchange<T>(a, old, T(value));
      if (!guest_fault_) set_reg(rs, old);  // the value in memory, written or not
    });
    return true;
  }
  // CASP: 0 sz 001000 0 L 1 Rs o0 11111 Rn Rt (register pairs).
  if ((i & 0xBFA07C00u) == 0x08207C00u) {
    const uint64_t a = base(rn);
    if ((i >> 30) & 1) {
      Dynarmic::A64::Vector old = {reg(rs), reg(rs + 1)};
      exchange<Dynarmic::A64::Vector>(a, old, {reg(rt), reg(rt + 1)});
      if (guest_fault_) return true;
      set_reg(rs, old[0]);
      set_reg(rs + 1, old[1]);
    } else {
      uint64_t old = (reg(rs) & 0xFFFFFFFFu) | (reg(rs + 1) << 32);
      exchange<uint64_t>(a, old, (reg(rt) & 0xFFFFFFFFu) | (reg(rt + 1) << 32));
      if (guest_fault_) return true;
      set_reg(rs, old & 0xFFFFFFFFu);
      set_reg(rs + 1, old >> 32);
    }
    return true;
  }
  return false;
}

void Translator::run(uintptr_t fn, uint64_t sp, GuestRegs& r) {
  sync_code();
  for (size_t i = 0; i < 8; ++i) jit_->SetRegister(i, r.x[i]);
  for (size_t i = 0; i < 8; ++i) jit_->SetVector(i, r.v[i]);
  jit_->SetRegister(29, r.frame);
  jit_->SetRegister(30, sentinel());  // LR: the sentinel
  jit_->SetSP(sp);
  jit_->SetPC(fn);
  first_sp_ = sp;
  returned_ = false;
  while (!returned_) {
    stop();
    jit_->Run();
    if (thread_.leaving()) thread_.leave();
    if (fault_) {
      std::string why = std::move(*fault_);
      fault_.reset();
      throw std::runtime_error(why);
    }
  }
  r.x0 = jit_->GetRegister(0);
  r.x1 = jit_->GetRegister(1);
  r.v0 = jit_->GetVector(0);
  r.v1 = jit_->GetVector(1);
}

__attribute__((sysv_abi)) int64_t syscall_of_guest(int64_t number, const uint64_t* args) { return guest_syscall(number, args); }

// The code has stopped, or is about to start: the signal of the instruction that faulted, then those sent
// meanwhile, handled here as if the code had been interrupted (their handlers may leave it by a longjmp).
__attribute__((sysv_abi)) uint64_t fault_of_guest(const bionic::Fault* f) { return bionic::deliver_fault(*f); }
void Translator::stop() {
  while (guest_fault_ || signals_wait_) {
    HostCall c{};
    bionic::Fault f;
    if (guest_fault_) {
      f = *guest_fault_;
      f.pc = jit_->GetPC();
      guest_fault_.reset();
      c.fn = reinterpret_cast<uintptr_t>(&fault_of_guest);
      c.gpr[0] = reinterpret_cast<uintptr_t>(&f);
    } else {
      c.fn = reinterpret_cast<uintptr_t>(&aa_arm64_deliver_signals);
    }
    const bool fault = c.gpr[0] != 0;
    if (call(c) && fault && !c.rax) {  // no handler: the end
      if (!unknown_.empty()) throw std::runtime_error(std::exchange(unknown_, {}));
      Thread::die(f, state());
    }
    if (fault) unknown_.clear();
    if (thread_.leaving()) thread_.leave();
    sync_code();
  }
}

void Thread::leave() {
  const auto fp = translators_[--depth_]->fp_state();
  Translator& below = *translators_[depth_ - 1];
  below.set_fp_state(fp);
  aa_arm64_host_leave(below.host_call());
  __builtin_unreachable();
}

// Calls the host. False when a callback left that call by a longjmp: this level goes on where it leads, or
// ends in its turn.
bool Translator::call(HostCall& c) {
  c.signals_wait = &signals_wait_;
  host_call_ = &c;
  aa_arm64_host_call(&c);
  host_call_ = nullptr;
  if (!thread_.leaving()) return true;
  if (!thread_.arrive()) jit_->HaltExecution();
  return false;
}

// longjmp, siglongjmp: setjmp returns once more, `value` or 1.
void Translator::land(const GuestJmpBuf& at, uint32_t value) {
  jit_->SetRegister(0, value ? value : 1);
  for (size_t i = 0; i < std::size(at.x19); ++i) jit_->SetRegister(19 + i, at.x19[i]);
  for (size_t i = 0; i < std::size(at.d8); ++i) jit_->SetVector(8 + i, {at.d8[i], 0});
  jit_->SetSP(at.sp);
  jit_->SetPC(at.x19[11]);  // X30
}

void Translator::jump(const GuestJmpBuf* buffer, uint32_t value) {
  const GuestJmpBuf at = *buffer;
  if (uint32_t(at.save_mask)) {
    // A signal the mask held back may come now, whose handler may leave by a longjmp of its own.
    uint64_t env[10] = {};
    env[8] = 1;
    env[9] = at.mask;
    HostCall c{};
    c.fn = reinterpret_cast<uintptr_t>(&aa_bionic_restore_mask);
    c.gpr[0] = reinterpret_cast<uintptr_t>(env);
    if (!call(c)) return;
  }
  const size_t level = thread_.level_of(at.sp);
  if (level == thread_.level()) {
    land(at, value);
  } else if (thread_.jump(level, at, value)) {
    jit_->HaltExecution();
  } else {
    fault_ = "arm64 : longjmp vers une fonction que l'hôte n'attend plus";
    jit_->HaltExecution();
  }
}

void Translator::CallSVC(std::uint32_t swi) {
  try {
    if (swi == kImportSvc) {
      call_host(import_at(load<uint64_t>(jit_->GetPC() + 4)));  // PC: the RET after the SVC
      return;
    }
    if (swi == kTlsDescriptorSvc) {
      tls_descriptor();
      return;
    }
    if (swi == kSyscallSvc) {
      uint64_t args[6];
      for (size_t i = 0; i < 6; ++i) args[i] = jit_->GetRegister(i);
      HostCall c{};  // like any other: a signal it sends may be handled right there
      c.fn = reinterpret_cast<uintptr_t>(&syscall_of_guest);
      c.gpr[0] = jit_->GetRegister(8);
      c.gpr[1] = reinterpret_cast<uintptr_t>(args);
      const bool returned = call(c);
      sync_code();
      if (returned) jit_->SetRegister(0, c.rax);
      return;
    }
    if (swi == kSaveMaskSvc) {
      auto* at = reinterpret_cast<GuestJmpBuf*>(uintptr_t(jit_->GetRegister(0)));
      if (!uint32_t(at->save_mask)) return;
      uint64_t env[10] = {};
      aa_bionic_save_mask(env);
      at->mask = env[9];
      return;
    }
    if (swi == kLongjmpSvc) {
      jump(reinterpret_cast<const GuestJmpBuf*>(uintptr_t(jit_->GetRegister(0))), uint32_t(jit_->GetRegister(1)));
      sync_code();
      return;
    }
    if (swi == kReturnSvc) {
      returned_ = true;
    } else {
      fault_ = "arm64 : SVC #" + std::to_string(swi) + " non pris en charge";
    }
  } catch (const std::exception& e) {
    fault_ = e.what();
  }
  jit_->HaltExecution();
}

// R_AARCH64_TLSDESC's resolver (bionic's tlsdesc_resolver_dynamic): X0 is the descriptor, whose
// second word is the variable's TlsIndex; X0 becomes the variable's offset from TPIDR_EL0 (the
// block is allocated anywhere: 64-bit arithmetic). Every other register is preserved.
void Translator::tls_descriptor() {
  const auto* index = reinterpret_cast<const elf::TlsIndex*>(uintptr_t(load<uint64_t>(jit_->GetRegister(0) + 8)));
  uint64_t address = index->module ? reinterpret_cast<uintptr_t>(elf::tls_get_addr(index)) : index->offset;
  jit_->SetRegister(0, address - *tpidr_el0_);
}

// An import: AAPCS64 (X0-X7, V0-V7, then the stack) to System V (six integer registers, eight
// vector registers, then the stack, in the same order: X6, X7, then the guest's stack words), the
// results back (RAX, RDX to X0, X1; XMM0, XMM1 to V0, V1). A va_list argument is converted. The
// address of a result in memory (X8) becomes System V's hidden first argument, before X0; a large
// structure passed by value, an address here, is copied on the host's stack.
void Translator::call_host(const Import& im) {
  HostCall c{};
  c.fn = im.host;
  uint64_t x[8];
  for (size_t i = 0; i < 8; ++i) x[i] = jit_->GetRegister(i);
  uint64_t integers[9];
  size_t n = 0;
  if (im.indirect_result) integers[n++] = jit_->GetRegister(8);
  uint64_t stack[kMaxByValueWords + 3 + kExtraStackWords];
  size_t count = 0;
  for (size_t i = 0; i < 8; ++i) {
    if (im.by_value.words && i == im.by_value.index) {  // before the arguments past the registers
      std::memcpy(stack, reinterpret_cast<const void*>(uintptr_t(x[i])), size_t(im.by_value.words) * 8);
      count = im.by_value.words;
    } else {
      integers[n++] = x[i];
    }
  }
  for (size_t i = 0; i < 6; ++i) c.gpr[i] = integers[i];
  for (size_t i = 0; i < 8; ++i) {
    Dynarmic::A64::Vector v = jit_->GetVector(i);
    c.xmm[i][0] = v[0];
    c.xmm[i][1] = v[1];
  }
  for (size_t i = 6; i < n; ++i) stack[count++] = integers[i];
  std::memcpy(stack + count, reinterpret_cast<const void*>(uintptr_t(jit_->GetSP())), kExtraStackWords * 8);
  count += kExtraStackWords;
  std::optional<VaConverter> va;
  if (im.va != VaKind::kNone) {
    // Both indexes are below 6 for every function of kVaFunctions: registers.
    if (im.variadic) {
      // va_start in the function called: the registers its named arguments leave, then the stack.
      va.emplace(A64VaList{jit_->GetSP(), reinterpret_cast<uintptr_t>(x + 8), reinterpret_cast<uintptr_t>(c.xmm + 8),
                           (int32_t(im.va_arg) - 8) * 8, -8 * 16});
    } else {
      va.emplace(x[im.va_arg]);
    }
    const auto format = uintptr_t(x[im.format_arg]);
    if (im.va == VaKind::kPrintf && format) {
      va->printf_arguments(bionic::format_arguments(reinterpret_cast<const char*>(format)));
    }
    if (im.va == VaKind::kWidePrintf) {
      va->printf_arguments(bionic::format_arguments(reinterpret_cast<const char32_t*>(format)));
    }
    if (im.va == VaKind::kScanf) va->scanf_format(reinterpret_cast<const char*>(format));
    if (im.va == VaKind::kWideScanf) va->scanf_format(reinterpret_cast<const char32_t*>(format));
    if (im.va == VaKind::kJni) {
      const char* (*signature)(uint64_t) = va_functions().jni_signature;
      va->jni_signature(signature ? signature(x[im.format_arg]) : nullptr);
    }
    c.gpr[im.va_arg] = reinterpret_cast<uintptr_t>(va->list());
  }
  c.stack = stack;
  c.count = count;
  const bool returned = call(c);
  sync_code();
  if (!returned) return;
  jit_->SetRegister(0, c.rax);
  jit_->SetRegister(1, c.rdx);
  jit_->SetVector(0, {c.xmm0[0], c.xmm0[1]});
  jit_->SetVector(1, {c.xmm1[0], c.xmm1[1]});
}

// --- Host -> guest --------------------------------------------------------------------------------

void note_code(uintptr_t begin, uintptr_t end, bool added) {
  set_guest_code(begin, end, added);
  code_changed(begin, end);
}

// An access of memory.S that faults returns what the processor said of it.
//
// A host function called an AArch64 function as System V code: an execute fault at the function's
// own address. The fault resumes in aa_arm64_guest_entry (host_call.S), the function in R11; or,
// when it is the trampoline of an import, in the host's function itself.
LONG CALLBACK on_exception(EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD* r = e->ExceptionRecord;
  const bool page_error = r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR;
  if ((r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION && !page_error) || r->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
  const uintptr_t rip = uintptr_t(e->ContextRecord->Rip);
  if (rip >= reinterpret_cast<uintptr_t>(&aa_arm64_memory) && rip < reinterpret_cast<uintptr_t>(&aa_arm64_memory_end)) {
    CONTEXT& c = *e->ContextRecord;
    const bool wide = rip >= reinterpret_cast<uintptr_t>(&aa_arm64_exchange16);
    // A general protection fault has no address: Windows gives -1.
    const auto address = uint64_t(r->ExceptionInformation[1]);
    c.Rax = page_error ? kPageError : address == ~uint64_t(0) ? kMisaligned : kRefused;
    c.Rdx = address;
    c.Rip = wide ? reinterpret_cast<uintptr_t>(&aa_arm64_exchange16_fault) : reinterpret_cast<uintptr_t>(&aa_arm64_memory_fault);
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  if (page_error) return EXCEPTION_CONTINUE_SEARCH;
  if (r->ExceptionInformation[0] != 8 || uintptr_t(r->ExceptionInformation[1]) != rip) return EXCEPTION_CONTINUE_SEARCH;
  if (const uintptr_t function = function_at(rip)) {
    e->ContextRecord->Rip = function;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  if (!guest_code(rip)) return EXCEPTION_CONTINUE_SEARCH;
  e->ContextRecord->R11 = rip;
  e->ContextRecord->Rip = reinterpret_cast<uintptr_t>(&aa_arm64_guest_entry);
  return EXCEPTION_CONTINUE_EXECUTION;
}

bool in_guest() { return t_thread && t_thread->running(); }
uint64_t guest_return_address() { return t_thread ? t_thread->return_address() : 0; }
uint64_t guest_sp() { return t_thread && t_thread->entered() ? t_thread->sp() : 0; }
bool run_guest_handler(bionic::HandlerRun& run) {
  if (!guest_code(uintptr_t(run.handler))) return false;
  thread().handle(run);
  return true;
}

}  // namespace

void add_own_code(uintptr_t begin, uintptr_t end) { set_guest_code(begin, end, true); }

// From aa_arm64_host_call and Translator::stop: the signals that waited, now that the thread is in a host call.
extern "C" __attribute__((sysv_abi)) void aa_arm64_deliver_signals() {
  t_signals_wait = false;
  bionic::deliver_signals();
}

// From aa_arm64_guest_entry: System V (six integer registers, eight vector registers, then the
// stack) to AAPCS64, results back. A fault of the guest here has no caller to report to (the host
// function called a plain function pointer): it ends the process, as SIGSEGV would.
extern "C" __attribute__((sysv_abi)) void aa_arm64_guest_call(HostCall* c) {
  GuestRegs r;
  for (size_t i = 0; i < 6; ++i) r.x[i] = c->gpr[i];
  r.x[6] = c->stack[0];
  r.x[7] = c->stack[1];
  for (size_t i = 0; i < 8; ++i) r.v[i] = {c->xmm[i][0], c->xmm[i][1]};
  r.stack = c->stack + 2;
  r.stack_words = kExtraStackWords;
  try {
    thread().enter(uintptr_t(c->fn), r);
  } catch (const std::exception& e) {
    aa::log::print_error("[AnyAndroid] code AArch64 appelé par l'hôte : %s\n", e.what());
    std::abort();
  }
  c->rax = r.x0;
  c->rdx = r.x1;
  c->xmm0[0] = r.v0[0];
  c->xmm0[1] = r.v0[1];
  c->xmm1[0] = r.v1[0];
  c->xmm1[1] = r.v1[1];
}

uint64_t call(uintptr_t fn, std::span<const uint64_t> args) {
  if (args.size() > 8) throw std::invalid_argument("arm64 : plus de huit arguments");
  GuestRegs r;
  for (size_t i = 0; i < args.size(); ++i) r.x[i] = args[i];
  thread().enter(fn, r);
  return r.x0;
}

bool is_code(const void* fn) { return guest_code(reinterpret_cast<uintptr_t>(fn)); }

uint64_t call_method(const void* fn, const uint64_t* x, const uint64_t* d, const uint64_t* stack, size_t words, bool fp) {
  GuestRegs r;
  for (size_t i = 0; i < 8; ++i) r.x[i] = x[i];
  for (size_t i = 0; i < 8; ++i) r.v[i] = {d[i], 0};
  r.stack = stack;
  r.stack_words = words;
  try {
    thread().enter(reinterpret_cast<uintptr_t>(fn), r);
  } catch (const std::exception& e) {
    aa::log::print_error("[AnyAndroid] méthode native AArch64 : %s\n", e.what());
    std::abort();
  }
  return fp ? r.v0[0] : r.x0;
}

double call_double(uintptr_t fn, std::span<const uint64_t> args) {
  if (args.size() > 8) throw std::invalid_argument("arm64 : plus de huit arguments");
  GuestRegs r;
  for (size_t i = 0; i < args.size(); ++i) r.x[i] = args[i];
  thread().enter(fn, r);
  double d;
  std::memcpy(&d, &r.v0[0], sizeof d);
  return d;
}

uint64_t thread_pointer() { return thread().tpidr_el0(); }
std::pair<uintptr_t, size_t> guest_stack() { return thread().stack(); }

void register_jni_va_function(uintptr_t fn, uintptr_t variadic, uint8_t method_arg, uint8_t va_arg) {
  VaFunctions& v = va_functions();
  std::lock_guard<std::mutex> guard(v.lock);
  Import im;
  im.host = fn;
  im.va = VaKind::kJni;
  im.format_arg = method_arg;
  im.va_arg = va_arg;
  v.by_address[fn] = im;
  im.variadic = true;
  v.by_address[variadic] = im;
}

void set_jni_signature(const char* (*signature)(uint64_t method)) {
  VaFunctions& v = va_functions();
  std::lock_guard<std::mutex> guard(v.lock);
  v.jni_signature = signature;
}

void install() {
  static const elf::AArch64Translator translator = [] {
    AddVectoredExceptionHandler(1, on_exception);
    bionic::set_guest_signals({&in_guest, &run_guest_handler, &guest_sp, &guest_return_address});
    elf::AArch64Translator t;
    t.run = &call;
    t.import = &import_symbol;
    t.tls_descriptor = tls_descriptor_code();
    t.code = &note_code;
    t.executable = &set_guest_code;
    t.is_code = &guest_code;
    t.hwcap = guest_hwcap();
    return t;
  }();
  elf::set_aarch64_translator(&translator);
}

}  // namespace aa::arm64
