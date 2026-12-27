// libdl (dlfcn.h) on the attached elf::Linker, with the messages of bionic's linker at
// android-17.0.0_r1 (linker/dlfcn.cpp, linker/linker.cpp): "dlopen failed: ...",
// "undefined symbol: ...", "invalid flags to dlopen: ...". A handle is the elf::Library; the
// system libraries the shims stand for (libc.so...) and dlopen(nullptr) give handles whose
// symbols are every loaded library's then the shims'. Libraries are not unloaded: dlclose only
// checks its handle.
// Not here: dladdr's symbol name, android_dlopen_ext, namespaces.

#include <algorithm>
#include <cstdio>
#include <exception>
#include <string>

#include <vector>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

constexpr int kRtldLazy = 0x1, kRtldNow = 0x2, kRtldNoLoad = 0x4, kRtldGlobal = 0x100, kRtldNoDelete = 0x1000;
void* const kRtldDefault = nullptr;
void* const kRtldNext = reinterpret_cast<void*>(-1L);

// The handle of the process's global scope (dlopen(nullptr), libc.so...).
char g_global_handle;

thread_local std::string t_error;
thread_local bool t_error_set = false;

void set_error(std::string message) {
  t_error = std::move(message);
  t_error_set = true;
}

bool is_handle(void* h) {
  if (h == &g_global_handle) return true;
  elf::Linker* l = process().linker;
  if (!l) return false;
  for (const auto& lib : l->libraries()) {
    if (lib.get() == h) return true;
  }
  return false;
}

// Every loaded library in load order, then the shims.
void* global_symbol(const char* name, const elf::Library* after = nullptr) {
  bool searching = after == nullptr;
  if (elf::Linker* l = process().linker) {
    for (const auto& lib : l->libraries()) {
      if (!searching) {
        searching = lib.get() == after;
        continue;
      }
      if (void* p = lib->symbol(name)) return p;
    }
  }
  return lookup(name);
}

void* dlopen_locked(const char* name, int flags) {
  if (flags & ~(kRtldNow | kRtldLazy | kRtldGlobal | kRtldNoDelete | kRtldNoLoad)) {
    char hex[16];
    std::snprintf(hex, sizeof(hex), "%x", unsigned(flags));
    set_error(std::string("dlopen failed: invalid flags to dlopen: ") + hex);
    return nullptr;
  }
  if (!name || is_system_library(name)) return &g_global_handle;
  elf::Linker* l = process().linker;
  if (!l) {
    set_error(std::string("dlopen failed: library \"") + name + "\" not found");
    return nullptr;
  }
  if (elf::Library* loaded = l->find_loaded(name)) return loaded;
  if (flags & kRtldNoLoad) {
    set_error(std::string("dlopen failed: library \"") + name + "\" wasn't loaded and RTLD_NOLOAD prevented it");
    return nullptr;
  }
  try {
    return &l->load(name);
  } catch (const elf::LoadError& e) {
    set_error(std::string("dlopen failed: ") + e.what());
  } catch (const std::exception& e) {
    set_error(std::string("dlopen failed: ") + e.what());
  }
  return nullptr;
}

// What dlsym gives AArch64 code for a function of the shims: the address its imports of that name
// are bound to, whose calls follow the function's arm64 ABI (a va_list, the stand-ins of
// arm64/guest_abi.h), not the x86_64 function. A caller outside every library is a translated one.
void* for_caller(void* p, const char* name, uintptr_t caller) {
  elf::Linker* l = process().linker;
  const elf::AArch64Translator* translator = elf::aarch64_translator();
  if (!l || !translator || l->library_at(caller) || l->library_at(reinterpret_cast<uintptr_t>(p))) return p;
  const auto& all = l->libraries();
  if (std::none_of(all.begin(), all.end(), [](const auto& lib) { return lib->aarch64(); })) return p;
  return reinterpret_cast<void*>(translator->import(reinterpret_cast<uintptr_t>(p), name));
}

void* dlsym_locked(void* handle, const char* name, uintptr_t caller) {
  if (!name) {
    set_error("dlsym failed: symbol name is null");
    return nullptr;
  }
  void* p = nullptr;
  if (handle == kRtldDefault || handle == &g_global_handle) {
    p = global_symbol(name);
  } else if (handle == kRtldNext) {
    // The libraries loaded after the caller's, then the shims.
    elf::Linker* l = process().linker;
    elf::Library* from = l ? l->library_at(caller) : nullptr;
    p = from ? global_symbol(name, from) : lookup(name);
  } else if (!is_handle(handle)) {
    char text[64];
    std::snprintf(text, sizeof(text), "dlsym failed: invalid handle: %p", handle);
    set_error(text);
    return nullptr;
  } else {
    p = process().linker->symbol(*static_cast<elf::Library*>(handle), name);
  }
  p = for_caller(p, name, caller);
  if (!p) set_error(std::string("undefined symbol: ") + name);
  return p;
}

