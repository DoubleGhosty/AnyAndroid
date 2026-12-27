// <unwind.h> and <execinfo.h>: the unwinder that Android 17's libc.so exports (LLVM's libunwind, whose behavior is
// followed) for the ELF libraries of the process, x86_64 or AArch64 (run by the translator, runtime/arm64). The call
// frames are found through .eh_frame_hdr (Linux Standard Base, "Exception Frames"; DWARF 5, 6.4) and C++ exceptions
// go through the two phases of the Itanium C++ ABI: the personality routines are the libraries' own.
//
// The stack of native code ends where a function without unwind information called it: the host's code (a JNI call,
// a thread's start, a callback of qsort), as at the first frame of a thread on Android.
//
// A function that captures or changes the caller's registers has an entry in assembly, below for x86_64 and in
// arm64/guest_abi.cpp for AArch64: it stores the registers its caller will find, calls the C++ function with their
// address, then loads them all back. The function changes them to return a value or to jump to a landing pad.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "bionic/internal.h"
#include "elf/elf_loader.h"

namespace aa::bionic {

namespace {

enum Reason : int { kNoReason = 0, kForeignCaught = 1, kPhase2Error = 2, kPhase1Error = 3, kEndOfStack = 5, kHandlerFound = 6,
                    kInstallContext = 7, kContinue = 8 };
enum Action : int { kSearch = 1, kCleanup = 2, kHandlerFrame = 4, kForce = 8, kAtEndOfStack = 16 };

// _Unwind_Exception.
struct Exception {
  uint64_t type;
  void(AA_SYSV* cleanup)(int reason, Exception*);
  uintptr_t stop, handler;  // private_1: the stop function of a forced unwinding; private_2: its argument, or the handler's SP
};

// Registers by slot. x86_64: DWARF's numbers, 0-15, then the return address (7: RSP). AArch64: X0-X30, SP, PC, D8-D15.
constexpr int kSlots = 41;
struct Machine {
  int sp, pc, return_address;  // slots; the last where a frame's caller is found
  int slot(uint64_t dwarf) const {
    if (pc == 16) return dwarf <= 16 ? int(dwarf) : -1;
    if (dwarf <= 32) return int(dwarf);
    return dwarf >= 72 && dwarf < 80 ? int(dwarf) - 72 + 33 : -1;
  }
};
constexpr Machine kX86{7, 16, 16}, kArm{31, 32, 30};

// --- .eh_frame ------------------------------------------------------------------------------------------------

class Reader {
 public:
  explicit Reader(uintptr_t at) : at_(at) {}
  uintptr_t at() const { return at_; }
  void to(uintptr_t at) { at_ = at; }
  template <typename T>
  T take() {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(at_), sizeof v);
    at_ += sizeof v;
    return v;
  }
  uint64_t uleb() {
    uint64_t v = 0;
    for (int shift = 0;; shift += 7) {
      const uint8_t b = take<uint8_t>();
      if (shift < 64) v |= uint64_t(b & 0x7f) << shift;
      if (!(b & 0x80)) return v;
    }
  }
  int64_t sleb() {
    uint64_t v = 0;
    for (int shift = 0;;) {
      const uint8_t b = take<uint8_t>();
      if (shift < 64) v |= uint64_t(b & 0x7f) << shift;
      shift += 7;
      if (!(b & 0x80)) return int64_t(shift < 64 && (b & 0x40) ? v | ~uint64_t(0) << shift : v);
    }
  }
  // A pointer in one of the DW_EH_PE_* encodings; `data` for DW_EH_PE_datarel.
  uint64_t encoded(uint8_t encoding, uint64_t data = 0) {
    const uint64_t start = at_;
    uint64_t v;
    switch (encoding & 0x0f) {
      case 0x01: v = uleb(); break;
      case 0x02: v = take<uint16_t>(); break;
      case 0x03: v = take<uint32_t>(); break;
      case 0x09: v = uint64_t(sleb()); break;
      case 0x0a: v = uint64_t(int64_t(take<int16_t>())); break;
      case 0x0b: v = uint64_t(int64_t(take<int32_t>())); break;
      default: v = take<uint64_t>(); break;  // absptr, udata8, sdata8
    }
    switch (encoding & 0x70) {
      case 0x10: v += start; break;
      case 0x30: v += data; break;
      default: break;
    }
    if (encoding & 0x80) std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(v)), sizeof v);
    return v;
  }

 private:
  uintptr_t at_;
};

