// libdl (dlfcn.h, android/dlext.h) on the attached elf::Linker, with the messages of bionic's linker at
// android-17.0.0_r1 (linker/dlfcn.cpp, linker/linker.cpp): "dlopen failed: ...", "undefined symbol: ...",
// "invalid flags to dlopen: ...". A handle is the elf::Library, or a mark for a system library the shims stand for
// (libc.so...) and for the program (dlopen(nullptr)). dlsym(RTLD_DEFAULT) and RTLD_NEXT depend on the library that
// calls: the one its return address is in, that of the AArch64 code when it is translated.
// Not here: unloading (dlclose only checks its handle), namespaces (ANDROID_DLEXT_USE_NAMESPACE changes nothing),
// the versions of the shims' own symbols (dlvsym takes any of the platform's for them), sharing the pages of
// ANDROID_DLEXT_USE_RELRO, which saves memory.

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "bionic/internal.h"
#include "elf/elf_tls.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

constexpr int kRtldLazy = 0x1, kRtldNow = 0x2, kRtldNoLoad = 0x4, kRtldGlobal = 0x100, kRtldNoDelete = 0x1000;
void* const kRtldDefault = nullptr;
void* const kRtldNext = reinterpret_cast<void*>(-1L);

// android_dlextinfo and its flags.
constexpr uint64_t kReservedAddress = 0x1, kReservedAddressHint = 0x2, kWriteRelro = 0x4, kUseRelro = 0x8, kUseLibraryFd = 0x10,
                   kUseLibraryFdOffset = 0x20, kForceLoad = 0x40, kUseNamespace = 0x200, kReservedAddressRecursive = 0x400;
struct ExtInfo {
  uint64_t flags;
  void* reserved_address;
  size_t reserved_size;
  int relro_fd, library_fd;
  int64_t library_fd_offset;
  void* library_namespace;
};

// The handle of the program (dlopen(nullptr)), and those of the system libraries, by name.
char g_program;
std::map<std::string, char, std::less<>>& system_libraries() {
  static auto* libraries = new std::map<std::string, char, std::less<>>();
  return *libraries;
}
bool is_system_handle(const void* h) {
  for (const auto& [name, mark] : system_libraries()) {
    if (h == &mark) return true;
  }
  return false;
}

std::atomic<int> g_target_sdk{10000};

thread_local std::string t_error;
thread_local bool t_error_set = false;

void set_error(std::string message) {
  constexpr size_t kLongest = 511;  // __BIONIC_DLERROR_BUFFER_SIZE and its zero
  if (message.size() > kLongest) message.resize(kLongest);
  t_error = std::move(message);
  t_error_set = true;
}

[[gnu::format(gnu_printf, 1, 2)]] std::string text(const char* format, ...) {
  char buffer[1024];
  va_list ap;
  va_start(ap, format);
  std::vsnprintf(buffer, sizeof buffer, format, ap);
  va_end(ap);
  return buffer;
}
[[noreturn]] void refuse(const std::string& why) { throw elf::LoadError(why); }

bool is_handle(void* h) {
  if (h == &g_program || is_system_handle(h)) return true;
  elf::Linker* l = process().linker;
  if (!l) return false;
  for (const auto& lib : l->libraries()) {
    if (lib.get() == h) return true;
  }
  return false;
}

// Who calls: the library of the code (null: none), and whether this code is translated.
struct Caller {
  const elf::Library* library = nullptr;
  bool aarch64 = false;
};
Caller caller_at(uintptr_t return_address) {
  elf::Linker* l = process().linker;
  if (!l) return {};
  if (const elf::Library* lib = l->library_at(return_address)) return {lib, false};
  const uintptr_t translated = aarch64_return_address();
  return {translated ? l->library_at(translated) : nullptr, translated != 0};
}

