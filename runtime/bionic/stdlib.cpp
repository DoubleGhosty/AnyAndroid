// stdlib.h (numbers, sorting, environment, randomness, exit handlers) and assert.h. long is 64
// bits for the .so: strtol and friends are the host's long long ones.

#include <windows.h>
// bcrypt.h needs windows.h first.
#include <bcrypt.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

// strtol & co: the host's, errno (ERANGE, EINVAL) carried over (same values below 35).
template <typename T, typename F>
T convert(F f, const char* s, char** end, int base) {
  errno = 0;
  T v = f(s, end, base);
  if (errno) set_errno(errno);
  return v;
}

int64_t AA_SYSV bi_strtol(const char* s, char** end, int base) { return convert<int64_t>(&std::strtoll, s, end, base); }
uint64_t AA_SYSV bi_strtoul(const char* s, char** end, int base) { return convert<uint64_t>(&std::strtoull, s, end, base); }
int64_t AA_SYSV bi_strtoimax(const char* s, char** end, int base) { return bi_strtol(s, end, base); }
uint64_t AA_SYSV bi_strtoumax(const char* s, char** end, int base) { return bi_strtoul(s, end, base); }

double AA_SYSV bi_strtod(const char* s, char** end) {
  errno = 0;
  double v = std::strtod(s, end);
  if (errno) set_errno(errno);
  return v;
}
float AA_SYSV bi_strtof(const char* s, char** end) {
  errno = 0;
  float v = std::strtof(s, end);
  if (errno) set_errno(errno);
  return v;
}
int AA_SYSV bi_atoi(const char* s) { return int(std::strtol(s, nullptr, 10)); }
int64_t AA_SYSV bi_atol(const char* s) { return std::strtoll(s, nullptr, 10); }
double AA_SYSV bi_atof(const char* s) { return std::strtod(s, nullptr); }
int AA_SYSV bi_abs(int v) { return v < 0 ? -v : v; }
int64_t AA_SYSV bi_labs(int64_t v) { return v < 0 ? -v : v; }
template <typename T>
struct Quotient {  // div_t, ldiv_t, lldiv_t
  T quot, rem;
};
template <typename T>
Quotient<T> AA_SYSV bi_div(T a, T b) {
  return {a / b, a % b};
}

// qsort and bsearch: the comparator is the .so's, System V.
using Compare = int(AA_SYSV*)(const void*, const void*);

void AA_SYSV bi_qsort(void* base, size_t n, size_t size, Compare cmp) {
  if (n < 2 || size == 0) return;
  // A bottom-up merge sort: O(n log n), and the comparator stays a System V call (the host's
  // qsort would call it with the Windows convention).
  char* a = static_cast<char*>(base);
  std::vector<char> tmp(n * size);
  for (size_t width = 1; width < n; width *= 2) {
    for (size_t lo = 0; lo < n; lo += 2 * width) {
      size_t mid = lo + width < n ? lo + width : n;
      size_t hi = lo + 2 * width < n ? lo + 2 * width : n;
      size_t i = lo, j = mid, k = lo;
      while (i < mid && j < hi) {
        if (cmp(a + j * size, a + i * size) < 0) {
          std::memcpy(&tmp[k++ * size], a + j++ * size, size);
        } else {
          std::memcpy(&tmp[k++ * size], a + i++ * size, size);
        }
      }
      while (i < mid) std::memcpy(&tmp[k++ * size], a + i++ * size, size);
      while (j < hi) std::memcpy(&tmp[k++ * size], a + j++ * size, size);
    }
    std::memcpy(a, tmp.data(), n * size);
  }
}

void* AA_SYSV bi_bsearch(const void* key, const void* base, size_t n, size_t size, Compare cmp) {
  const char* a = static_cast<const char*>(base);
  size_t lo = 0, hi = n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int c = cmp(key, a + mid * size);
    if (c == 0) return const_cast<char*>(a + mid * size);
    if (c < 0) {
      hi = mid;
    } else {
      lo = mid + 1;
    }
  }
  return nullptr;
}

