// The shims' process state, symbol lookup, errno, fatal errors and the heap.

#include <windows.h>
#include <malloc.h>

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>
#include <utility>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

Process& state() {
  static Process p;
  return p;
}

const Table& table() {
  static const Table all = [] {
    Table t;
    add_memory(t);
    add_string(t);
    add_stdlib(t);
    add_math(t);
    add_stdio(t);
    add_files(t);
    add_threads(t);
    add_time(t);
    add_log(t);
    add_dl(t);
    add_scan(t);
    add_pthread(t);
    add_mman(t);
    add_net(t);
    add_process(t);
    add_signals(t);
    add_zlib(t);
    add_gzfile(t);
    add_regex(t);
    add_jnigraphics(t);
    add_looper(t);
    add_sensor(t);
    add_choreographer(t);
    add_locale(t);
    // The *_l functions of an explicit locale: bionic ignores the locale (its only one is
    // "C.UTF-8", libc/bionic/locale.cpp) and calls the plain function. The locale is their last
    // argument, which the plain function does not read (x86_64 SysV): the same address serves.
    // (The table's keys are views: the names are literals.)
    static const std::pair<const char*, const char*> kLocaleVariants[] = {
        {"iswalpha_l", "iswalpha"},
        {"iswblank_l", "iswblank"},
        {"iswcntrl_l", "iswcntrl"},
        {"iswdigit_l", "iswdigit"},
        {"iswlower_l", "iswlower"},
        {"iswprint_l", "iswprint"},
        {"iswpunct_l", "iswpunct"},
        {"iswspace_l", "iswspace"},
        {"iswupper_l", "iswupper"},
        {"iswxdigit_l", "iswxdigit"},
        {"strcoll_l", "strcoll"},
        {"strftime_l", "strftime"},
        {"strtod_l", "strtod"},
        {"strtof_l", "strtof"},
        {"strtold_l", "strtold"},
        {"strtoll_l", "strtoll"},
        {"strtoull_l", "strtoull"},
        {"strxfrm_l", "strxfrm"},
        {"towlower_l", "towlower"},
        {"towupper_l", "towupper"},
        {"wcscoll_l", "wcscoll"},
        {"wcsxfrm_l", "wcsxfrm"}};
    for (const auto& [variant, plain] : kLocaleVariants) {
      auto it = t.find(plain);
      if (it != t.end() && !t.count(variant)) t[variant] = it->second;
    }
    return t;
  }();
  return all;
}

std::string_view basename(std::string_view name) {
  size_t slash = name.rfind('/');
  return slash == std::string_view::npos ? name : name.substr(slash + 1);
}

}  // namespace

Process& process() { return state(); }

void attach(Process p) {
  state() = std::move(p);
  seed_environment();
}

void* lookup(std::string_view name) {
  auto it = table().find(name);
  if (it != table().end()) return it->second;
  return state().symbols ? state().symbols(name) : nullptr;
}

bool is_system_library(std::string_view name) {
  std::string_view base = basename(name);
  // The NDK's platform libraries are always there on a phone: a .so that names them loads, and an
  // import the shims do not provide fails as bionic reports it ("cannot locate symbol").
  // libstdc++.so: bionic's minimal C++ runtime, which an NDK library may still name; what it
  // imports from it must be among the shims.
  for (const char* lib : {"libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libstdc++.so", "libandroid.so", "libjnigraphics.so",
                          "libEGL.so", "libGLESv1_CM.so", "libGLESv2.so", "libGLESv3.so", "libmediandk.so",
                          "libstatssocket.so"}) {  // the statsd APEX's: events dropped (log.cpp)
    if (base == lib) return true;
  }
  return false;
}

int& error_number() {
  thread_local int value = 0;
  return value;
}

void fatal(const std::string& message) {
  if (state().fatal) state().fatal(message);
  std::fprintf(stderr, "F/libc: %s\n", message.c_str());
  std::fflush(stderr);
  std::abort();
}

void fortify_fatal(const std::string& message) { fatal("FORTIFY: " + message); }

// --- the heap -----------------------------------------------------------------------------------
// malloc is the host's (16-byte aligned on x86_64, as bionic's). A larger alignment is
// over-allocated and recorded, so that free, realloc and malloc_usable_size know its block.

namespace {

struct Aligned {
  void* raw;
  size_t size;
};
std::mutex g_aligned_lock;
std::unordered_map<void*, Aligned>& aligned_blocks() {
  static std::unordered_map<void*, Aligned> m;
  return m;
}

bool find_aligned(void* p, Aligned* out, bool erase) {
  std::lock_guard<std::mutex> lock(g_aligned_lock);
  auto& m = aligned_blocks();
  auto it = m.find(p);
  if (it == m.end()) return false;
  *out = it->second;
  if (erase) m.erase(it);
  return true;
}

void* aligned_alloc_impl(size_t align, size_t size) {
  if (align <= 16) {
    void* p = std::malloc(size ? size : 1);
    if (!p) set_errno(kENOMEM);
    return p;
  }
  if (size > SIZE_MAX - align) return set_errno(kENOMEM), nullptr;
  void* raw = std::malloc(size + align);
  if (!raw) return set_errno(kENOMEM), nullptr;
  void* p = reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(raw) + align) & ~uintptr_t(align - 1));
  std::lock_guard<std::mutex> lock(g_aligned_lock);
  aligned_blocks()[p] = {raw, size};
  return p;
}

bool power_of_two(size_t v) { return v && !(v & (v - 1)); }

void* AA_SYSV bi_malloc(size_t size) {
  void* p = std::malloc(size ? size : 1);
  if (!p) set_errno(kENOMEM);
  return p;
}

