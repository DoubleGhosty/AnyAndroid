// The shims' process state, symbol lookup, errno, fatal errors and the heap.

#include <windows.h>
#include <malloc.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bionic/internal.h"
#include "common/log.h"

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
    add_print(t);
    add_memory_streams(t);
    add_files(t);
    add_paths(t);
    add_directories(t);
    add_file_tree(t);
    add_glob(t);
    add_terminals(t);
    add_threads(t);
    add_search(t);
    add_random(t);
    add_options(t);
    add_system(t);
    add_users(t);
    add_barriers(t);
    add_time(t);
    add_timers(t);
    add_kernel(t);
    add_calendar(t);
    add_log(t);
    add_cfi(t);
    add_dl(t);
    add_scan(t);
    add_pthread(t);
    add_mman(t);
    add_net(t);
    add_resolver(t);
    add_netdb(t);
    add_platform(t);
    add_unwind(t);
    add_process(t);
    add_children(t);
    add_syscalls(t);
    add_signals(t);
    add_zlib(t);
    add_gzfile(t);
    add_regex(t);
    add_jnigraphics(t);
    add_looper(t);
    add_performance(t);
    add_multinetwork(t);
    add_choreographer(t);
    add_wide(t);
    add_iconv(t);
    add_locale(t);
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

namespace {
std::recursive_mutex g_process_lock;  // of a process that brings none
std::mutex g_abort_lock;
std::string g_abort_message;  // android_set_abort_message's
}  // namespace

void set_abort_message(const char* message) {
  std::lock_guard<std::mutex> lock(g_abort_lock);
  if (g_abort_message.empty() && message) g_abort_message = message;
}

void with_process_lock(const std::function<void()>& work) {
  if (state().locked) return state().locked(work);
  std::lock_guard<std::recursive_mutex> lock(g_process_lock);
  work();
}

void attach(Process p) {
  {
    std::lock_guard<std::recursive_mutex> lock(g_process_lock);  // a thread of the last one may still close a descriptor
    state() = std::move(p);
  }
  {
    std::lock_guard<std::mutex> lock(g_abort_lock);
    g_abort_message.clear();
  }
  seed_environment();
  publish_process_view([] { return process().environment; });
  forget_registered();
  forget_loggers();
  watch_library_faults();
}

void* lookup(std::string_view name) {
  auto it = table().find(name);
  if (it != table().end()) return it->second;
  return state().symbols ? state().symbols(name) : nullptr;
}

bool is_system_library(std::string_view name) {
  std::string_view base = basename(name);
  // A path elsewhere: a library of the application, whatever its name.
  if (name.starts_with("/") && !name.starts_with("/system") && !name.starts_with("/apex/") && !name.starts_with("/vendor/")) return false;
  // The NDK's platform libraries are always there on a phone: a .so that names them loads, and an
  // import the shims do not provide fails as bionic reports it ("cannot locate symbol").
  // libstdc++.so: bionic's minimal C++ runtime, which an NDK library may still name; what it
  // imports from it must be among the shims.
  for (const char* lib : {"libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libstdc++.so", "libandroid.so", "libnativewindow.so",
                          "libjnigraphics.so", "libEGL.so", "libGLESv1_CM.so", "libGLESv2.so", "libGLESv3.so", "libmediandk.so", "libcamera2ndk.so", "libOpenSLES.so", "libaaudio.so",
                          "libnativehelper.so",
                          "libstatssocket.so"}) {  // the statsd APEX's: events dropped (log.cpp)
    if (base == lib) return true;
  }
  return false;
}

int& error_number() {
  thread_local int value = 0;
  return value;
}

void fatal(const std::string& what) {
  const std::string message = what + crash_details();
  if (state().fatal) state().fatal(message);
  aa::log::print_error("F/libc: %s\n", message.c_str());
  std::abort();
}

void fortify_fatal(const std::string& message) { fatal("FORTIFY: " + message); }
void check_count(const char* function, const char* what, size_t n) {
  if (n > size_t(INT64_MAX)) fortify_fatal(std::string(function) + ": " + what + " " + std::to_string(n) + " > SSIZE_MAX");
}
void check_access(const char* function, const char* access, size_t n, size_t buffer) {
  if (n <= buffer) return;
  fortify_fatal(std::string(function) + ": prevented " + std::to_string(n) + "-byte " + access + " " + std::to_string(buffer) +
                "-byte buffer");
}

