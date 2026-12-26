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

// Sleeps while `word` holds `value`, or returns before (the caller looks again).
inline void wait_on(std::atomic<uint32_t>& word, uint32_t value) {
  WaitOnAddress(reinterpret_cast<volatile void*>(&word), &value, sizeof(value), INFINITE);
}
inline void wake_one(std::atomic<uint32_t>& word) { WakeByAddressSingle(reinterpret_cast<void*>(&word)); }
inline void wake_all(std::atomic<uint32_t>& word) { WakeByAddressAll(reinterpret_cast<void*>(&word)); }
// The same until `at` on CLOCK_REALTIME or CLOCK_MONOTONIC (null: no limit): false once it has passed,
// never before.
bool wait_until(std::atomic<uint32_t>& word, uint32_t value, const Timespec* at, bool realtime);
// What bionic answers for an absolute time before waiting for it: EINVAL, ETIMEDOUT before 1970, or 0.
int check_timespec(const Timespec* at);

// C11's thrd_ result for an error of pthread.h.
int thread_error(int error);

}  // namespace aa::bionic