// A function's description: its FDE with what its CIE says.
struct Function {
  uint64_t start = 0, end = 0, personality = 0, lsda = 0;
  uintptr_t fde = 0;
  uint64_t cie_program = 0, cie_end = 0, program = 0, program_end = 0;
  uint64_t code_align = 1;
  int64_t data_align = 1;
  uint64_t return_register = 0;
  uint8_t encoding = 0;  // of the FDE's pointers
  bool signal = false;
};
// The length at the start of an entry; the entry's end, 0 at the section's terminator.
uintptr_t entry_end(Reader& r) {
  const uint32_t length = r.take<uint32_t>();
  if (!length) return 0;
  const uint64_t whole = length == 0xffffffff ? r.take<uint64_t>() : length;
  return r.at() + uintptr_t(whole);
}
bool parse_cie(uintptr_t at, Function& f, uint8_t& lsda_encoding, bool& augmented) {
  Reader r(at);
  f.cie_end = entry_end(r);
  if (!f.cie_end || r.take<uint32_t>() != 0) return false;
  const uint8_t version = r.take<uint8_t>();
  if (version != 1 && version != 3) return false;
  const char* augmentation = reinterpret_cast<const char*>(r.at());
  r.to(r.at() + std::strlen(augmentation) + 1);
  f.code_align = r.uleb();
  f.data_align = r.sleb();
  f.return_register = version == 1 ? r.take<uint8_t>() : r.uleb();
  lsda_encoding = 0xff;
  augmented = *augmentation == 'z';
  if (augmented) {
    const uint64_t length = r.uleb();
    const uintptr_t program = r.at() + uintptr_t(length);
    for (const char* c = augmentation + 1; *c; ++c) {
      switch (*c) {
        case 'P': {
          const uint8_t encoding = r.take<uint8_t>();
          f.personality = r.encoded(encoding);
          break;
        }
        case 'L': lsda_encoding = r.take<uint8_t>(); break;
        case 'R': f.encoding = r.take<uint8_t>(); break;
        case 'S': f.signal = true; break;
        default: break;  // 'B', 'G': the key of signed return addresses, memory tagging
      }
    }
    r.to(program);
  }
  f.cie_program = r.at();
  return true;
}
std::optional<Function> parse_fde(uintptr_t at) {
  Reader r(at);
  Function f;
  f.fde = at;
  f.program_end = entry_end(r);
  if (!f.program_end) return std::nullopt;
  const uintptr_t id = r.at();
  const uint32_t back = r.take<uint32_t>();
  uint8_t lsda_encoding = 0xff;
  bool augmented = false;
  if (!back || !parse_cie(id - back, f, lsda_encoding, augmented)) return std::nullopt;
  f.start = r.encoded(f.encoding);
  f.end = f.start + r.encoded(f.encoding & 0x0f);
  if (augmented) {
    const uint64_t length = r.uleb();
    const uintptr_t program = r.at() + uintptr_t(length);
    if (lsda_encoding != 0xff) {
      Reader peek = r;
      if (peek.encoded(lsda_encoding & 0x0f)) f.lsda = r.encoded(lsda_encoding);  // zero: no table
    }
    r.to(program);
  }
  f.program = r.at();
  return f;
}

std::mutex g_registered_lock;
std::vector<Function>& registered() {  // __register_frame
  static auto* v = new std::vector<Function>();
  return *v;
}

// The function of an ELF library at `pc`, through the library's .eh_frame_hdr.
std::optional<Function> function_in(uintptr_t header, uint64_t pc) {
  Reader r(header);
  if (r.take<uint8_t>() != 1) return std::nullopt;
  const uint8_t frame_encoding = r.take<uint8_t>(), count_encoding = r.take<uint8_t>(), table_encoding = r.take<uint8_t>();
  const uint64_t frames = r.encoded(frame_encoding, header);
  if (table_encoding == 0x3b && count_encoding != 0xff) {  // sorted pairs of offsets from the header
    const uint64_t count = r.encoded(count_encoding, header);
    struct Pair {
      int32_t start, fde;
    };
    const Pair* table = reinterpret_cast<const Pair*>(r.at());
    const auto offset = int64_t(pc - header);
    const Pair* after = std::upper_bound(table, table + count, offset, [](int64_t at, const Pair& p) { return at < p.start; });
    if (after == table) return std::nullopt;
    auto f = parse_fde(header + uintptr_t(intptr_t(after[-1].fde)));
    return f && pc >= f->start && pc < f->end ? f : std::nullopt;
  }
  for (uintptr_t at = uintptr_t(frames);;) {
    Reader entry(at);
    const uintptr_t end = entry_end(entry);
    if (!end) return std::nullopt;
    if (entry.take<uint32_t>() != 0) {
      if (auto f = parse_fde(at); f && pc >= f->start && pc < f->end) return f;
    }
    at = end;
  }
}
struct Phdr {
  uint32_t type, flags;
  uint64_t offset, vaddr, paddr, filesz, memsz, align;
};
std::optional<Function> function_at(uint64_t pc) {
  if (!pc) return std::nullopt;
  uintptr_t header = 0;
  under_lock([&] {
    elf::Linker* l = process().linker;
    const elf::Library* lib = l ? l->library_at(uintptr_t(pc)) : nullptr;
    if (!lib) return 0;
    const Phdr* p = static_cast<const Phdr*>(lib->phdrs());
    for (int i = 0; i < lib->phnum(); ++i) {
      if (p[i].type == 0x6474e550) header = lib->base() + uintptr_t(p[i].vaddr);  // PT_GNU_EH_FRAME
    }
    return 0;
  });
  if (header) return function_in(header, pc);
  std::lock_guard<std::mutex> guard(g_registered_lock);
  for (const Function& f : registered()) {
    if (pc >= f.start && pc < f.end) return f;
  }
  return std::nullopt;
}

