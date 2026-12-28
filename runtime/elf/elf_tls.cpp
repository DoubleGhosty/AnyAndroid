#define _CRT_RAND_S  // rand_s
#include "elf/elf_tls.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

#include "common/log.h"

namespace aa::elf {

namespace {

// --- Bionic's thread area -----------------------------------------------------------------------

constexpr uint32_t kTebTlsSlots = 0x1480;  // TEB.TlsSlots (x64): 64 pointers, then TlsExpansionSlots
constexpr DWORD kDirectTlsSlots = 64;

struct ThreadArea {
  uintptr_t slots[kBionicTlsSlots] = {};
};

struct Indices {
  DWORD index[kBionicTlsSlots] = {};
  bool direct = true;  // every index addresses TEB.TlsSlots (< 64)
};

const Indices& indices() {
  static const Indices ids = [] {
    Indices i;
    for (int k = 0; k < kBionicTlsSlots; ++k) {
      i.index[k] = TlsAlloc();
      if (i.index[k] == TLS_OUT_OF_INDEXES || i.index[k] >= kDirectTlsSlots) i.direct = false;
    }
    return i;
  }();
  return ids;
}

thread_local std::unique_ptr<ThreadArea> t_area;

// --- Code ranges and patched sites --------------------------------------------------------------

struct CodeRange {
  uintptr_t end;
  std::string library;
};

// The registries are never destroyed: libraries unregister from their destructors, which may run
// at exit after function-local statics built later than the process's Linker would be gone.
std::mutex g_code_lock;  // the ranges, the patched sites, the patching itself
std::map<uintptr_t, CodeRange>& code_ranges() {
  static auto* m = new std::map<uintptr_t, CodeRange>();
  return *m;
}
std::set<uintptr_t>& patched_sites() {  // instruction addresses
  static auto* s = new std::set<uintptr_t>();
  return *s;
}
std::set<uintptr_t>& reported_sites() {
  static auto* s = new std::set<uintptr_t>();
  return *s;
}

// The range holding `address` (g_code_lock held), or nullptr.
const std::pair<const uintptr_t, CodeRange>* range_of(uintptr_t address) {
  auto& m = code_ranges();
  auto it = m.upper_bound(address);
  if (it == m.begin()) return nullptr;
  --it;
  return address < it->second.end ? &*it : nullptr;
}

// Rewrites the %fs access at `site` to read the thread's Windows slot of the same bionic slot.
// The address field is written first, the prefix last: a thread running the instruction in
// between still addresses %fs, faults, and waits for the lock (g_code_lock held).
bool patch(uintptr_t site, const FsAccess& a) {
  const Indices& ids = indices();
  if (!ids.direct) return false;
  uint64_t slot = a.address / 8;
  uint64_t target = kTebTlsSlots + 8 * uint64_t(ids.index[slot]) + a.address % 8;
  uint8_t* code = reinterpret_cast<uint8_t*>(site);
  DWORD old;
  if (!VirtualProtect(code, a.length, PAGE_EXECUTE_READWRITE, &old)) return false;
  if (a.width == 4) {
    uint32_t v = uint32_t(target);
    std::memcpy(code + a.displacement, &v, 4);
  } else {
    std::memcpy(code + a.displacement, &target, 8);
  }
  code[a.prefix] = 0x65;  // %gs
  DWORD ignored;
  VirtualProtect(code, a.length, old, &ignored);
  FlushInstructionCache(GetCurrentProcess(), code, a.length);
  patched_sites().insert(site);
  return true;
}

LONG CALLBACK on_fault(EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD* r = e->ExceptionRecord;
  if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
  const uintptr_t rip = uintptr_t(e->ContextRecord->Rip);
  const uint64_t fault = uint64_t(r->ExceptionInformation[1]);
  std::lock_guard<std::mutex> guard(g_code_lock);
  const auto* range = range_of(rip);
  if (!range) return EXCEPTION_CONTINUE_SEARCH;  // not a library's code
  if (patched_sites().count(rip)) return EXCEPTION_CONTINUE_EXECUTION;  // patched meanwhile: run it again
  size_t avail = size_t(std::min<uintptr_t>(15, range->second.end - rip));
  std::optional<FsAccess> a = decode_fs_access(reinterpret_cast<const uint8_t*>(rip), avail);
  if (a && a->address == fault && a->address < 8 * uint64_t(kBionicTlsSlots)) {
    attach_thread();
    if (patch(rip, *a)) return EXCEPTION_CONTINUE_EXECUTION;
  }
  if (a && reported_sites().insert(rip).second) {
    aa::log::print_error("[AnyAndroid] accès %%fs non pris en charge dans %s (+0x%llx, adresse 0x%llx)\n",
                         range->second.library.c_str(), static_cast<unsigned long long>(rip - range->first),
                         static_cast<unsigned long long>(fault));
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

bool is_library_code(uintptr_t address) {
  std::lock_guard<std::mutex> guard(g_code_lock);
  return range_of(address) != nullptr;
}

namespace {

void install_handler() {
  static std::once_flag once;
  std::call_once(once, [] { AddVectoredExceptionHandler(1, on_fault); });
}

// --- ELF TLS modules ----------------------------------------------------------------------------

struct Module {
  const uint8_t* image = nullptr;
  size_t file_size = 0, mem_size = 0, align = 1;
  bool alive = false;
};

std::mutex g_tls_lock;
std::vector<Module>& modules() {  // by id - 1; ids are never reused (never destroyed, as above)
  static auto* m = new std::vector<Module>();
  return *m;
}

struct Blocks {
  std::vector<void*> by_module;
  ~Blocks() {
    for (void* b : by_module) _aligned_free(b);
  }
};
thread_local Blocks t_blocks;

}  // namespace

// --- Public API ---------------------------------------------------------------------------------

namespace {
uintptr_t random_guard() {
  unsigned int lo = 0, hi = 0;
  if (rand_s(&lo) != 0 || rand_s(&hi) != 0) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    lo = unsigned(c.QuadPart) ^ GetCurrentProcessId();
    hi = unsigned(uint64_t(c.QuadPart) >> 32) ^ 0x9e3779b9u;
  }
  return (uintptr_t(hi) << 32) | lo;
}
std::atomic<uintptr_t>& guard_value() {
  static std::atomic<uintptr_t> guard{random_guard()};
  return guard;
}
}  // namespace

uintptr_t stack_guard() { return guard_value(); }
void* stack_guard_variable() { return &guard_value(); }
AA_SYSV void reset_stack_guard() {
  attach_thread();
  guard_value() = random_guard();
  t_area->slots[kTlsSlotStackGuard] = stack_guard();
  if (const DWORD index = indices().index[kTlsSlotStackGuard]; index != TLS_OUT_OF_INDEXES) {
    TlsSetValue(index, reinterpret_cast<void*>(stack_guard()));
  }
}

void commit_stack(size_t room) {
  constexpr uintptr_t kPage = 4096;
  auto* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
  const auto committed = reinterpret_cast<uintptr_t>(tib->StackLimit);  // the lowest page in use; the guard page is below
  const auto here = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
  if (here - committed >= room) return;
  ULONG_PTR low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  // Windows keeps the last pages: the one never used, its guard page, and what an overflow's handler runs on.
  const uintptr_t least = low + 8 * kPage;
  const uintptr_t wanted = here - low > room ? std::max(least, (here - room) & ~(kPage - 1)) : least;
  if (wanted >= committed) return;
  // As its own handling of the guard page does, for all the pages at once: they are only counted, not touched.
  DWORD before = 0;
  if (!VirtualAlloc(reinterpret_cast<void*>(wanted - kPage), committed - wanted + kPage, MEM_COMMIT, PAGE_READWRITE) ||
      !VirtualProtect(reinterpret_cast<void*>(wanted), committed - wanted, PAGE_READWRITE, &before) ||
      !VirtualProtect(reinterpret_cast<void*>(wanted - kPage), kPage, PAGE_READWRITE | PAGE_GUARD, &before)) {
    return;  // no memory left: page by page, as before
  }
  tib->StackLimit = reinterpret_cast<void*>(wanted);
}

void attach_thread() {
  commit_stack(size_t(1) << 20);
  if (t_area) return;
  const Indices& ids = indices();
  t_area = std::make_unique<ThreadArea>();
  t_area->slots[kTlsSlotSelf] = reinterpret_cast<uintptr_t>(t_area.get());
  t_area->slots[kTlsSlotStackGuard] = stack_guard();
  for (int k = 0; k < kBionicTlsSlots; ++k) {
    if (ids.index[k] != TLS_OUT_OF_INDEXES) TlsSetValue(ids.index[k], reinterpret_cast<void*>(t_area->slots[k]));
  }
}

uintptr_t thread_pointer() {
  attach_thread();
  return reinterpret_cast<uintptr_t>(t_area.get());
}

void register_code(uintptr_t begin, uintptr_t end, const std::string& library) {
  install_handler();
  std::lock_guard<std::mutex> guard(g_code_lock);
  code_ranges()[begin] = CodeRange{end, library};
}

void unregister_code(uintptr_t begin, uintptr_t end) {
  std::lock_guard<std::mutex> guard(g_code_lock);
  code_ranges().erase(begin);
  auto& sites = patched_sites();
  sites.erase(sites.lower_bound(begin), sites.lower_bound(end));
  auto& reported = reported_sites();
  reported.erase(reported.lower_bound(begin), reported.lower_bound(end));
}

size_t patched_fs_sites() {
  std::lock_guard<std::mutex> guard(g_code_lock);
  return patched_sites().size();
}

std::optional<FsAccess> decode_fs_access(const uint8_t* c, size_t n) {
  size_t i = 0;
  std::optional<size_t> fs;
  bool address32 = false;
  for (; i < n && i < 14; ++i) {  // legacy prefixes
    uint8_t b = c[i];
    if (b == 0x64) fs = i;
    else if (b == 0x67) address32 = true;
    else if (b != 0x66 && b != 0xF2 && b != 0xF3 && b != 0x2E && b != 0x36 && b != 0x3E && b != 0x26 && b != 0x65 && b != 0xF0) break;
  }
  if (!fs || i >= n) return std::nullopt;
  if ((c[i] & 0xF0) == 0x40 && ++i >= n) return std::nullopt;  // REX
  uint8_t op = c[i++];
  FsAccess a;
  a.prefix = *fs;
  if (op >= 0xA0 && op <= 0xA3) {  // mov between the accumulator and moffs
    a.width = address32 ? 4 : 8;
    if (i + a.width > n) return std::nullopt;
    a.displacement = i;
    a.address = 0;
    std::memcpy(&a.address, c + i, a.width);
    a.length = i + a.width;
    return a;
  }
  if (op == 0x0F) {
    if (i >= n) return std::nullopt;
    uint8_t op2 = c[i++];
    if ((op2 == 0x38 || op2 == 0x3A) && i++ >= n) return std::nullopt;
  }
  if (i + 6 > n) return std::nullopt;
  uint8_t modrm = c[i], sib = c[i + 1];
  // mod 00, r/m 100 (SIB), SIB without index (100) and without base (101): [disp32].
  if ((modrm & 0xC7) != 0x04 || (sib & 0x3F) != 0x25) return std::nullopt;
  int32_t disp;
  std::memcpy(&disp, c + i + 2, 4);
  a.width = 4;
  a.displacement = i + 2;
  a.address = address32 ? uint64_t(uint32_t(disp)) : uint64_t(int64_t(disp));
  a.length = i + 6;
  return a;
}

size_t register_tls_module(const void* image, size_t file_size, size_t mem_size, size_t align) {
  std::lock_guard<std::mutex> guard(g_tls_lock);
  Module m;
  m.image = static_cast<const uint8_t*>(image);
  m.file_size = file_size;
  m.mem_size = mem_size;
  m.align = align ? align : 1;
  m.alive = true;
  modules().push_back(m);
  return modules().size();
}

void unregister_tls_module(size_t id) {
  std::lock_guard<std::mutex> guard(g_tls_lock);
  if (id && id <= modules().size()) modules()[id - 1].alive = false;
}

namespace {
std::atomic<TlsListener> g_tls_created{nullptr}, g_tls_destroyed{nullptr};
}  // namespace

void set_tls_listeners(TlsListener created, TlsListener destroyed) {
  g_tls_created = created;
  g_tls_destroyed = destroyed;
}

void for_each_tls_block(const std::function<void(void*, void*, size_t)>& f) {
  const std::vector<void*> blocks = t_blocks.by_module;
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (!blocks[i]) continue;
    size_t size = 0;
    {
      std::lock_guard<std::mutex> guard(g_tls_lock);
      size = modules()[i].mem_size;
    }
    f(blocks[i], static_cast<uint8_t*>(blocks[i]) + size, i + 1);
  }
}

void free_tls_blocks() {
  if (const TlsListener destroyed = g_tls_destroyed) {
    for_each_tls_block([&](void* begin, void* end, size_t) { destroyed(begin, end); });
  }
  for (void* block : t_blocks.by_module) _aligned_free(block);
  t_blocks.by_module.clear();
}

AA_SYSV void* tls_get_addr(const TlsIndex* index) {
  size_t id = size_t(index->module);
  std::vector<void*>& blocks = t_blocks.by_module;
  if (id && id <= blocks.size() && blocks[id - 1]) return static_cast<uint8_t*>(blocks[id - 1]) + index->offset;
  Module m;
  {
    std::lock_guard<std::mutex> guard(g_tls_lock);
    if (id && id <= modules().size()) m = modules()[id - 1];
  }
  if (!m.alive) {
    aa::log::print_error("[AnyAndroid] __tls_get_addr : module TLS %zu inconnu ou déchargé\n", id);
    std::abort();
  }
  size_t align = std::max<size_t>(m.align, alignof(std::max_align_t));
  void* block = _aligned_malloc(std::max<size_t>(m.mem_size, 1), align);
  if (!block) {
    aa::log::print_error("[AnyAndroid] __tls_get_addr : mémoire insuffisante (%zu octets)\n", m.mem_size);
    std::abort();
  }
  std::memcpy(block, m.image, m.file_size);
  std::memset(static_cast<uint8_t*>(block) + m.file_size, 0, m.mem_size - m.file_size);
  if (blocks.size() < id) blocks.resize(id, nullptr);
  blocks[id - 1] = block;
  if (const TlsListener created = g_tls_created) created(block, static_cast<uint8_t*>(block) + m.mem_size);
  return static_cast<uint8_t*>(block) + index->offset;
}
void* tls_block(size_t module) {
  const std::vector<void*>& blocks = t_blocks.by_module;
  return module && module <= blocks.size() ? blocks[module - 1] : nullptr;
}

}  // namespace aa::elf