// The process environment as the .so sees it. Strings are never freed: getenv's pointers stay
// valid, as they do in bionic until the variable changes.
std::mutex g_env_lock;
const char* keep(std::string s) {
  static std::vector<std::unique_ptr<char[]>> kept;
  auto p = std::make_unique<char[]>(s.size() + 1);
  std::memcpy(p.get(), s.c_str(), s.size() + 1);
  kept.push_back(std::move(p));
  return kept.back().get();
}
// environ: "NAME=value" strings, the array rebuilt after each change (the previous ones stay
// valid, as their strings do).
char* g_empty_environ[] = {nullptr};
char** g_environ = g_empty_environ;
std::map<std::string, const char*>& environment();
void rebuild_environ() {
  static std::vector<std::unique_ptr<char*[]>> arrays;
  auto& env = environment();
  auto arr = std::make_unique<char*[]>(env.size() + 1);
  size_t i = 0;
  for (const auto& [name, value] : env) arr[i++] = const_cast<char*>(keep(name + "=" + value));
  arr[i] = nullptr;
  g_environ = arr.get();
  arrays.push_back(std::move(arr));
}
// The process's environment (under g_env_lock), Process::environment at attach.
std::map<std::string, const char*>& environment() {
  static std::map<std::string, const char*> env;
  return env;
}

char* AA_SYSV bi_getenv(const char* name) {
  std::lock_guard<std::mutex> lock(g_env_lock);
  auto it = environment().find(name);
  return it == environment().end() ? nullptr : const_cast<char*>(it->second);
}
int AA_SYSV bi_setenv(const char* name, const char* value, int overwrite) {
  if (!name || !*name || std::strchr(name, '=')) return fail(kEINVAL);
  std::lock_guard<std::mutex> lock(g_env_lock);
  auto it = environment().find(name);
  if (it != environment().end() && !overwrite) return 0;
  environment()[name] = keep(value);
  rebuild_environ();
  return 0;
}
int AA_SYSV bi_unsetenv(const char* name) {
  if (!name || !*name || std::strchr(name, '=')) return fail(kEINVAL);
  std::lock_guard<std::mutex> lock(g_env_lock);
  environment().erase(name);
  rebuild_environ();
  return 0;
}