// --- a frame ------------------------------------------------------------------------------------------------------

struct Rule {
  enum Kind { kSame, kUndefined, kOffset, kValueOffset, kRegister, kExpression, kValueExpression } kind = kSame;
  int64_t value = 0;
  uintptr_t expression = 0;
};
struct Row {
  std::array<Rule, kSlots> rules;
  uint64_t cfa_register = 0;
  int64_t cfa_offset = 0;
  uintptr_t cfa_expression = 0;
};

[[noreturn]] void bad(const char* what, uint64_t value) {
  char text[96];
  std::snprintf(text, sizeof text, "libunwind: %s 0x%llx", what, static_cast<unsigned long long>(value));
  fatal(text);
}

// _Unwind_Context: the registers of a frame, at the instruction after its call.
class Cursor {
 public:
  Cursor(const Machine& machine, const uint64_t* registers) : machine_(machine) {
    std::copy_n(registers, machine.pc == 16 ? 17 : kSlots, r_.begin());
    find();
  }
  bool known() const { return function_.has_value(); }
  const Function& function() const { return *function_; }
  uint64_t pc() const { return r_[size_t(machine_.pc)]; }
  uint64_t sp() const { return r_[size_t(machine_.sp)]; }
  const std::array<uint64_t, kSlots>& registers() const { return r_; }
  uint64_t get(uint64_t dwarf) const {
    const int slot = machine_.slot(dwarf);
    if (slot < 0) bad("unsupported register", dwarf);
    return r_[size_t(slot)];
  }
  void set(uint64_t dwarf, uint64_t value) {
    const int slot = machine_.slot(dwarf);
    if (slot < 0) bad("unsupported register", dwarf);
    r_[size_t(slot)] = value;
  }
  // The arguments pushed for the call that is left are dropped (DW_CFA_GNU_args_size).
  void jump(uint64_t pc) {
    if (function_) {
      run(limit());
      r_[size_t(machine_.sp)] += args_size_;
    }
    r_[size_t(machine_.pc)] = pc;
    function_ = function_at(pc);
    called_ = false;
  }
  // To the caller's frame; false at the end of the stack.
  bool step() {
    if (!function_) return false;
    const Row row = run(limit());
    const uint64_t cfa = row.cfa_expression ? evaluate(row.cfa_expression, std::nullopt)
                                            : get(row.cfa_register) + uint64_t(row.cfa_offset);
    std::array<uint64_t, kSlots> next = r_;
    for (size_t i = 0; i < kSlots; ++i) {
      const Rule& rule = row.rules[i];
      switch (rule.kind) {
        case Rule::kSame: break;
        case Rule::kUndefined: next[i] = 0; break;
        case Rule::kOffset: next[i] = load(cfa + uint64_t(rule.value)); break;
        case Rule::kValueOffset: next[i] = cfa + uint64_t(rule.value); break;
        case Rule::kRegister: next[i] = get(uint64_t(rule.value)); break;
        case Rule::kExpression: next[i] = load(evaluate(rule.expression, cfa)); break;
        case Rule::kValueExpression: next[i] = evaluate(rule.expression, cfa); break;
      }
    }
    if (row.rules[size_t(machine_.sp)].kind == Rule::kSame) next[size_t(machine_.sp)] = cfa;
    const uint64_t caller = next[size_t(machine_.return_address)];
    if (!caller || (caller == pc() && next[size_t(machine_.sp)] == sp())) return false;
    called_ = !function_->signal;
    next[size_t(machine_.pc)] = caller;
    r_ = next;
    find();
    return true;
  }