// Reads an open file from `offset` on, up to what a library may be.
std::vector<uint8_t> read_from(vfs::OpenFile& file, uint64_t offset) {
  constexpr uint64_t kLargest = 256u << 20;
  const uint64_t size = file.stat().size;
  std::vector<uint8_t> bytes(size > offset ? size_t(std::min(size - offset, kLargest)) : 0);
  size_t done = 0;
  while (done < bytes.size()) {
    const size_t n = file.read(offset + done, std::span<uint8_t>(bytes).subspan(done));
    if (!n) break;
    done += n;
  }
  bytes.resize(done);
  return bytes;
}

// load_library's checks of ANDROID_DLEXT_USE_LIBRARY_FD. The library is named after the descriptor's file.
elf::LibraryFile library_of(const ExtInfo& info, const std::string& name) {
  const int64_t offset = info.flags & kUseLibraryFdOffset ? info.library_fd_offset : 0;
  const auto o = static_cast<long long>(offset);
  if (offset % 4096 != 0) refuse(text("file offset for the library \"%s\" is not page-aligned: %lld", name.c_str(), o));
  if (offset < 0) refuse(text("file offset for the library \"%s\" is negative: %lld", name.c_str(), o));
  vfs::Vfs* v = process().vfs;
  try {
    if (!v) throw vfs::VfsError{vfs::kEBADF, name};
    const std::shared_ptr<vfs::OpenFile> file = v->open_file(info.library_fd);
    const vfs::VStat st = v->fstat(info.library_fd);
    if (uint64_t(offset) >= st.size) {
      refuse(text("file offset for the library \"%s\" >= file size: %lld >= %lld", name.c_str(), o, static_cast<long long>(st.size)));
    }
    elf::LibraryFile library;
    library.path = v->fd_path(info.library_fd);
    if (!library.path.empty()) library.id = elf::LibraryFile::id_of(library.path, st.ino, uint64_t(offset));
    library.read = [file, offset]() -> std::vector<uint8_t> {
      try {
        return read_from(*file, uint64_t(offset));
      } catch (const vfs::VfsError&) {
        return {};
      }
    };
    return library;
  } catch (const vfs::VfsError& e) {
    refuse(text("unable to stat file for the library \"%s\": %s", name.c_str(), error_text(int(e.err))));
  }
}

// ANDROID_DLEXT_WRITE_RELRO: the pages of PT_GNU_RELRO, relocated, written for the processes that will load the library
// at the same address. ANDROID_DLEXT_USE_RELRO only checks the file.
void share_relro(const elf::Library& lib, const ExtInfo& info) {
  struct Phdr {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
  };
  constexpr uint32_t kGnuRelro = 0x6474e552;
  constexpr uint64_t kPage = 4096;
  const bool write = info.flags & kWriteRelro;
  vfs::Vfs* v = process().vfs;
  try {
    if (!v) throw vfs::VfsError{vfs::kEBADF, lib.name()};
    if (!write) {
      v->fstat(info.relro_fd);
      return;
    }
    for (uint16_t i = 0; i < lib.phnum(); ++i) {
      Phdr ph;
      std::memcpy(&ph, static_cast<const uint8_t*>(lib.phdrs()) + i * sizeof(Phdr), sizeof(Phdr));
      if (ph.type != kGnuRelro) continue;
      const uint64_t from = ph.vaddr & ~(kPage - 1), to = (ph.vaddr + ph.memsz + kPage - 1) & ~(kPage - 1);
      const std::span<const uint8_t> pages(reinterpret_cast<const uint8_t*>(lib.base() + from), size_t(to - from));
      if (v->write(info.relro_fd, pages) != pages.size()) throw vfs::VfsError{vfs::kENOSPC, lib.name()};
      // They are then mapped from the file.
      if ((v->open_flags(info.relro_fd) & vfs::kO_ACCMODE) == vfs::kO_WRONLY) throw vfs::VfsError{vfs::kEACCES, lib.name()};
    }
  } catch (const vfs::VfsError& e) {
    refuse(text("failed %s GNU RELRO section for \"%s\": %s", write ? "serializing" : "mapping", lib.name().c_str(), error_text(int(e.err))));
  }
}