// arc4random: the system's generator, as bionic's (getrandom).
void AA_SYSV bi_arc4random_buf(void* buf, size_t n) {
  if (n && BCryptGenRandom(nullptr, static_cast<PUCHAR>(buf), ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
    fatal("arc4random: BCryptGenRandom failed");
  }
}
uint32_t AA_SYSV bi_arc4random() {
  uint32_t v;
  bi_arc4random_buf(&v, sizeof(v));
  return v;
}
uint32_t AA_SYSV bi_arc4random_uniform(uint32_t bound) {
  if (bound < 2) return 0;
  uint32_t min = uint32_t(-bound) % bound;  // rejects the biased low values
  for (;;) {
    uint32_t r = bi_arc4random();
    if (r >= min) return r % bound;
  }
}

// rand/srand: a per-process linear congruential generator (bionic's is random(); only the
// range matters to callers: 0..RAND_MAX, RAND_MAX = 0x7fffffff).
std::mutex g_rand_lock;
uint64_t g_rand_state = 1;
int AA_SYSV bi_rand() {
  std::lock_guard<std::mutex> lock(g_rand_lock);
  g_rand_state = g_rand_state * 6364136223846793005ULL + 1442695040888963407ULL;
  return int(g_rand_state >> 33);
}
// random/srandom: bionic's rand is random(); a long here, 0..0x7fffffff.
int64_t AA_SYSV bi_random() { return bi_rand(); }
void AA_SYSV bi_srand(unsigned seed) {
  std::lock_guard<std::mutex> lock(g_rand_lock);
  g_rand_state = seed;
}

// __cxa_atexit / __cxa_finalize: C++ static destructors and atexit handlers, by shared object
// (the .so's crtbegin calls __cxa_finalize(__dso_handle) when it is unloaded).
struct AtExit {
  void(AA_SYSV* fn)(void*);
  void* arg;
  void* dso;
};
std::mutex g_atexit_lock;
std::vector<AtExit>& at_exit() {
  static std::vector<AtExit> v;
  return v;
}

int AA_SYSV bi_cxa_atexit(void(AA_SYSV* fn)(void*), void* arg, void* dso) {
  std::lock_guard<std::mutex> lock(g_atexit_lock);
  at_exit().push_back({fn, arg, dso});
  return 0;
}

void AA_SYSV bi_cxa_finalize(void* dso) {
  for (;;) {
    AtExit e{};
    {
      // The most recent handler of `dso` (of any object when dso is null), last in first out.
      std::lock_guard<std::mutex> lock(g_atexit_lock);
      auto& v = at_exit();
      size_t i = v.size();
      while (i > 0 && dso && v[i - 1].dso != dso) --i;
      if (i == 0) return;
      e = v[i - 1];
      v.erase(v.begin() + std::ptrdiff_t(i - 1));
    }
    e.fn(e.arg);  // outside the lock: a handler may register another one
  }
}

[[noreturn]] void AA_SYSV bi_assert2(const char* file, int line, const char* function, const char* expr) {
  fatal(std::string(file) + ":" + std::to_string(line) + ": " + function + ": assertion \"" + expr + "\" failed");
}
[[noreturn]] void AA_SYSV bi_assert(const char* file, int line, const char* expr) {
  fatal(std::string(file) + ":" + std::to_string(line) + ": assertion \"" + expr + "\" failed");
}
[[noreturn]] void AA_SYSV bi_stack_chk_fail() { fatal("stack corruption detected (-fstack-protector)"); }

// The unwinder API (<unwind.h>, LLVM libunwind) that an NDK library linked against
// libc++_shared expects from it (MediaProvider's leveldb.so). There is no ELF unwinder here: a
// C++ exception thrown in native code ends the process with a message (it would otherwise call
// std::terminate); the accessors are only called while unwinding. _Unwind_Backtrace finds no
// frame (_URC_END_OF_STACK), as an unwinder without unwind tables would.
[[noreturn]] void unwind_unsupported(const char* fn) {
  fatal(std::string(fn) + " : exception C++ propagée dans du code natif (pas de dérouleur ELF)");
}
[[noreturn]] void AA_SYSV bi_unwind_resume(void*) { unwind_unsupported("_Unwind_Resume"); }
[[noreturn]] int AA_SYSV bi_unwind_raise(void*) { unwind_unsupported("_Unwind_RaiseException"); }
[[noreturn]] int AA_SYSV bi_unwind_forced(void*, void*, void*) { unwind_unsupported("_Unwind_ForcedUnwind"); }
[[noreturn]] int AA_SYSV bi_unwind_rethrow(void*) { unwind_unsupported("_Unwind_Resume_or_Rethrow"); }
[[noreturn]] uintptr_t AA_SYSV bi_unwind_get(void*) { unwind_unsupported("_Unwind_Get*"); }
[[noreturn]] uintptr_t AA_SYSV bi_unwind_get_ip_info(void*, int*) { unwind_unsupported("_Unwind_GetIPInfo"); }
[[noreturn]] void AA_SYSV bi_unwind_set(void*, int, uintptr_t) { unwind_unsupported("_Unwind_SetGR"); }
[[noreturn]] void AA_SYSV bi_unwind_set_ip(void*, uintptr_t) { unwind_unsupported("_Unwind_SetIP"); }
void AA_SYSV bi_unwind_delete(void*) {}
int AA_SYSV bi_unwind_backtrace(void*, void*) { return 5; }  // _URC_END_OF_STACK
void* AA_SYSV bi_unwind_find_enclosing(void*) { return nullptr; }

}  // namespace