 private:
  static uint64_t load(uint64_t at) {
    uint64_t v;
    std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(at)), sizeof v);
    return v;
  }
  // A return address may be past its function's end, when it called a function that never returns.
  uint64_t limit() const { return pc() - (called_ ? 1 : 0); }
  void find() { function_ = function_at(limit()); }

  // The row of the function's table at `at`.
  Row run(uint64_t at) {
    Row initial, row;
    args_size_ = 0;
    std::vector<Row> remembered;
    uint64_t location = function_->start;
    program(function_->cie_program, function_->cie_end, UINT64_MAX, location, row, initial, remembered);
    initial = row;
    location = function_->start;
    program(function_->program, function_->program_end, at, location, row, initial, remembered);
    return row;
  }
  void program(uint64_t begin, uint64_t end, uint64_t at, uint64_t& location, Row& row, const Row& initial, std::vector<Row>& remembered) {
    Reader r{uintptr_t(begin)};
    const auto data = [&](int64_t v) { return v * function_->data_align; };
    const auto rule = [&](uint64_t dwarf, Rule value) {
      if (const int slot = machine_.slot(dwarf); slot >= 0) row.rules[size_t(slot)] = value;
    };
    const auto restore = [&](uint64_t dwarf) {
      if (const int slot = machine_.slot(dwarf); slot >= 0) row.rules[size_t(slot)] = initial.rules[size_t(slot)];
    };
    const auto block = [&] {  // an expression, kept by its address
      const uintptr_t start = r.at();
      const uint64_t length = r.uleb();
      r.to(r.at() + uintptr_t(length));
      return start;
    };
    while (r.at() < end) {
      const uint8_t op = r.take<uint8_t>();
      const uint8_t low = op & 0x3f;
      const auto advance = [&](uint64_t delta) { location += delta * function_->code_align; };
      if (op >> 6 == 1) {
        advance(low);
      } else if (op >> 6 == 2) {
        rule(low, {Rule::kOffset, data(int64_t(r.uleb()))});
      } else if (op >> 6 == 3) {
        restore(low);
      } else {
        switch (op) {
          case 0x00: case 0x2d: break;  // nop; AArch64's signed return addresses, a feature the translated processor lacks
          case 0x01: location = r.encoded(function_->encoding); break;
          case 0x02: advance(r.take<uint8_t>()); break;
          case 0x03: advance(r.take<uint16_t>()); break;
          case 0x04: advance(r.take<uint32_t>()); break;
          case 0x05: { const uint64_t n = r.uleb(); rule(n, {Rule::kOffset, data(int64_t(r.uleb()))}); break; }
          case 0x06: restore(r.uleb()); break;
          case 0x07: rule(r.uleb(), {Rule::kUndefined}); break;
          case 0x08: rule(r.uleb(), {Rule::kSame}); break;
          case 0x09: { const uint64_t n = r.uleb(); rule(n, {Rule::kRegister, int64_t(r.uleb())}); break; }
          case 0x0a: remembered.push_back(row); break;
          case 0x0b:
            if (remembered.empty()) bad("DW_CFA_restore_state without a state at", r.at());
            row = remembered.back(), remembered.pop_back();
            break;
          case 0x0c: row.cfa_register = r.uleb(), row.cfa_offset = int64_t(r.uleb()), row.cfa_expression = 0; break;
          case 0x0d: row.cfa_register = r.uleb(); break;
          case 0x0e: row.cfa_offset = int64_t(r.uleb()); break;
          case 0x0f: row.cfa_expression = block(); break;
          case 0x10: { const uint64_t n = r.uleb(); rule(n, {Rule::kExpression, 0, block()}); break; }
          case 0x11: { const uint64_t n = r.uleb(); rule(n, {Rule::kOffset, data(r.sleb())}); break; }
          case 0x12: row.cfa_register = r.uleb(), row.cfa_offset = data(r.sleb()), row.cfa_expression = 0; break;
          case 0x13: row.cfa_offset = data(r.sleb()); break;
          case 0x14: { const uint64_t n = r.uleb(); rule(n, {Rule::kValueOffset, data(int64_t(r.uleb()))}); break; }
          case 0x15: { const uint64_t n = r.uleb(); rule(n, {Rule::kValueOffset, data(r.sleb())}); break; }
          case 0x16: { const uint64_t n = r.uleb(); rule(n, {Rule::kValueExpression, 0, block()}); break; }
          case 0x2e: args_size_ = r.uleb(); break;
          case 0x2f: { const uint64_t n = r.uleb(); rule(n, {Rule::kOffset, -data(int64_t(r.uleb()))}); break; }
          default: bad("unknown CFA opcode", op);
        }
      }
      if (location > at) return;
    }
  }

  // A DWARF expression (its length first) on this frame's registers, `first` on its stack.
  uint64_t evaluate(uintptr_t at, std::optional<uint64_t> first) const {
    Reader r(at);
    const uint64_t length = r.uleb();
    const uintptr_t end = r.at() + uintptr_t(length);
    std::vector<uint64_t> stack;
    if (first) stack.push_back(*first);
    const auto pop = [&] {
      if (stack.empty()) bad("empty stack of a DWARF expression at", r.at());
      const uint64_t v = stack.back();
      stack.pop_back();
      return v;
    };
    while (r.at() < end) {
      const uint8_t op = r.take<uint8_t>();
      if (op >= 0x30 && op <= 0x4f) { stack.push_back(op - 0x30u); continue; }
      if (op >= 0x50 && op <= 0x6f) { stack.push_back(get(op - 0x50u)); continue; }
      if (op >= 0x70 && op <= 0x8f) { stack.push_back(get(op - 0x70u) + uint64_t(r.sleb())); continue; }
      switch (op) {
        case 0x03: case 0x0e: case 0x0f: stack.push_back(r.take<uint64_t>()); break;
        case 0x06: stack.push_back(load(pop())); break;
        case 0x08: stack.push_back(r.take<uint8_t>()); break;
        case 0x09: stack.push_back(uint64_t(int64_t(r.take<int8_t>()))); break;
        case 0x0a: stack.push_back(r.take<uint16_t>()); break;
        case 0x0b: stack.push_back(uint64_t(int64_t(r.take<int16_t>()))); break;
        case 0x0c: stack.push_back(r.take<uint32_t>()); break;
        case 0x0d: stack.push_back(uint64_t(int64_t(r.take<int32_t>()))); break;
        case 0x10: stack.push_back(r.uleb()); break;
        case 0x11: stack.push_back(uint64_t(r.sleb())); break;
        case 0x12: { const uint64_t v = pop(); stack.insert(stack.end(), {v, v}); break; }
        case 0x13: pop(); break;
        case 0x14: case 0x15: {  // over, pick
          const size_t depth = op == 0x14 ? 1 : r.take<uint8_t>();
          if (depth >= stack.size()) bad("empty stack of a DWARF expression at", r.at());
          stack.push_back(stack[stack.size() - 1 - depth]);
          break;
        }
        case 0x16: { const uint64_t a = pop(), b = pop(); stack.insert(stack.end(), {a, b}); break; }
        case 0x17: { const uint64_t a = pop(), b = pop(), c = pop(); stack.insert(stack.end(), {a, c, b}); break; }
        case 0x19: { const auto v = int64_t(pop()); stack.push_back(v < 0 ? 0 - uint64_t(v) : uint64_t(v)); break; }
        case 0x1f: stack.push_back(0 - pop()); break;
        case 0x20: stack.push_back(~pop()); break;
        case 0x23: stack.push_back(pop() + r.uleb()); break;
        case 0x28: { const int16_t to = r.take<int16_t>(); if (pop()) r.to(r.at() + uintptr_t(intptr_t(to))); break; }
        case 0x2f: { const int16_t to = r.take<int16_t>(); r.to(r.at() + uintptr_t(intptr_t(to))); break; }
        case 0x90: stack.push_back(get(r.uleb())); break;
        case 0x92: { const uint64_t n = r.uleb(); stack.push_back(get(n) + uint64_t(r.sleb())); break; }
        case 0x94: {
          const uint8_t size = r.take<uint8_t>();
          if (size > 8) bad("bad size of a DWARF load", size);
          uint64_t v = 0;
          std::memcpy(&v, reinterpret_cast<const void*>(uintptr_t(pop())), size);
          stack.push_back(v);
          break;
        }
        case 0x96: break;
        case 0x1a: case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x21: case 0x22: case 0x24: case 0x25: case 0x26: case 0x27:
        case 0x29: case 0x2a: case 0x2b: case 0x2c: case 0x2d: case 0x2e: {
          const uint64_t b = pop(), a = pop();
          const auto sa = int64_t(a), sb = int64_t(b);
          if (!b && (op == 0x1b || op == 0x1d)) bad("division by zero in a DWARF expression at", r.at());
          uint64_t v = 0;
          switch (op) {
            case 0x1a: v = a & b; break;
            case 0x1b: v = sb == -1 ? 0 - a : uint64_t(sa / sb); break;
            case 0x1c: v = a - b; break;
            case 0x1d: v = a % b; break;
            case 0x1e: v = a * b; break;
            case 0x21: v = a | b; break;
            case 0x22: v = a + b; break;
            case 0x24: v = b < 64 ? a << b : 0; break;
            case 0x25: v = b < 64 ? a >> b : 0; break;
            case 0x26: v = uint64_t(sa >> std::min<uint64_t>(b, 63)); break;
            case 0x27: v = a ^ b; break;
            case 0x29: v = a == b; break;
            case 0x2a: v = sa >= sb; break;
            case 0x2b: v = sa > sb; break;
            case 0x2c: v = sa <= sb; break;
            case 0x2d: v = sa < sb; break;
            default: v = a != b; break;
          }
          stack.push_back(v);
          break;
        }
        default: bad("unknown DWARF operation", op);
      }
    }
    return pop();
  }

  const Machine& machine_;
  std::array<uint64_t, kSlots> r_{};
  std::optional<Function> function_;
  uint64_t args_size_ = 0;
  bool called_ = true;  // the program counter is a return address, not that of an interrupted instruction
};

