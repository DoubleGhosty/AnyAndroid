// The shims' process state, symbol lookup, errno, fatal errors and the heap.

#include <malloc.h>

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>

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

void attach(Process p) { state() = std::move(p); }

void* lookup(std::string_view name) {
  auto it = table().find(name);
  return it == table().end() ? nullptr : it->second;
}

bool is_system_library(std::string_view name) {
  std::string_view base = basename(name);
  return base == "libc.so" || base == "libm.so" || base == "libdl.so" || base == "liblog.so";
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

[[noreturn]] void AA_SYSV bi_abort() { fatal("abort() called"); }

// bionic's errno is *__errno(), per thread.
int* AA_SYSV bi_errno() { return &error_number(); }

}  // namespace

void* allocate(size_t n) { return bi_malloc(n); }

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
  t["__errno"] = addr(&bi_errno);
}

}  // namespace aa::bionic