// --- the heap -----------------------------------------------------------------------------------
// malloc is the host's (16-byte aligned on x86_64, as bionic's). A larger alignment is
// over-allocated and recorded, so that free, realloc and malloc_usable_size know its block.

namespace {

struct Aligned {
  void* raw;
  size_t size;
};
std::recursive_mutex g_aligned_lock;  // recursive: malloc_iterate's callback, after malloc_disable
std::unordered_map<void*, Aligned>& aligned_blocks() {
  static std::unordered_map<void*, Aligned> m;
  return m;
}

bool find_aligned(void* p, Aligned* out, bool erase) {
  std::lock_guard<std::recursive_mutex> lock(g_aligned_lock);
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
  std::lock_guard<std::recursive_mutex> lock(g_aligned_lock);
  aligned_blocks()[p] = {raw, size};
  return p;
}

bool power_of_two(size_t v) { return v && !(v & (v - 1)); }

std::atomic<bool> g_zeroed{false};  // mallopt(M_BIONIC_ZERO_INIT, 1)
std::atomic<bool> g_decay_time{false};

void* AA_SYSV bi_malloc(size_t size) {
  if (!size) size = 1;
  void* p = g_zeroed.load(std::memory_order_relaxed) ? std::calloc(1, size) : std::malloc(size);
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

void* AA_SYSV bi_reallocarray(void* p, size_t n, size_t size) {
  size_t bytes;
  if (__builtin_mul_overflow(n, size, &bytes)) return set_errno(kENOMEM), nullptr;
  return bi_realloc(p, bytes);
}
void AA_SYSV bi_free_sized(void* p, size_t) { bi_free(p); }
void AA_SYSV bi_free_aligned_sized(void* p, size_t, size_t) { bi_free(p); }

// mallopt: 1 when the option is known. What tunes scudo (decay, purge, caches, memory tagging) has no
// effect on the host's heap, but for a purge, which gives its free memory back; memory given out
// zeroed is done here (bi_malloc). No heap tagging on this processor: only its absence is accepted.
int AA_SYSV bi_mallopt(int option, int value) {
  constexpr int kDecayTime = -100, kPurge = -101, kMemtagTuning = -102, kDisableMemInit = -103, kPurgeAll = -104,
                kPurgeFast = -105, kCacheCount = -200, kCacheSize = -201, kTsdsCount = -202, kZeroInit = -203,
                kTaggingLevel = -204, kLogStats = -205;
  switch (option) {
    case kPurge: case kPurgeAll: case kPurgeFast: _heapmin(); return 1;
    case kZeroInit: g_zeroed = value != 0; return 1;
    case kTaggingLevel: return value == 0;
    case kDecayTime: g_decay_time = value > 0; return 1;
    case kMemtagTuning: case kDisableMemInit: case kCacheCount: case kCacheSize: case kTsdsCount:
    case kLogStats: return 1;
    default: return 0;
  }
}

// bionic's struct mallinfo (malloc.h; mallinfo2 is the same symbol): ten size_t, 80 bytes, returned in
// memory. The shims' malloc is the C runtime's, on its heap: the committed bytes of its regions
// (arena), the blocks in use (uordblks; those outside every region, allocated apart by the system,
// also in hblkhd), the free blocks (fordblks, their count in ordblks). The unused fields stay 0.
struct Mallinfo {
  uint64_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost;
};
static_assert(sizeof(Mallinfo) == 80);
Mallinfo AA_SYSV bi_mallinfo() {
  Mallinfo m{};
  HANDLE heap = reinterpret_cast<HANDLE>(_get_heap_handle());
  if (HeapLock(heap)) {
    PROCESS_HEAP_ENTRY e{};
    uintptr_t first = 0, last = 0;  // the current region's blocks
    while (HeapWalk(heap, &e)) {
      const uintptr_t at = reinterpret_cast<uintptr_t>(e.lpData);
      if (e.wFlags & PROCESS_HEAP_REGION) {
        m.arena += e.Region.dwCommittedSize;
        first = reinterpret_cast<uintptr_t>(e.Region.lpFirstBlock);
        last = reinterpret_cast<uintptr_t>(e.Region.lpLastBlock);
      } else if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY) {
        m.uordblks += e.cbData;
        if (at < first || at >= last) m.hblkhd += e.cbData;
      } else if (!(e.wFlags & PROCESS_HEAP_UNCOMMITTED_RANGE)) {
        m.fordblks += e.cbData;
        ++m.ordblks;
      }
    }
    HeapUnlock(heap);
  }
  m.usmblks = m.arena + m.hblkhd;
  return m;
}

// malloc_disable: the other threads wait before they allocate or free, until malloc_enable; the calling one
// may walk the blocks (malloc_iterate).
void AA_SYSV bi_malloc_disable() {
  g_aligned_lock.lock();
  HeapLock(reinterpret_cast<HANDLE>(_get_heap_handle()));
}
void AA_SYSV bi_malloc_enable() {
  HeapUnlock(reinterpret_cast<HANDLE>(_get_heap_handle()));
  g_aligned_lock.unlock();
}
// The blocks in use in [base, base + size), as malloc gave them.
int AA_SYSV bi_malloc_iterate(uintptr_t base, size_t size, void(AA_SYSV* callback)(uintptr_t, size_t, void*), void* arg) {
  bi_malloc_disable();
  std::unordered_map<void*, std::pair<void*, size_t>> aligned;
  for (const auto& [p, a] : aligned_blocks()) aligned[a.raw] = {p, a.size};
  std::vector<std::pair<uintptr_t, size_t>> blocks;
  size_t count = 0;
  const HANDLE heap = reinterpret_cast<HANDLE>(_get_heap_handle());
  PROCESS_HEAP_ENTRY e{};
  while (HeapWalk(heap, &e)) count += (e.wFlags & PROCESS_HEAP_ENTRY_BUSY) != 0;
  blocks.reserve(count + 1);  // no allocation during the walk
  e = {};
  while (HeapWalk(heap, &e)) {
    if (!(e.wFlags & PROCESS_HEAP_ENTRY_BUSY) || blocks.size() == blocks.capacity()) continue;
    const auto it = aligned.find(e.lpData);
    const auto at = reinterpret_cast<uintptr_t>(it == aligned.end() ? e.lpData : it->second.first);
    if (at - base < size && e.lpData != blocks.data()) blocks.push_back({at, it == aligned.end() ? size_t(e.cbData) : it->second.second});
  }
  for (const auto& [at, length] : blocks) callback(at, length, arg);
  bi_malloc_enable();
  return 0;
}
// malloc_info: scudo's lines, a count for each size of its small blocks.
void AA_SYSV count_block(uintptr_t, size_t size, void* sizes) {
  if (size <= 65536) ++(*static_cast<std::map<size_t, size_t>*>(sizes))[size];
}
int AA_SYSV bi_malloc_info(int, void* file) {
  std::map<size_t, size_t> sizes;
  bi_malloc_iterate(0, SIZE_MAX, &count_block, &sizes);
  std::string text = "<malloc version=\"scudo-1\">\n";
  for (const auto& [size, n] : sizes) text += "<alloc size=\"" + std::to_string(size) + "\" count=\"" + std::to_string(n) + "\"/>\n";
  text += "</malloc>\n";
  reinterpret_cast<int(AA_SYSV*)(const char*, void*)>(lookup("fputs"))(text.c_str(), file);
  return 0;
}
// No record of where a block was allocated (libc_malloc_debug).
int64_t AA_SYSV bi_malloc_backtrace(void*, uintptr_t*, size_t) { return 0; }

// android_set_abort_message: the message abort() reports (bionic keeps the first one).
void AA_SYSV bi_set_abort_message(const char* msg) { set_abort_message(msg); }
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

bool decay_time_enabled() { return g_decay_time; }

void* allocate(size_t n) { return bi_malloc(n); }
void* reallocate(void* p, size_t n) { return bi_realloc(p, n); }

void add_memory(Table& t) {
  t["malloc"] = addr(&bi_malloc);
  t["free"] = addr(&bi_free);
  t["calloc"] = addr(&bi_calloc);
  t["realloc"] = addr(&bi_realloc);
  t["reallocarray"] = addr(&bi_reallocarray);
  t["free_sized"] = addr(&bi_free_sized);
  t["free_aligned_sized"] = addr(&bi_free_aligned_sized);
  t["mallopt"] = addr(&bi_mallopt);
  t["mallinfo"] = addr(&bi_mallinfo);
  t["malloc_disable"] = addr(&bi_malloc_disable);
  t["malloc_enable"] = addr(&bi_malloc_enable);
  t["malloc_iterate"] = addr(&bi_malloc_iterate);
  t["malloc_info"] = addr(&bi_malloc_info);
  t["malloc_backtrace"] = addr(&bi_malloc_backtrace);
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