// --- the two phases (LLVM's UnwindLevel1.c) ------------------------------------------------------------------------

using Personality = int(AA_SYSV*)(int version, int actions, uint64_t type, Exception*, Cursor*);
using Stop = int(AA_SYSV*)(int version, int actions, uint64_t type, Exception*, Cursor*, void*);

int personality(Cursor& c, int actions, Exception* e) {
  if (!c.function().personality) return kContinue;
  return reinterpret_cast<Personality>(uintptr_t(c.function().personality))(1, actions, e->type, e, &c);
}
void install(const Cursor& c, const Machine& m, uint64_t* registers) {
  std::copy_n(c.registers().begin(), m.pc == 16 ? 17 : kSlots, registers);
}

// The frame that catches the exception, in e->handler.
int search(const Machine& m, const uint64_t* registers, Exception* e) {
  for (Cursor c(m, registers); c.known();) {
    switch (personality(c, kSearch, e)) {
      case kHandlerFound: e->handler = uintptr_t(c.sp()); return kNoReason;
      case kContinue: break;
      default: return kPhase1Error;
    }
    if (!c.step()) break;
  }
  return kEndOfStack;
}
// kInstallContext: `registers` are those of a landing pad.
int clean_up(const Machine& m, uint64_t* registers, Exception* e) {
  for (Cursor c(m, registers); c.known();) {
    const uint64_t sp = c.sp();
    const bool last = sp == e->handler;
    switch (personality(c, kCleanup | (last ? kHandlerFrame : 0), e)) {
      case kInstallContext: install(c, m, registers); return kInstallContext;
      case kContinue:
        if (last) fatal("libunwind: _Unwind_RaiseException: during phase1 personality function said it would stop here, but now in phase2 it did not stop here");
        break;
      default: return kPhase2Error;
    }
    if (!c.step()) break;
  }
  return kEndOfStack;
}
int clean_up_forced(const Machine& m, uint64_t* registers, Exception* e, Stop stop, void* arg) {
  Cursor c(m, registers);
  while (c.known()) {
    if (stop(1, kForce | kCleanup, e->type, e, &c, arg) != kNoReason) return kPhase2Error;
    switch (personality(c, kForce | kCleanup, e)) {
      case kInstallContext: install(c, m, registers); return kInstallContext;
      case kContinue: break;
      default: return kPhase2Error;
    }
    if (!c.step()) break;
  }
  stop(1, kForce | kCleanup | kAtEndOfStack, e->type, e, &c, arg);
  return kPhase2Error;
}