elf::Linker::Options options_of(int flags, const ExtInfo* info) {
  elf::Linker::Options o;
  o.global = (flags & kRtldGlobal) != 0;
  o.loaded_only = (flags & kRtldNoLoad) != 0;
  if (!info) return o;
  if (info->flags & kUseLibraryFd) o.open = [info](const std::string& name) { return library_of(*info, name); };
  o.force = (info->flags & kForceLoad) != 0;
  o.recursive = (info->flags & kReservedAddressRecursive) != 0;
  if (info->flags & (kReservedAddress | kReservedAddressHint)) {
    o.space = {info->reserved_address, info->reserved_size, (info->flags & kReservedAddress) != 0};
  }
  if (info->flags & (kWriteRelro | kUseRelro)) o.linked = [info](const elf::Library& lib) { share_relro(lib, *info); };
  return o;
}

void* dlopen_locked(const char* name, int flags, const ExtInfo* info, uintptr_t return_address) {
  const Caller caller = caller_at(return_address);
  try {
    if (flags & ~(kRtldNow | kRtldLazy | kRtldGlobal | kRtldNoDelete | kRtldNoLoad)) {
      refuse(text("invalid flags to dlopen: %x", unsigned(flags)));
    }
    if (info) {
      constexpr uint64_t kValid = kReservedAddress | kReservedAddressHint | kWriteRelro | kUseRelro | kUseLibraryFd | kUseLibraryFdOffset |
                                  kForceLoad | kUseNamespace | kReservedAddressRecursive;
      const auto f = static_cast<unsigned long long>(info->flags);
      if (info->flags & ~kValid) refuse(text("invalid extended flags to android_dlopen_ext: 0x%llx", f));
      if ((info->flags & kUseLibraryFdOffset) && !(info->flags & kUseLibraryFd)) {
        refuse(text("invalid extended flag combination (ANDROID_DLEXT_USE_LIBRARY_FD_OFFSET without ANDROID_DLEXT_USE_LIBRARY_FD): 0x%llx", f));
      }
      if ((info->flags & kUseNamespace) && !info->library_namespace) {
        refuse("ANDROID_DLEXT_USE_NAMESPACE is set but extinfo->library_namespace is null");
      }
    }
    if (!name) return &g_program;
    if (is_system_library(name)) {
      const char* slash = std::strrchr(name, '/');
      return &system_libraries().try_emplace(slash ? slash + 1 : name).first->second;
    }
    elf::Linker* l = process().linker;
    if (!l) refuse(std::string("library \"") + name + "\" not found");
    elf::Linker::Options options = options_of(flags, info);
    if (caller.library) options.in = caller.library->space();
    return &l->load(name, options);
  } catch (const std::exception& e) {
    set_error(std::string("dlopen failed: ") + e.what());
  }
  return nullptr;
}

// A symbol of the shims. AArch64 code gets the address its imports of that name are bound to, whose calls follow the
// function's arm64 ABI (a va_list, the stand-ins of arm64/guest_abi.h), not the x86_64 function.
void* shim(const char* name, const char* version, const Caller& caller) {
  if (version && std::strncmp(version, "LIB", 3) != 0) return nullptr;  // LIBC, LIBC_N, LIBLOG...
  void* p = lookup(name);
  if (!caller.aarch64) return p;
  return reinterpret_cast<void*>(elf::aarch64_translator()->import(reinterpret_cast<uintptr_t>(p), name));
}

