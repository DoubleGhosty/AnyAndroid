// See signal_frame.h.
#include "arm64/signal_frame.h"

#include <cstring>
#include <type_traits>

namespace aa::arm64 {

namespace {

struct Record {  // _aarch64_ctx: a record of sigcontext's reserved area
  uint32_t magic, size;
};
struct FpsimdContext {
  Record head;
  uint32_t fpsr, fpcr;
  std::array<uint64_t, 2> vregs[32];
};
struct EsrContext {
  Record head;
  uint64_t esr;
};
constexpr uint32_t kFpsimdMagic = 0x46508001, kEsrMagic = 0x45535201;
static_assert(sizeof(FpsimdContext) == 528 && sizeof(EsrContext) == 16);

struct Context {  // ucontext_t
  uint64_t flags, link;
  uint64_t stack_sp;
  int32_t stack_flags, stack_padding;
  uint64_t stack_size;
  uint64_t mask;
  uint8_t mask_padding[128 - 8];  // sigset_t may grow to 1024 bits
  // mcontext_t (struct sigcontext), 16-byte aligned
  alignas(16) uint64_t fault_address;
  uint64_t regs[31];
  uint64_t sp, pc, pstate;
  alignas(16) uint8_t reserved[4096];
};
static_assert(offsetof(Context, mask) == 40 && offsetof(Context, fault_address) == 176 && offsetof(Context, reserved) == 464 &&
              sizeof(Context) == 4560);

struct Frame {
  uint8_t info[128];
  Context context;
  uint64_t record[2];  // the X29 and X30 of the code interrupted
};
static_assert(sizeof(Frame) % 16 == 0 && std::is_trivially_copyable_v<Frame>);

constexpr int32_t kOnStack = 1, kDisable = 2;  // SS_ONSTACK, SS_DISABLE

}  // namespace

const size_t kSignalFrameSize = sizeof(Frame);

SignalFrame signal_frame_at(uint64_t frame) {
  return {frame + offsetof(Frame, info), frame + offsetof(Frame, context), frame + offsetof(Frame, record)};
}

void write_signal_frame(uint64_t frame, const bionic::HandlerRun& run, const GuestState& state) {
  auto& f = *reinterpret_cast<Frame*>(uintptr_t(frame));
  std::memset(&f, 0, sizeof f);
  if (run.info) std::memcpy(f.info, run.info, sizeof f.info);
  Context& c = f.context;
  c.stack_sp = run.stack;
  c.stack_size = run.stack_size;
  const bool in_use = state.sp > run.stack && state.sp - run.stack <= run.stack_size;
  c.stack_flags = !run.stack_size ? kDisable : in_use ? kOnStack : 0;
  c.mask = run.mask;
  // fault_address and ESR describe the last memory fault: a signal that was sent shows neither here.
  if (run.fault && run.fault->syndrome) c.fault_address = run.fault->address;
  std::memcpy(c.regs, state.x, sizeof c.regs);
  c.sp = state.sp;
  c.pc = state.pc;
  c.pstate = state.pstate;
  FpsimdContext fp{{kFpsimdMagic, sizeof(FpsimdContext)}, state.fpsr, state.fpcr, {}};
  std::memcpy(fp.vregs, state.v, sizeof fp.vregs);
  std::memcpy(c.reserved, &fp, sizeof fp);
  if (run.fault && run.fault->syndrome) {
    const EsrContext esr{{kEsrMagic, sizeof(EsrContext)}, run.fault->syndrome};
    std::memcpy(c.reserved + sizeof fp, &esr, sizeof esr);
  }  // then a record of zeros: the end
  f.record[0] = state.x[29];
  f.record[1] = state.x[30];
}

void read_signal_frame(uint64_t frame, GuestState& state, uint64_t& mask) {
  const auto& c = reinterpret_cast<const Frame*>(uintptr_t(frame))->context;
  mask = c.mask;
  std::memcpy(state.x, c.regs, sizeof state.x);
  state.sp = c.sp;
  state.pc = c.pc;
  state.pstate = uint32_t(c.pstate) & 0xF0000000u;  // NZCV; valid_user_regs keeps nothing else of a handler's
  for (size_t at = 0; at + sizeof(Record) <= sizeof c.reserved;) {
    Record r;
    std::memcpy(&r, c.reserved + at, sizeof r);
    if (!r.magic || r.size < sizeof r || r.size > sizeof c.reserved - at) break;
    if (r.magic == kFpsimdMagic && r.size >= sizeof(FpsimdContext)) {
      FpsimdContext fp;
      std::memcpy(&fp, c.reserved + at, sizeof fp);
      state.fpsr = fp.fpsr;
      state.fpcr = fp.fpcr;
      std::memcpy(state.v, fp.vregs, sizeof state.v);
    }
    at += r.size;
  }
}

}  // namespace aa::arm64