template <const Machine& M>
void AA_SYSV raise(Exception* e, uint64_t, uint64_t, uint64_t* registers) {
  e->stop = e->handler = 0;
  int r = search(M, registers, e);
  if (r == kNoReason) r = clean_up(M, registers, e);
  if (r != kInstallContext) registers[0] = uint64_t(r);
}
template <const Machine& M>
void AA_SYSV resume(Exception* e, uint64_t, uint64_t, uint64_t* registers) {
  const int r = e->stop ? clean_up_forced(M, registers, e, reinterpret_cast<Stop>(e->stop), reinterpret_cast<void*>(e->handler))
                        : clean_up(M, registers, e);
  if (r != kInstallContext) fatal("libunwind: _Unwind_Resume: _Unwind_Resume() can't return");
}
template <const Machine& M>
void AA_SYSV raise_again(Exception* e, uint64_t a, uint64_t b, uint64_t* registers) {
  e->stop ? resume<M>(e, a, b, registers) : raise<M>(e, a, b, registers);
}
template <const Machine& M>
void AA_SYSV force(Exception* e, Stop stop, void* arg, uint64_t* registers) {
  e->stop = reinterpret_cast<uintptr_t>(stop);
  e->handler = reinterpret_cast<uintptr_t>(arg);
  const int r = clean_up_forced(M, registers, e, stop, arg);
  if (r != kInstallContext) registers[0] = uint64_t(r);
}
template <const Machine& M>
void AA_SYSV trace(int(AA_SYSV* callback)(Cursor*, void*), void* arg, uint64_t, uint64_t* registers) {
  int r = kEndOfStack;
  for (Cursor c(M, registers); c.known();) {
    if (const int stop = callback(&c, arg)) {
      r = stop;
      break;
    }
    if (!c.step()) break;
  }
  registers[0] = uint64_t(r);
}