void add_stdlib(Table& t) {
  t["strtol"] = addr(&bi_strtol);
  t["strtoll"] = addr(&bi_strtol);
  t["strtoul"] = addr(&bi_strtoul);
  t["strtoull"] = addr(&bi_strtoul);
  t["strtoimax"] = addr(&bi_strtoimax);
  t["strtoumax"] = addr(&bi_strtoumax);
  t["strtod"] = addr(&bi_strtod);
  t["strtof"] = addr(&bi_strtof);
  t["atoi"] = addr(&bi_atoi);
  t["atol"] = addr(&bi_atol);
  t["atoll"] = addr(&bi_atol);
  t["atof"] = addr(&bi_atof);
  t["abs"] = addr(&bi_abs);
  t["labs"] = addr(&bi_labs);
  t["llabs"] = addr(&bi_labs);
  t["imaxabs"] = addr(&bi_labs);
  t["div"] = addr(&bi_div<int32_t>);
  t["ldiv"] = addr(&bi_div<int64_t>);
  t["lldiv"] = addr(&bi_div<int64_t>);
  t["qsort"] = addr(&bi_qsort);
  t["bsearch"] = addr(&bi_bsearch);
  t["getenv"] = addr(&bi_getenv);
  t["setenv"] = addr(&bi_setenv);
  t["unsetenv"] = addr(&bi_unsetenv);
  t["arc4random"] = addr(&bi_arc4random);
  t["arc4random_buf"] = addr(&bi_arc4random_buf);
  t["arc4random_uniform"] = addr(&bi_arc4random_uniform);
  t["rand"] = addr(&bi_rand);
  t["srand"] = addr(&bi_srand);
  t["random"] = addr(&bi_random);
  t["srandom"] = addr(&bi_srand);
  t["__cxa_atexit"] = addr(&bi_cxa_atexit);
  t["__cxa_finalize"] = addr(&bi_cxa_finalize);
  t["environ"] = &g_environ;
  t["__assert2"] = addr(&bi_assert2);
  t["__assert"] = addr(&bi_assert);
  t["__stack_chk_fail"] = addr(&bi_stack_chk_fail);
  t["_Unwind_Resume"] = addr(&bi_unwind_resume);
  t["_Unwind_RaiseException"] = addr(&bi_unwind_raise);
  t["_Unwind_ForcedUnwind"] = addr(&bi_unwind_forced);
  t["_Unwind_Resume_or_Rethrow"] = addr(&bi_unwind_rethrow);
  t["_Unwind_DeleteException"] = addr(&bi_unwind_delete);
  t["_Unwind_Backtrace"] = addr(&bi_unwind_backtrace);
  t["_Unwind_FindEnclosingFunction"] = addr(&bi_unwind_find_enclosing);
  for (const char* get : {"_Unwind_GetGR", "_Unwind_GetIP", "_Unwind_GetCFA", "_Unwind_GetLanguageSpecificData",
                          "_Unwind_GetRegionStart", "_Unwind_GetDataRelBase", "_Unwind_GetTextRelBase"}) {
    t[get] = addr(&bi_unwind_get);
  }
  t["_Unwind_GetIPInfo"] = addr(&bi_unwind_get_ip_info);
  t["_Unwind_SetGR"] = addr(&bi_unwind_set);
  t["_Unwind_SetIP"] = addr(&bi_unwind_set_ip);
}

void run_exit_handlers() { bi_cxa_finalize(nullptr); }

void add_exit_handler(void(AA_SYSV* fn)(void*), void* arg) { bi_cxa_atexit(fn, arg, nullptr); }

char** current_environ() {
  std::lock_guard<std::mutex> lock(g_env_lock);
  return g_environ;
}

void seed_environment() {
  std::lock_guard<std::mutex> lock(g_env_lock);
  environment().clear();
  for (const auto& [name, value] : process().environment) environment()[name] = keep(value);
  rebuild_environ();
}

}  // namespace aa::bionic
