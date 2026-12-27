// The frame of a signal as Linux arm64 builds it on the stack of the code it interrupts (arch/arm64/kernel/signal.c,
// asm/sigcontext.h, bionic's sys/ucontext.h): the siginfo_t, the ucontext_t with every register, and a frame record
// (X29, X30) above them. Crash reporters read it, garbage collectors find in it the registers of a stopped thread,
// and what a handler writes there is what the code resumes with.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "bionic/bionic.h"

namespace aa::arm64 {

// The registers of AArch64 code.
struct GuestState {
  uint64_t x[31] = {};
  uint64_t sp = 0, pc = 0;
  uint32_t pstate = 0, fpsr = 0, fpcr = 0;
  std::array<uint64_t, 2> v[32] = {};
};

// The frame's size, its 16-byte frame record included.
extern const size_t kSignalFrameSize;
// The addresses of a frame at `frame`: what its handler gets in X1 and X2, and its frame record (X29).
struct SignalFrame {
  uint64_t info, context, record;
};
SignalFrame signal_frame_at(uint64_t frame);

// Writes the frame of `run` at `frame` (16-byte aligned, kSignalFrameSize bytes) for code interrupted in `state`.
void write_signal_frame(uint64_t frame, const bionic::HandlerRun& run, const GuestState& state);
// rt_sigreturn: the registers and the signal mask the handler leaves there.
void read_signal_frame(uint64_t frame, GuestState& state, uint64_t& mask);

}  // namespace aa::arm64