void AA_SYSV bi_delete(Exception* e) {
  if (e->cleanup) e->cleanup(kForeignCaught, e);
}
uint64_t AA_SYSV bi_get_gr(const Cursor* c, int index) { return c->get(uint64_t(index)); }
void AA_SYSV bi_set_gr(Cursor* c, int index, uint64_t value) { c->set(uint64_t(index), value); }
uint64_t AA_SYSV bi_get_ip(const Cursor* c) { return c->pc(); }
uint64_t AA_SYSV bi_get_ip_info(const Cursor* c, int* before) {
  *before = c->known() && c->function().signal;
  return c->pc();
}
void AA_SYSV bi_set_ip(Cursor* c, uint64_t pc) { c->jump(pc); }
uint64_t AA_SYSV bi_get_cfa(const Cursor* c) { return c->sp(); }
uint64_t AA_SYSV bi_get_lsda(const Cursor* c) { return c->known() ? c->function().lsda : 0; }
uint64_t AA_SYSV bi_get_start(const Cursor* c) { return c->known() ? c->function().start : 0; }
[[noreturn]] uint64_t AA_SYSV bi_get_data_base(const Cursor*) { fatal("libunwind: _Unwind_GetDataRelBase() not implemented"); }
[[noreturn]] uint64_t AA_SYSV bi_get_text_base(const Cursor*) { fatal("libunwind: _Unwind_GetTextRelBase() not implemented"); }
uint64_t AA_SYSV bi_find_enclosing(uint64_t pc) {
  const auto f = function_at(pc);
  return f ? f->start : 0;
}
struct Bases {
  uint64_t text, data, function;
};
uintptr_t AA_SYSV bi_find_fde(uint64_t pc, Bases* bases) {
  const auto f = function_at(pc);
  *bases = {0, 0, f ? f->start : 0};
  return f ? f->fde : 0;
}
// One FDE (libgcc's takes a whole .eh_frame).
void AA_SYSV bi_register_frame(uintptr_t fde) {
  const auto f = parse_fde(fde);
  if (!f) return;
  std::lock_guard<std::mutex> guard(g_registered_lock);
  registered().push_back(*f);
}
void AA_SYSV bi_deregister_frame(uintptr_t fde) {
  std::lock_guard<std::mutex> guard(g_registered_lock);
  std::erase_if(registered(), [&](const Function& f) { return f.fde == fde; });
}

// --- execinfo.h ---------------------------------------------------------------------------------------------------

// The first address is backtrace's own, as on Android; the others that of each call.
template <const Machine& M>
void AA_SYSV addresses(uint64_t* buffer, int64_t size, uint64_t, uint64_t* registers) {
  const int room = int(size);
  int n = 0;
  if (room > 0) {
    buffer[n++] = reinterpret_cast<uintptr_t>(lookup("backtrace"));
    for (Cursor c(M, registers); n < room && c.known();) {
      buffer[n++] = c.pc() - (M.pc == 16 ? 1 : 4);
      if (!c.step()) break;
    }
  }
  registers[0] = uint64_t(n);
}

struct DlInfo {
  const char* file;
  void* base;
  const char* symbol;
  void* address;
};
std::string describe(void* address) {
  DlInfo info{};
  std::string line;
  char text[64];
  if (reinterpret_cast<int(AA_SYSV*)(const void*, DlInfo*)>(lookup("dladdr"))(address, &info)) {
    if (info.file) line = info.file;
    if (info.symbol) {
      const auto offset = reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(info.address);
      std::snprintf(text, sizeof text, "+0x%llx) ", static_cast<unsigned long long>(offset));
      line += "(" + std::string(info.symbol) + text;
    } else {
      line += "(+0x0) ";
    }
  }
  std::snprintf(text, sizeof text, "[0x%llx]", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address)));
  return line + text;
}
char** AA_SYSV bi_backtrace_symbols(void* const* buffer, int size) {
  if (size <= 0) return nullptr;
  std::vector<std::string> lines;
  size_t bytes = size_t(size) * sizeof(char*);
  for (int i = 0; i < size; ++i) bytes += lines.emplace_back(describe(buffer[i])).size() + 1;
  char** all = static_cast<char**>(allocate(bytes));  // one block, that the caller frees
  if (!all) return nullptr;
  char* text = reinterpret_cast<char*>(all + size);
  for (int i = 0; i < size; ++i) {
    const std::string& line = lines[size_t(i)];
    all[i] = static_cast<char*>(std::memcpy(text, line.c_str(), line.size() + 1));
    text += line.size() + 1;
  }
  return all;
}
void AA_SYSV bi_backtrace_symbols_fd(void* const* buffer, int size, int fd) {
  for (int i = 0; fd >= 0 && i < size; ++i) {
    const std::string line = describe(buffer[i]) + "\n";
    reinterpret_cast<int64_t(AA_SYSV*)(int, const void*, size_t)>(lookup("write"))(fd, line.data(), line.size());
  }
}

}  // namespace

