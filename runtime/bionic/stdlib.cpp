// stdlib.h (numbers, sorting, environment, exit handlers; the generators: random.cpp) and assert.h. long is 64
// bits for the .so.

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

int64_t AA_SYSV bi_strtol(const char* s, char** end, int base) { return parse_integer<int64_t>(s, end, base); }
uint64_t AA_SYSV bi_strtoul(const char* s, char** end, int base) { return parse_integer<uint64_t>(s, end, base); }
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
// atoi: the low 32 bits of strtol.
int AA_SYSV bi_atoi(const char* s) { return int(bi_strtol(s, nullptr, 10)); }
int64_t AA_SYSV bi_atol(const char* s) { return bi_strtol(s, nullptr, 10); }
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

template <typename F>
void sort(void* base, size_t n, size_t size, F cmp) {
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
void AA_SYSV bi_qsort(void* base, size_t n, size_t size, Compare cmp) { sort(base, n, size, cmp); }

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

// qsort_r (POSIX 2024, API 36): the comparator's last argument is the caller's.
using CompareWith = int(AA_SYSV*)(const void*, const void*, void*);
void AA_SYSV bi_qsort_r(void* base, size_t n, size_t size, CompareWith cmp, void* context) {
  sort(base, n, size, [&](const void* a, const void* b) { return cmp(a, b, context); });
}

// The environment is the array `environ`, as in bionic's env.cpp: the .so may put another one in
// its place, and the strings of putenv stay the caller's.
std::mutex g_env_lock;
char* g_empty_environ[] = {nullptr};
char** g_environ = g_empty_environ;

// Length of the name `name` starts with; 0 when it is not one that getenv, setenv... take.
size_t name_length(const char* name) {
  if (!name) return 0;
  const size_t n = std::strcspn(name, "=");
  return name[n] == '=' ? 0 : n;
}
// The value of a name, and its place from `offset` on.
char* find_variable(const char* name, size_t length, size_t* offset) {
  if (!g_environ) return nullptr;
  for (char** p = g_environ + *offset; *p; ++p) {
    if (!std::strncmp(name, *p, length) && (*p)[length] == '=') {
      *offset = size_t(p - g_environ);
      return *p + length + 1;
    }
  }
  return nullptr;
}
// A free slot at the end of environ, reallocated when it is ours and copied when it is not.
bool add_slot(size_t* offset) {
  static char** ours = nullptr;
  size_t count = 0;
  while (g_environ && g_environ[count]) ++count;
  auto** grown = static_cast<char**>(reallocate(ours, (count + 2) * sizeof(char*)));
  if (!grown) return false;
  if (ours != g_environ && g_environ) std::memcpy(grown, g_environ, count * sizeof(char*));
  g_environ = ours = grown;
  g_environ[count] = g_environ[count + 1] = nullptr;
  *offset = count;
  return true;
}
// name=value, made by `text` once its place is known.
template <typename F>
int put_variable(const char* name, size_t length, bool overwrite, F text) {
  std::lock_guard<std::mutex> lock(g_env_lock);
  size_t offset = 0;
  if (find_variable(name, length, &offset)) {
    if (!overwrite) return 0;
  } else if (!add_slot(&offset)) {
    return -1;
  }
  char* s = text();
  g_environ[offset] = s;
  return s ? 0 : -1;
}

char* AA_SYSV bi_getenv(const char* name) {
  const size_t length = name_length(name);
  if (!length) return set_errno(kEINVAL), nullptr;
  std::lock_guard<std::mutex> lock(g_env_lock);
  size_t offset = 0;
  return find_variable(name, length, &offset);
}
}  // namespace
void sort_items(void* items, size_t count, size_t size, Compare compare) { sort(items, count, size, compare); }
std::optional<std::string> environment_value(const char* name) {
  const int saved = error_number();
  const char* v = bi_getenv(name);
  error_number() = saved;
  return v ? std::optional<std::string>(v) : std::nullopt;
}
namespace {
int AA_SYSV bi_setenv(const char* name, const char* value, int overwrite) {
  const size_t length = name_length(name);
  if (!length) return fail(kEINVAL);
  return put_variable(name, length, overwrite != 0, [&] {
    const size_t size = std::strlen(value) + 1;
    auto* s = static_cast<char*>(allocate(length + 1 + size));
    if (s) {
      std::memcpy(s, name, length);
      s[length] = '=';
      std::memcpy(s + length + 1, value, size);
    }
    return s;
  });
}
int AA_SYSV bi_putenv(char* s) {
  const size_t length = s ? std::strcspn(s, "=") : 0;
  if (!length || !s[length]) return fail(kEINVAL);
  return put_variable(s, length, true, [&] { return s; });
}
int AA_SYSV bi_unsetenv(const char* name) {
  const size_t length = name_length(name);
  if (!length) return fail(kEINVAL);
  std::lock_guard<std::mutex> lock(g_env_lock);
  for (size_t offset = 0; find_variable(name, length, &offset);) {  // every one of that name
    for (char** p = &g_environ[offset]; (*p = p[1]); ++p) {
    }
  }
  return 0;
}
int AA_SYSV bi_clearenv() {
  std::lock_guard<std::mutex> lock(g_env_lock);
  for (char** p = std::exchange(g_environ, nullptr); p && *p; ++p) *p = nullptr;
  return 0;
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

// at_quick_exit, quick_exit: the last handler first, then _Exit (no atexit handler, no flush).
std::mutex g_quick_lock;
std::vector<void(AA_SYSV*)()>& quick_handlers() {
  static std::vector<void(AA_SYSV*)()> v;
  return v;
}
int AA_SYSV bi_at_quick_exit(void(AA_SYSV* fn)()) {
  std::lock_guard<std::mutex> lock(g_quick_lock);
  quick_handlers().push_back(fn);
  return 0;
}
[[noreturn]] void AA_SYSV bi_quick_exit(int status) {
  std::vector<void(AA_SYSV*)()> handlers;
  {
    std::lock_guard<std::mutex> lock(g_quick_lock);
    handlers = quick_handlers();
  }
  for (size_t i = handlers.size(); i-- > 0;) handlers[i]();
  end_process(status);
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
  t["imaxdiv"] = addr(&bi_div<int64_t>);
  t["qsort"] = addr(&bi_qsort);
  t["qsort_r"] = addr(&bi_qsort_r);
  t["bsearch"] = addr(&bi_bsearch);
  t["getenv"] = addr(&bi_getenv);
  t["setenv"] = addr(&bi_setenv);
  t["unsetenv"] = addr(&bi_unsetenv);
  t["putenv"] = addr(&bi_putenv);
  t["clearenv"] = addr(&bi_clearenv);
  t["at_quick_exit"] = addr(&bi_at_quick_exit);
  t["quick_exit"] = addr(&bi_quick_exit);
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
  {
    std::lock_guard<std::mutex> lock(g_env_lock);
    g_environ = g_empty_environ;
  }
  for (const auto& [name, value] : process().environment) bi_setenv(name.c_str(), value.c_str(), 1);
}

}  // namespace aa::bionic
