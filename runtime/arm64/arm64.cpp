// See arm64.h.
#include "arm64/arm64.h"

#include "elf/elf_loader.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <dynarmic/interface/A64/a64.h>
#include <dynarmic/interface/A64/config.h>

namespace aa::arm64 {

namespace {

// The return address of a call from the host: SVC #0xFFFF, which stops the translator.
constexpr uint32_t kReturnSvc = 0xFFFF;
constexpr uint32_t kSvcReturn = 0xD4000001u | (kReturnSvc << 5);  // SVC #imm16: 0xD4000001 | imm16 << 5
constexpr size_t kStackSize = 8u << 20;                             // 8 MiB, a thread's default

// The sentinel's page, shared by every thread (read by the translator only).
uintptr_t sentinel() {
  static const uintptr_t at = [] {
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page) throw std::runtime_error("arm64 : page sentinelle impossible");
    std::memcpy(page, &kSvcReturn, 4);
    DWORD old;
    VirtualProtect(page, 4096, PAGE_READONLY, &old);
    return reinterpret_cast<uintptr_t>(page);
  }();
  return at;
}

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

// A thread's translator: guest memory is the host's (same addresses).
class Thread final : public Dynarmic::A64::UserCallbacks {
 public:
  Thread() {
    stack_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, kStackSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!stack_) throw std::runtime_error("arm64 : pile de l'invité impossible");
    Dynarmic::A64::UserConfig config;
    config.callbacks = this;
    config.tpidr_el0 = &tpidr_el0_;
    config.tpidrro_el0 = &tpidrro_el0_;
    config.enable_cycle_counting = false;
    jit_ = std::make_unique<Dynarmic::A64::Jit>(config);
  }
  ~Thread() override {
    jit_.reset();
    VirtualFree(stack_, 0, MEM_RELEASE);
  }

  uint64_t call(uintptr_t fn, std::span<const uint64_t> args) {
    if (args.size() > 8) throw std::invalid_argument("arm64 : plus de huit arguments");
    for (size_t i = 0; i < args.size(); ++i) jit_->SetRegister(i, args[i]);
    jit_->SetRegister(30, sentinel());                                   // LR: the sentinel
    jit_->SetSP((reinterpret_cast<uintptr_t>(stack_) + kStackSize) & ~uintptr_t(15));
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
    return jit_->GetRegister(0);
  }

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
  void CallSVC(std::uint32_t swi) override {
    if (swi == kReturnSvc) {
      returned_ = true;
    } else {
      fault_ = "arm64 : SVC #" + std::to_string(swi) + " non pris en charge";
    }
    jit_->HaltExecution();
  }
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

  std::unique_ptr<Dynarmic::A64::Jit> jit_;
  uint8_t* stack_ = nullptr;
  uint64_t tpidr_el0_ = 0, tpidrro_el0_ = 0;
  bool returned_ = false;
  std::optional<std::string> fault_;
};

Thread& thread() {
  thread_local Thread t;
  return t;
}

}  // namespace

uint64_t call(uintptr_t fn, std::span<const uint64_t> args) { return thread().call(fn, args); }

void install() { elf::set_aarch64_runner(&call); }

}  // namespace aa::arm64