// The Linker and the VFS it reads are the process's: libdl works under its lock.
void* AA_SYSV bi_dlopen(const char* name, int flags) {
  return under_lock([&] { return dlopen_locked(name, flags); });
}
void* AA_SYSV bi_dlsym(void* handle, const char* name) {
  uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
  return under_lock([&] { return dlsym_locked(handle, name, caller); });
}

int AA_SYSV bi_dlclose(void* handle) {
  if (!handle || !under_lock([&] { return is_handle(handle); })) {
    char text[64];
    std::snprintf(text, sizeof(text), "dlclose failed: invalid handle: %p", handle);
    set_error(text);
    return -1;
  }
  return 0;  // kept loaded (bionic also keeps libraries marked RTLD_NODELETE or still referenced)
}

char* AA_SYSV bi_dlerror() {
  if (!t_error_set) return nullptr;
  t_error_set = false;  // reported once, as bionic's
  return t_error.data();
}

// Dl_info: dli_fname, dli_fbase, dli_sname, dli_saddr.
struct DlInfo {
  const char* fname;
  void* fbase;
  const char* sname;
  void* saddr;
};

int AA_SYSV bi_dladdr(const void* address, DlInfo* info) {
  elf::Linker* l = process().linker;
  elf::Library* lib = l ? under_lock([&] { return l->library_at(reinterpret_cast<uintptr_t>(address)); }) : nullptr;
  if (!lib) return 0;
  info->fname = lib->name().c_str();
  info->fbase = reinterpret_cast<void*>(lib->start());
  const auto symbol = lib->symbol_at(reinterpret_cast<uintptr_t>(address));
  info->sname = symbol ? symbol->first : nullptr;
  info->saddr = symbol ? reinterpret_cast<void*>(symbol->second) : nullptr;
  return 1;
}

// dl_iterate_phdr: one call per loaded library, in load order, with bionic's dl_phdr_info
// (the API 30 fields included); the C++ unwinder finds .eh_frame_hdr through it.
struct PhdrInfo {
  uint64_t addr;
  const char* name;
  const void* phdr;
  uint16_t phnum;
  unsigned long long adds, subs;
  size_t tls_modid;
  void* tls_data;
};
int AA_SYSV bi_dl_iterate_phdr(int(AA_SYSV* callback)(PhdrInfo*, size_t, void*), void* data) {
  elf::Linker* l = process().linker;
  if (!l) return 0;
  std::vector<PhdrInfo> infos = under_lock([&] {
    std::vector<PhdrInfo> v;
    for (const auto& lib : l->libraries()) {
      v.push_back(PhdrInfo{lib->base(), lib->name().c_str(), lib->phdrs(), lib->phnum(), 0, 0, lib->tls_module(), nullptr});
    }
    for (auto& i : v) i.adds = v.size();
    return v;
  });
  for (PhdrInfo& info : infos) {
    if (int r = callback(&info, sizeof(PhdrInfo), data)) return r;
  }
  return 0;
}

}  // namespace

std::string code_place(uint64_t address) {
  elf::Linker* l = process().linker;
  elf::Library* lib = l ? l->library_at(uintptr_t(address)) : nullptr;
  if (!lib) return {};
  char text[64];
  std::snprintf(text, sizeof text, "+0x%llx", static_cast<unsigned long long>(address - lib->base()));
  std::string place = lib->name() + text;
  if (const auto symbol = lib->symbol_at(uintptr_t(address))) {
    std::snprintf(text, sizeof text, "+%llu)", static_cast<unsigned long long>(address - symbol->second));
    place += std::string(" (") + symbol->first + text;
  }
  return place;
}

void add_dl(Table& t) {
  t["dl_iterate_phdr"] = addr(&bi_dl_iterate_phdr);
  t["dlopen"] = addr(&bi_dlopen);
  t["dlsym"] = addr(&bi_dlsym);
  t["dlclose"] = addr(&bi_dlclose);
  t["dlerror"] = addr(&bi_dlerror);
  t["dladdr"] = addr(&bi_dladdr);
}

}  // namespace aa::bionic