void* dlsym_locked(void* handle, const char* name, const char* version, uintptr_t return_address) {
  if (!name) {
    set_error("dlsym failed: symbol name is null");
    return nullptr;
  }
  elf::Linker* l = process().linker;
  const Caller caller = caller_at(return_address);
  void* p = nullptr;
  if (is_system_handle(handle)) {
    p = shim(name, version, caller);
  } else if (handle == kRtldDefault || handle == kRtldNext || handle == &g_program) {
    // Android's libc.so has its place among the libraries; the shims come last, as when linking.
    const bool next = handle == kRtldNext;
    if (l) p = l->symbol(handle == &g_program ? nullptr : caller.library, next, target_sdk() < 23, name, version);
    if (!p) p = shim(name, version, caller);
  } else if (!is_handle(handle)) {
    set_error(text("dlsym failed: invalid handle: 0x%llx", reinterpret_cast<unsigned long long>(handle)));
    return nullptr;
  } else {
    p = l->symbol(*static_cast<elf::Library*>(handle), name, version);
  }
  // AArch64 code calls a function of an x86_64 library (one of the system image) as it does the shims'.
  if (const elf::Library* from = p && caller.aarch64 && l ? l->library_at(reinterpret_cast<uintptr_t>(p)) : nullptr; from && !from->aarch64()) {
    p = reinterpret_cast<void*>(elf::aarch64_translator()->import(reinterpret_cast<uintptr_t>(p), name));
  }
  if (!p) set_error(std::string("undefined symbol: ") + name + (version ? std::string(", version ") + version : std::string()));
  return p;
}

// The Linker and the VFS it reads are the process's: libdl works under its lock.
void* AA_SYSV bi_dlopen(const char* name, int flags) {
  const auto caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
  return under_lock([&] { return dlopen_locked(name, flags, nullptr, caller); });
}
void* AA_SYSV bi_android_dlopen_ext(const char* name, int flags, const ExtInfo* info) {
  const auto caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
  return under_lock([&] { return dlopen_locked(name, flags, info, caller); });
}
void* AA_SYSV bi_dlsym(void* handle, const char* name) {
  const auto caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
  return under_lock([&] { return dlsym_locked(handle, name, nullptr, caller); });
}
void* AA_SYSV bi_dlvsym(void* handle, const char* name, const char* version) {
  const auto caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
  return under_lock([&] { return dlsym_locked(handle, name, version, caller); });
}
int AA_SYSV bi_android_get_application_target_sdk_version() { return target_sdk(); }

int AA_SYSV bi_dlclose(void* handle) {
  if (!handle || !under_lock([&] { return is_handle(handle); })) {
    set_error(text("dlclose failed: invalid handle: 0x%llx", reinterpret_cast<unsigned long long>(handle)));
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
      v.push_back(PhdrInfo{lib->base(), lib->name().c_str(), lib->phdrs(), lib->phnum(), 0, 0, lib->tls_module(), elf::tls_block(lib->tls_module())});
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

elf::LibraryFile library_file(vfs::Vfs& v, const std::string& path) {
  elf::LibraryFile library;
  try {
    library.path = v.resolve(path);
    const vfs::VStat st = v.stat(library.path);
    if (st.type != vfs::NodeType::kFile) return {};
    library.id = elf::LibraryFile::id_of(library.path, st.ino, 0);
    library.read = [&v, real = library.path]() -> std::vector<uint8_t> {
      try {
        return v.read_file(real, 256u << 20);
      } catch (const vfs::VfsError&) {
        return {};
      }
    };
  } catch (const vfs::VfsError&) {
    return {};
  }
  return library;
}

void set_target_sdk(int version) { g_target_sdk = version ? version : 10000; }
int target_sdk() { return g_target_sdk; }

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
  t["android_dlopen_ext"] = addr(&bi_android_dlopen_ext);
  t["dlsym"] = addr(&bi_dlsym);
  t["dlvsym"] = addr(&bi_dlvsym);
  t["android_get_application_target_sdk_version"] = addr(&bi_android_get_application_target_sdk_version);
  t["dlclose"] = addr(&bi_dlclose);
  t["dlerror"] = addr(&bi_dlerror);
  t["dladdr"] = addr(&bi_dladdr);
}

}  // namespace aa::bionic
