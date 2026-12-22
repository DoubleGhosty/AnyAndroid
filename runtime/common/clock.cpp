#include "common/clock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#endif

namespace aa::clock {

#ifdef _WIN32

int64_t monotonic_nanos() {
  static const int64_t freq = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return int64_t(f.QuadPart);
  }();
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return int64_t(c.QuadPart / freq * 1000000000 + (c.QuadPart % freq) * 1000000000 / freq);
}

int64_t host_unix_millis() {
  FILETIME ft;
  GetSystemTimePreciseAsFileTime(&ft);
  uint64_t t = (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
  return int64_t((t - 116444736000000000ull) / 10000);
}

void use_precise_timers() {
  static std::once_flag once;
  std::call_once(once, [] {
    // Windows 11 may ignore the request for a process without a visible
    // window unless the process opts out of timer-resolution throttling.
    // Looked up dynamically: older systems (and wine) may lack it.
    struct PowerThrottlingState {
      ULONG version, control_mask, state_mask;
    } state{1, 0x4 /* PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION */, 0};
    using SetInfo = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
      if (auto set = reinterpret_cast<SetInfo>(reinterpret_cast<void*>(GetProcAddress(k32, "SetProcessInformation")))) {
        set(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &state, sizeof state);
      }
    }
    // Held until the process exits (per process since Windows 10 2004).
    timeBeginPeriod(1);
  });
}

bool precise_sleep(int64_t nanos) {
  static std::atomic<bool> unavailable{false};
  if (unavailable.load(std::memory_order_relaxed)) return false;
  constexpr DWORD kHighResolution = 0x2;  // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
  HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, kHighResolution, TIMER_ALL_ACCESS);
  if (!timer) {
    unavailable = true;
    return false;
  }
  LARGE_INTEGER due;
  due.QuadPart = -std::max<int64_t>(1, nanos / 100);  // relative, in 100 ns units
  bool ok = SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0) &&
            WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0;
  CloseHandle(timer);
  return ok;
}

#else

int64_t monotonic_nanos() {
  using namespace std::chrono;
  return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

int64_t host_unix_millis() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void use_precise_timers() {}

bool precise_sleep(int64_t) { return false; }

#endif

namespace {
std::atomic<int64_t> g_wall_offset{0};  // set_wall_clock
}  // namespace

int64_t unix_millis() { return host_unix_millis() + g_wall_offset.load(std::memory_order_relaxed); }

void set_wall_clock(int64_t unix_ms) { g_wall_offset.store(unix_ms - host_unix_millis(), std::memory_order_relaxed); }

int64_t wall_clock_offset() { return g_wall_offset.load(std::memory_order_relaxed); }

void set_wall_clock_offset(int64_t offset_ms) { g_wall_offset.store(offset_ms, std::memory_order_relaxed); }

bool parse_utc(const char* text, int64_t& unix_ms) {
  int y, mo, d, h, mi, s;
  char z = 0;
  if (std::sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d%c", &y, &mo, &d, &h, &mi, &s, &z) != 7 || z != 'Z') return false;
  if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 59 || h < 0 || mi < 0 || s < 0) return false;
  // Days from the civil date (Howard Hinnant's days_from_civil).
  int yy = y - (mo <= 2);
  int era = (yy >= 0 ? yy : yy - 399) / 400;
  int yoe = yy - era * 400;
  int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int64_t days = int64_t(era) * 146097 + doe - 719468;
  unix_ms = ((days * 24 + h) * 60 + mi) * 60000 + int64_t(s) * 1000;
  return true;
}

}  // namespace aa::clock