// The entries of x86_64: 17 words by DWARF number on the stack, the caller's %rsp being the one after the return.
extern "C" {
void aa_unwind_raise();
void aa_unwind_resume();
void aa_unwind_raise_again();
void aa_unwind_force();
void aa_unwind_trace();
void aa_unwind_addresses();
__attribute__((used)) void (*const aa_unwind_functions[])() = {
    reinterpret_cast<void (*)()>(&raise<kX86>),       reinterpret_cast<void (*)()>(&resume<kX86>),
    reinterpret_cast<void (*)()>(&raise_again<kX86>), reinterpret_cast<void (*)()>(&force<kX86>),
    reinterpret_cast<void (*)()>(&trace<kX86>),       reinterpret_cast<void (*)()>(&addresses<kX86>)};
}
#define AA_UNWIND_ENTRY(name, offset) \
  ".globl " name "\n" name ":\n  movq aa_unwind_functions+" offset "(%rip), %rax\n  jmp aa_unwind_enter\n"
__asm__(
    ".text\n.p2align 4\n"
    AA_UNWIND_ENTRY("aa_unwind_raise", "0")
    AA_UNWIND_ENTRY("aa_unwind_resume", "8")
    AA_UNWIND_ENTRY("aa_unwind_raise_again", "16")
    AA_UNWIND_ENTRY("aa_unwind_force", "24")
    AA_UNWIND_ENTRY("aa_unwind_trace", "32")
    AA_UNWIND_ENTRY("aa_unwind_addresses", "40")
    "aa_unwind_enter:\n"
    "  subq $136, %rsp\n"
    "  movq %rbx, 24(%rsp)\n"
    "  movq %rbp, 48(%rsp)\n"
    "  leaq 144(%rsp), %r10\n"
    "  movq %r10, 56(%rsp)\n"
    "  movq %r12, 96(%rsp)\n"
    "  movq %r13, 104(%rsp)\n"
    "  movq %r14, 112(%rsp)\n"
    "  movq %r15, 120(%rsp)\n"
    "  movq 136(%rsp), %r10\n"
    "  movq %r10, 128(%rsp)\n"
    "  movq %rsp, %rcx\n"
    "  call *%rax\n"
    "  movq (%rsp), %rax\n"
    "  movq 8(%rsp), %rdx\n"
    "  movq 24(%rsp), %rbx\n"
    "  movq 48(%rsp), %rbp\n"
    "  movq 96(%rsp), %r12\n"
    "  movq 104(%rsp), %r13\n"
    "  movq 112(%rsp), %r14\n"
    "  movq 120(%rsp), %r15\n"
    "  movq 128(%rsp), %rcx\n"
    "  movq 56(%rsp), %rsp\n"
    "  jmpq *%rcx\n");
#undef AA_UNWIND_ENTRY

void add_unwind(Table& t) {
  t["_Unwind_RaiseException"] = addr(&aa_unwind_raise);
  t["_Unwind_Resume"] = addr(&aa_unwind_resume);
  t["_Unwind_Resume_or_Rethrow"] = addr(&aa_unwind_raise_again);
  t["_Unwind_ForcedUnwind"] = addr(&aa_unwind_force);
  t["_Unwind_Backtrace"] = addr(&aa_unwind_trace);
  t["backtrace"] = addr(&aa_unwind_addresses);
  // What AArch64's entries call (guest_abi.cpp).
  t["_Unwind_RaiseException$arm64"] = addr(&raise<kArm>);
  t["_Unwind_Resume$arm64"] = addr(&resume<kArm>);
  t["_Unwind_Resume_or_Rethrow$arm64"] = addr(&raise_again<kArm>);
  t["_Unwind_ForcedUnwind$arm64"] = addr(&force<kArm>);
  t["_Unwind_Backtrace$arm64"] = addr(&trace<kArm>);
  t["backtrace$arm64"] = addr(&addresses<kArm>);
  t["_Unwind_DeleteException"] = addr(&bi_delete);
  t["_Unwind_GetGR"] = addr(&bi_get_gr);
  t["_Unwind_SetGR"] = addr(&bi_set_gr);
  t["_Unwind_GetIP"] = addr(&bi_get_ip);
  t["_Unwind_GetIPInfo"] = addr(&bi_get_ip_info);
  t["_Unwind_SetIP"] = addr(&bi_set_ip);
  t["_Unwind_GetCFA"] = addr(&bi_get_cfa);
  t["_Unwind_GetLanguageSpecificData"] = addr(&bi_get_lsda);
  t["_Unwind_GetRegionStart"] = addr(&bi_get_start);
  t["_Unwind_GetDataRelBase"] = addr(&bi_get_data_base);
  t["_Unwind_GetTextRelBase"] = addr(&bi_get_text_base);
  t["_Unwind_FindEnclosingFunction"] = addr(&bi_find_enclosing);
  t["_Unwind_Find_FDE"] = addr(&bi_find_fde);
  t["__register_frame"] = addr(&bi_register_frame);
  t["__deregister_frame"] = addr(&bi_deregister_frame);
  t["backtrace_symbols"] = addr(&bi_backtrace_symbols);
  t["backtrace_symbols_fd"] = addr(&bi_backtrace_symbols_fd);
}

}  // namespace aa::bionic
