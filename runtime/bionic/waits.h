#pragma once

// Waits on a word of the .so's memory, as a futex (threads.cpp, barriers.cpp, pthread.cpp).
#include <windows.h>

#include <atomic>
#include <cstdint>

namespace aa::bionic {

constexpr int kETIMEDOUT = 110;
constexpr int kClockRealtime = 0, kClockMonotonic = 1;

struct Timespec {
  int64_t tv_sec, tv_nsec;
};

// How a wait ended, as a futex's does: woken (the caller looks again), its time passed, or a signal's handler ran, one
// without SA_RESTART where the wait has no time limit (signal(7)).
enum class Wait { kWoken, kTimedOut, kInterrupted };
// Sleeps while `word` holds `value`, until `at` on CLOCK_REALTIME or CLOCK_MONOTONIC (null: no limit): kTimedOut once
// it has passed, never before. The signals sent to the thread meanwhile are handled during the wait. A wake counts
// once `word` has changed, as it does before every wake of our locks; `any_wake`: also when it has not (futex).
Wait wait_until(std::atomic<uint32_t>& word, uint32_t value, const Timespec* at, bool realtime, bool any_wake = false);
// The same without a limit, or returns before (the caller looks again).
inline void wait_on(std::atomic<uint32_t>& word, uint32_t value) { wait_until(word, value, nullptr, false); }
inline void wake_one(std::atomic<uint32_t>& word) { WakeByAddressSingle(reinterpret_cast<void*>(&word)); }
inline void wake_all(std::atomic<uint32_t>& word) { WakeByAddressAll(reinterpret_cast<void*>(&word)); }

// One sleep of at most `ms` of the calling thread, which a signal for it ends (signals.cpp): the handlers then ran,
// kRestart when all of them have SA_RESTART.
enum class SleepEnd { kWoken, kTimedOut, kRestart, kInterrupted };
SleepEnd sleep_on(std::atomic<uint32_t>& word, uint32_t value, DWORD ms);

// What bionic answers for an absolute time before waiting for it: EINVAL, ETIMEDOUT before 1970, or 0.
int check_timespec(const Timespec* at);

// C11's thrd_ result for an error of pthread.h.
int thread_error(int error);

}  // namespace aa::bionic
