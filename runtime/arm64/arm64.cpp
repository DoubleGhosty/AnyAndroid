// See arm64.h.
#include "arm64/arm64.h"

#include "elf/elf_loader.h"
#include "elf/elf_tls.h"

#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <dynarmic/interface/A64/a64.h>
#include <dynarmic/interface/A64/config.h>

extern "C" __attribute__((sysv_abi)) void aa_arm64_host_call(void* call);
extern "C" void aa_arm64_guest_entry();

namespace aa::arm64 {

namespace {

// The return address of a call from the host: SVC #0xFFFF, which stops the translator.
constexpr uint32_t kReturnSvc = 0xFFFF;
constexpr uint32_t kSvcReturn = 0xD4000001u | (kReturnSvc << 5);  // SVC #imm16: 0xD4000001 | imm16 << 5
// An import: SVC #1, then the entry's index in the word after the RET that follows.
constexpr uint32_t kImportSvc = 1;
// R_AARCH64_TLSDESC's resolver: SVC #2 then RET.
constexpr uint32_t kTlsDescriptorSvc = 2;
constexpr uint32_t kRet = 0xD65F03C0u;
constexpr size_t kStackSize = 8u << 20;  // 8 MiB, a thread's default
// Room kept above the guest's first frame: an import copies a few words beyond the guest's SP as
// its possible stack arguments.
constexpr size_t kStackTopRoom = 256;
// Stack words passed to a host function beyond X6 and X7 (its arguments past the eighth integer
// one); the signature of an import is not known, a callee reads only what it takes.
constexpr size_t kExtraStackWords = 8;

// --- Imports --------------------------------------------------------------------------------------

// How an import takes a va_list (AAPCS64's then, System V's for the host): the indexes of the
// format and of the va_list among its arguments.
enum class VaKind : uint8_t { kNone, kPrintf, kWidePrintf, kScanf };
struct Import {
  uintptr_t host = 0;
  VaKind va = VaKind::kNone;
  uint8_t format_arg = 0, va_arg = 0;
  std::string name;
};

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
};

struct Imports {
  std::mutex lock;
  std::vector<Import> entries;
  std::unordered_map<uintptr_t, uintptr_t> trampolines;  // host function -> trampoline
  uint8_t* chunk = nullptr;
  size_t used = 0, size = 0;
};
Imports& imports() {
  static Imports* i = new Imports();  // used by threads until the process ends
  return *i;
}

// Whether `address` is code of the host (or of an x86_64 library): an executable page.
bool host_code(uintptr_t address) {
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
  return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// The address AArch64 code uses for the host's symbol `name` at `host`: a trampoline for a
// function, the object itself for data.
uintptr_t import_symbol(uintptr_t host, std::string_view name) {
  if (!host_code(host)) return host;
  Imports& im = imports();
  std::lock_guard<std::mutex> guard(im.lock);
  if (auto it = im.trampolines.find(host); it != im.trampolines.end()) return it->second;
  Import entry;
  entry.host = host;
  entry.name = std::string(name);
  for (const VaFunction& f : kVaFunctions) {
    if (f.name == name) {
      entry.va = f.kind;
      entry.format_arg = f.format_arg;
      entry.va_arg = f.va_arg;
    }
  }
  if (im.used + 16 > im.size) {
    constexpr size_t kChunk = 64 * 1024;
    im.chunk = static_cast<uint8_t*>(VirtualAlloc(nullptr, kChunk, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!im.chunk) throw std::runtime_error("arm64 : mémoire des trampolines impossible");
    im.used = 0;
    im.size = kChunk;
  }
  uint8_t* t = im.chunk + im.used;
  im.used += 16;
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

  void integer() {
    uint64_t v;
    if (a_.gr_offs < 0) {
      std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a_.gr_top + int64_t(a_.gr_offs))), 8);
      a_.gr_offs += 8;
    } else {
      std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a_.stack)), 8);
      a_.stack += 8;
    }
    slots_.push_back(v);
  }
  void floating() {
    uint64_t v;
    if (a_.vr_offs < 0) {
      std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a_.vr_top + int64_t(a_.vr_offs))), 8);
      a_.vr_offs += 16;
    } else {
      std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(a_.stack)), 8);
      a_.stack += 8;
    }
    slots_.push_back(v);
  }
  // long double: binary128 on both (a whole vector register; 16-byte aligned in memory).
  void quad() {
    uint64_t v[2];
    if (a_.vr_offs < 0) {
      std::memcpy(v, reinterpret_cast<const void*>(uintptr_t(a_.vr_top + int64_t(a_.vr_offs))), 16);
      a_.vr_offs += 16;
    } else {
      a_.stack = (a_.stack + 15) & ~uint64_t(15);
      std::memcpy(v, reinterpret_cast<const void*>(uintptr_t(a_.stack)), 16);
      a_.stack += 16;
    }
    if (slots_.size() % 2) slots_.push_back(0);  // the overflow area starts 16-byte aligned
    slots_.push_back(v[0]);
    slots_.push_back(v[1]);
  }

  // The arguments a printf format consumes, in order (bionic's vfprintf: flags, `*` width and
  // precision, length modifiers, conversions; `%n$` positions are not supported).
  template <typename Char>
  void printf_format(const Char* f) {
    while (*f) {
      if (*f++ != '%') continue;
      if (*f == '%') {
        ++f;
        continue;
      }
      bool quad_length = false;
      for (;; ++f) {
        Char c = *f;
        if (c == '*') {
          integer();
        } else if (c == 'L') {
          quad_length = true;
        } else if (!(c == '-' || c == '+' || c == ' ' || c == '#' || c == '0' || c == '\'' || c == '.' ||
                     (c >= '1' && c <= '9') || c == 'h' || c == 'l' || c == 'j' || c == 'z' || c == 't' ||
                     c == 'q')) {
          break;
        }
      }
      Char c = *f;
      if (!c) break;
      ++f;
      if (c == 'f' || c == 'F' || c == 'e' || c == 'E' || c == 'g' || c == 'G' || c == 'a' || c == 'A') {
        if (quad_length) quad(); else floating();
      } else if (c != 'm') {
        integer();
      }
    }
  }
  // scanf: one pointer per conversion not suppressed by `*`.
  void scanf_format(const char* f) {
    while (*f) {
      if (*f++ != '%') continue;
      if (*f == '%') {
        ++f;
        continue;
      }
      bool suppressed = *f == '*';
      while (*f && !((*f >= 'a' && *f <= 'z' && *f != 'h' && *f != 'l' && *f != 'j' && *f != 'z' && *f != 't' &&
                      *f != 'q' && *f != 'm') || (*f >= 'A' && *f <= 'Z' && *f != 'L') || *f == '[')) {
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
  A64VaList a_;
  std::vector<uint64_t> slots_;
  SysvVaList sysv_{};
};

// See host_call.S.
struct HostCall {
  uint64_t fn;
  uint64_t gpr[6];
  uint64_t pad;
  uint64_t xmm[8][2];
  const uint64_t* stack;
  uint64_t count;
  uint64_t rax, rdx;
  uint64_t xmm0[2], xmm1[2];
};
static_assert(offsetof(HostCall, xmm) == 64 && offsetof(HostCall, stack) == 192 && offsetof(HostCall, rax) == 208 &&
              offsetof(HostCall, xmm0) == 224 && sizeof(HostCall) == 256);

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
template <typename T>
void store(uint64_t at, T v) {
  std::memcpy(reinterpret_cast<void*>(uintptr_t(at)), &v, sizeof v);
}

// The guest's registers at a call (from the host) and its results.
struct GuestRegs {
  uint64_t x[8] = {};
  Dynarmic::A64::Vector v[8] = {};
  const uint64_t* stack = nullptr;  // words passed on the guest's stack
  size_t stack_words = 0;
  uint64_t x0 = 0, x1 = 0;
  Dynarmic::A64::Vector v0 = {}, v1 = {};
};

class Thread;

// One translator of a thread, for one nesting level (guest -> host -> guest runs the inner call
// on the next level: a Jit is not re-entrant). Guest memory is the host's, at the same addresses.
class Translator final : public Dynarmic::A64::UserCallbacks {
 public:
  explicit Translator(Thread& thread, uint64_t* tpidr_el0);
  ~Translator() override = default;

  // Runs `fn` from `sp` until it returns to the sentinel.
  void run(uintptr_t fn, uint64_t sp, GuestRegs& r);
  uint64_t sp() const { return jit_->GetSP(); }

  // Memory: the host's, at the same address.
  std::optional<std::uint32_t> MemoryReadCode(Dynarmic::A64::VAddr vaddr) override { return load<uint32_t>(vaddr); }
  std::uint8_t MemoryRead8(Dynarmic::A64::VAddr vaddr) override { return load<uint8_t>(vaddr); }
  std::uint16_t MemoryRead16(Dynarmic::A64::VAddr vaddr) override { return load<uint16_t>(vaddr); }
  std::uint32_t MemoryRead32(Dynarmic::A64::VAddr vaddr) override { return load<uint32_t>(vaddr); }
  std::uint64_t MemoryRead64(Dynarmic::A64::VAddr vaddr) override { return load<uint64_t>(vaddr); }
  Dynarmic::A64::Vector MemoryRead128(Dynarmic::A64::VAddr vaddr) override {
    return {load<uint64_t>(vaddr), load<uint64_t>(vaddr + 8)};
  }
  void MemoryWrite8(Dynarmic::A64::VAddr vaddr, std::uint8_t value) override { store(vaddr, value); }
  void MemoryWrite16(Dynarmic::A64::VAddr vaddr, std::uint16_t value) override { store(vaddr, value); }
  void MemoryWrite32(Dynarmic::A64::VAddr vaddr, std::uint32_t value) override { store(vaddr, value); }
  void MemoryWrite64(Dynarmic::A64::VAddr vaddr, std::uint64_t value) override { store(vaddr, value); }
  void MemoryWrite128(Dynarmic::A64::VAddr vaddr, Dynarmic::A64::Vector value) override {
    store(vaddr, value[0]);
    store(vaddr + 8, value[1]);
  }

  void InterpreterFallback(Dynarmic::A64::VAddr pc, size_t) override {
    fault_ = "arm64 : instruction non traduite à 0x" + hex(pc);
    jit_->HaltExecution();
  }
  void CallSVC(std::uint32_t swi) override;
  void ExceptionRaised(Dynarmic::A64::VAddr pc, Dynarmic::A64::Exception exception) override {
    fault_ = "arm64 : exception " + std::to_string(int(exception)) + " à 0x" + hex(pc);
    jit_->HaltExecution();
  }
  void AddTicks(std::uint64_t) override {}
  std::uint64_t GetTicksRemaining() override { return 1u << 20; }
  std::uint64_t GetCNTPCT() override {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return uint64_t(now.QuadPart);
  }

 private:
  static std::string hex(uint64_t v) {
    char buf[20];
    std::snprintf(buf, sizeof buf, "%llx", static_cast<unsigned long long>(v));
    return buf;
  }
  void call_host(const Import& im);
  void tls_descriptor();

  Thread& thread_;
  uint64_t* tpidr_el0_;
  uint64_t tpidrro_el0_ = 0;
  std::unique_ptr<Dynarmic::A64::Jit> jit_;
  bool returned_ = false;
  std::optional<std::string> fault_;
};

// A thread's guest state: its stack, its thread pointer block (bionic's TLS slots for arm64:
// TPIDR_EL0 points to them, the stack guard at slot 5, [TPIDR_EL0 + 40]), its translators.
class Thread {
 public:
  Thread() {
    stack_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, kStackSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!stack_) throw std::runtime_error("arm64 : pile de l'invité impossible");
    slots_[kSlotThreadId] = reinterpret_cast<uintptr_t>(this);
    slots_[kSlotStackGuard] = elf::stack_guard();
    tpidr_el0_ = reinterpret_cast<uintptr_t>(slots_);
  }
  ~Thread() {
    translators_.clear();
    VirtualFree(stack_, 0, MEM_RELEASE);
  }

  // Calls `fn` on the next level: below the guest frames of the levels running (their SP), or
  // from the top of the stack. Stack arguments are copied at the new SP.
  void enter(uintptr_t fn, GuestRegs& r) {
    if (depth_ == translators_.size()) translators_.push_back(std::make_unique<Translator>(*this, &tpidr_el0_));
    uint64_t top = depth_ ? translators_[depth_ - 1]->sp() : reinterpret_cast<uintptr_t>(stack_) + kStackSize;
    uint64_t sp = (top - kStackTopRoom - r.stack_words * 8) & ~uint64_t(15);
    if (sp < reinterpret_cast<uintptr_t>(stack_) + 64 * 1024) throw std::runtime_error("arm64 : pile de l'invité épuisée");
    if (r.stack_words) std::memcpy(reinterpret_cast<void*>(uintptr_t(sp)), r.stack, r.stack_words * 8);
    Translator& t = *translators_[depth_];
    ++depth_;
    try {
      t.run(fn, sp, r);
    } catch (...) {
      --depth_;
      throw;
    }
    --depth_;
  }
  uint64_t tpidr_el0() const { return tpidr_el0_; }

 private:
  static constexpr size_t kSlotThreadId = 1, kSlotStackGuard = 5;  // tls_defines.h, arm64

  uint8_t* stack_ = nullptr;
  alignas(16) uint64_t slots_[16] = {};
  uint64_t tpidr_el0_ = 0;
  std::vector<std::unique_ptr<Translator>> translators_;
  size_t depth_ = 0;
};

Thread& thread() {
  thread_local Thread t;
  return t;
}

Translator::Translator(Thread& thread, uint64_t* tpidr_el0) : thread_(thread), tpidr_el0_(tpidr_el0) {
  Dynarmic::A64::UserConfig config;
  config.callbacks = this;
  config.tpidr_el0 = tpidr_el0_;
  config.tpidrro_el0 = &tpidrro_el0_;
  config.enable_cycle_counting = false;
  jit_ = std::make_unique<Dynarmic::A64::Jit>(config);
}

void Translator::run(uintptr_t fn, uint64_t sp, GuestRegs& r) {
  for (size_t i = 0; i < 8; ++i) jit_->SetRegister(i, r.x[i]);
  for (size_t i = 0; i < 8; ++i) jit_->SetVector(i, r.v[i]);
  jit_->SetRegister(30, sentinel());  // LR: the sentinel
  jit_->SetSP(sp);
  jit_->SetPC(fn);
  returned_ = false;
  while (!returned_) {
    jit_->Run();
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
// results back (RAX, RDX to X0, X1; XMM0, XMM1 to V0, V1). A va_list argument is converted.
void Translator::call_host(const Import& im) {
  HostCall c{};
  c.fn = im.host;
  uint64_t x[8];
  for (size_t i = 0; i < 8; ++i) x[i] = jit_->GetRegister(i);
  for (size_t i = 0; i < 6; ++i) c.gpr[i] = x[i];
  for (size_t i = 0; i < 8; ++i) {
    Dynarmic::A64::Vector v = jit_->GetVector(i);
    c.xmm[i][0] = v[0];
    c.xmm[i][1] = v[1];
  }
  uint64_t stack[2 + kExtraStackWords];
  stack[0] = x[6];
  stack[1] = x[7];
  std::memcpy(stack + 2, reinterpret_cast<const void*>(uintptr_t(jit_->GetSP())), kExtraStackWords * 8);
  std::optional<VaConverter> va;
  if (im.va != VaKind::kNone) {
    // Both indexes are below 6 for every function of kVaFunctions: registers.
    va.emplace(x[im.va_arg]);
    if (im.va == VaKind::kPrintf) va->printf_format(reinterpret_cast<const char*>(uintptr_t(x[im.format_arg])));
    if (im.va == VaKind::kWidePrintf) va->printf_format(reinterpret_cast<const char32_t*>(uintptr_t(x[im.format_arg])));
    if (im.va == VaKind::kScanf) va->scanf_format(reinterpret_cast<const char*>(uintptr_t(x[im.format_arg])));
    c.gpr[im.va_arg] = reinterpret_cast<uintptr_t>(va->list());
  }
  c.stack = stack;
  c.count = 2 + kExtraStackWords;
  aa_arm64_host_call(&c);
  jit_->SetRegister(0, c.rax);
  jit_->SetRegister(1, c.rdx);
  jit_->SetVector(0, {c.xmm0[0], c.xmm0[1]});
  jit_->SetVector(1, {c.xmm1[0], c.xmm1[1]});
}

// --- Host -> guest --------------------------------------------------------------------------------

// The AArch64 code of the loaded libraries: the host calling into it faults (its pages are not
// executable), and the fault is turned into a call of the translator.
struct CodeRanges {
  std::mutex lock;
  std::vector<std::pair<uintptr_t, uintptr_t>> ranges;
};
CodeRanges& code_ranges() {
  static CodeRanges* r = new CodeRanges();
  return *r;
}
bool guest_code(uintptr_t address) {
  CodeRanges& c = code_ranges();
  std::lock_guard<std::mutex> guard(c.lock);
  for (const auto& [from, to] : c.ranges) {
    if (address >= from && address < to) return true;
  }
  return false;
}
void note_code(uintptr_t begin, uintptr_t end, bool added) {
  CodeRanges& c = code_ranges();
  std::lock_guard<std::mutex> guard(c.lock);
  if (added) {
    c.ranges.emplace_back(begin, end);
  } else {
    std::erase(c.ranges, std::pair<uintptr_t, uintptr_t>(begin, end));
  }
}

// A host function called an AArch64 function as System V code: an execute fault at the function's
// own address. The fault resumes in aa_arm64_guest_entry (host_call.S), the function in R11.
LONG CALLBACK on_guest_call(EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD* r = e->ExceptionRecord;
  if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
  const uintptr_t rip = uintptr_t(e->ContextRecord->Rip);
  if (r->ExceptionInformation[0] != 8 || uintptr_t(r->ExceptionInformation[1]) != rip || !guest_code(rip)) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  e->ContextRecord->R11 = rip;
  e->ContextRecord->Rip = reinterpret_cast<uintptr_t>(&aa_arm64_guest_entry);
  return EXCEPTION_CONTINUE_EXECUTION;
}

}  // namespace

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
    std::fprintf(stderr, "[AnyAndroid] code AArch64 appelé par l'hôte : %s\n", e.what());
    std::fflush(stderr);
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

void install() {
  static const elf::AArch64Translator translator = [] {
    AddVectoredExceptionHandler(1, on_guest_call);
    elf::AArch64Translator t;
    t.run = &call;
    t.import = &import_symbol;
    t.tls_descriptor = tls_descriptor_code();
    t.code = &note_code;
    return t;
  }();
  elf::set_aarch64_translator(&translator);
}

}  // namespace aa::arm64