void AA_SYSV bi_free(void* p) {
  if (!p) return;
  Aligned a;
  std::free(find_aligned(p, &a, true) ? a.raw : p);
}

void* AA_SYSV bi_calloc(size_t n, size_t size) {
  if (size && n > SIZE_MAX / size) return set_errno(kENOMEM), nullptr;
  void* p = std::calloc(n ? n : 1, size ? size : 1);
  if (!p) set_errno(kENOMEM);
  return p;
}

void* AA_SYSV bi_realloc(void* p, size_t size) {
  if (!p) return bi_malloc(size);
  Aligned a;
  if (find_aligned(p, &a, false)) {  // keep the alignment out of realloc's reach: copy
    void* q = bi_malloc(size);
    if (!q) return nullptr;
    std::memcpy(q, p, a.size < size ? a.size : size);
    bi_free(p);
    return q;
  }
  void* q = std::realloc(p, size ? size : 1);
  if (!q) set_errno(kENOMEM);
  return q;
}

size_t AA_SYSV bi_malloc_usable_size(const void* p) {
  if (!p) return 0;
  Aligned a;
  if (find_aligned(const_cast<void*>(p), &a, false)) return a.size;
  return _msize(const_cast<void*>(p));
}

int AA_SYSV bi_posix_memalign(void** out, size_t align, size_t size) {
  if (!power_of_two(align) || align % sizeof(void*)) return kEINVAL;
  int saved = error_number();
  void* p = aligned_alloc_impl(align, size);
  error_number() = saved;  // posix_memalign reports by its result, errno unchanged
  if (!p) return kENOMEM;
  *out = p;
  return 0;
}

void* AA_SYSV bi_memalign(size_t align, size_t size) {
  // bionic: an alignment that is not a power of two is rounded up to one.
  if (align < 16) align = 16;
  if (!power_of_two(align)) {
    size_t a = 16;
    while (a < align) a <<= 1;
    align = a;
  }
  return aligned_alloc_impl(align, size);
}

void* AA_SYSV bi_aligned_alloc(size_t align, size_t size) {
  if (!power_of_two(align)) return set_errno(kEINVAL), nullptr;
  return aligned_alloc_impl(align, size);
}

// android_set_abort_message: the message abort() reports (bionic keeps the first one).
std::mutex g_abort_lock;
std::string g_abort_message;
void AA_SYSV bi_set_abort_message(const char* msg) {
  std::lock_guard<std::mutex> lock(g_abort_lock);
  if (g_abort_message.empty() && msg) g_abort_message = msg;
}
[[noreturn]] void AA_SYSV bi_abort() {
  raise_abort();  // SIGABRT's handler, if any (bionic's abort raises it first)
  std::string message;
  {
    std::lock_guard<std::mutex> lock(g_abort_lock);
    message = g_abort_message;
  }
  fatal(message.empty() ? "abort() called" : "Abort message: '" + message + "'");
}

// sysconf (bionic's sysconf.cpp) for the names code asks about; another valid name of bionic's
// is EINVAL here (not yet).
int64_t AA_SYSV bi_sysconf(int name) {
  MEMORYSTATUSEX mem{};
  mem.dwLength = sizeof(mem);
  switch (name) {
    case 0x00: return 2097152;  // _SC_ARG_MAX: max(min(8 MiB / 4, 3 * 8 MiB / 4), ARG_MAX)
    case 0x06: return 100;      // _SC_CLK_TCK
    case 0x09: return 2048;     // _SC_LINE_MAX
    case 0x0a: return 65536;    // _SC_NGROUPS_MAX
    case 0x0b: return 32768;    // _SC_OPEN_MAX: RLIMIT_NOFILE of an application
    case 0x26: return 1024;     // _SC_IOV_MAX
    case 0x27: case 0x28: return 4096;  // _SC_PAGESIZE, _SC_PAGE_SIZE
    case 0x47: case 0x48: return 1024;  // _SC_GETGR_R_SIZE_MAX, _SC_GETPW_R_SIZE_MAX
    case 0x4b: return 128;      // _SC_THREAD_KEYS_MAX
    case 0x4c: return 16384;    // _SC_THREAD_STACK_MIN (LP64)
    case 0x60: case 0x61: return int64_t(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    case 0x62: return GlobalMemoryStatusEx(&mem) ? int64_t(mem.ullTotalPhys / 4096) : -1;
    case 0x63: return GlobalMemoryStatusEx(&mem) ? int64_t(mem.ullAvailPhys / 4096) : -1;
    case 0x64: return 200809;   // _SC_MONOTONIC_CLOCK
    case 0x6f: return 255;      // _SC_HOST_NAME_MAX
    case 0x94: return 64;       // _SC_LEVEL1_DCACHE_LINESIZE
    default: return fail(kEINVAL);
  }
}

// bionic's errno is *__errno(), per thread.
int* AA_SYSV bi_errno() { return &error_number(); }

}  // namespace

void* allocate(size_t n) { return bi_malloc(n); }
void* reallocate(void* p, size_t n) { return bi_realloc(p, n); }

void add_memory(Table& t) {
  t["malloc"] = addr(&bi_malloc);
  t["free"] = addr(&bi_free);
  t["calloc"] = addr(&bi_calloc);
  t["realloc"] = addr(&bi_realloc);
  t["malloc_usable_size"] = addr(&bi_malloc_usable_size);
  t["posix_memalign"] = addr(&bi_posix_memalign);
  t["memalign"] = addr(&bi_memalign);
  t["aligned_alloc"] = addr(&bi_aligned_alloc);
  t["abort"] = addr(&bi_abort);
  t["android_set_abort_message"] = addr(&bi_set_abort_message);
  t["sysconf"] = addr(&bi_sysconf);
  t["__errno"] = addr(&bi_errno);
}

}  // namespace aa::bionic
