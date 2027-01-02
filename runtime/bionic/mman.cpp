// sys/mman.h on Windows memory: mmap of anonymous memory (VirtualAlloc) and of files (their
// contents read through the VFS at the offset asked; MAP_SHARED writable mappings are written
// back by msync and munmap), munmap of whole mappings or of pages inside one, mprotect, madvise,
// mremap, msync, mlock. Executable mappings are registered with the ELF layer, whose %fs
// corrector then covers code generated at run time. Not here: a shared file mapping does not see
// later writes made through descriptors (no page cache shared with the VFS); MAP_FIXED outside
// a mapping of these shims needs Windows to give that exact address.
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "bionic/internal.h"
#include "elf/elf_tls.h"

namespace aa::bionic {

namespace {

constexpr int kProtRead = 1, kProtWrite = 2, kProtExec = 4;
constexpr int kMapShared = 1, kMapPrivate = 2, kMapFixed = 0x10, kMapAnonymous = 0x20;
constexpr size_t kPage = 4096;
void* const kMapFailed = reinterpret_cast<void*>(-1);

DWORD win_protect(int prot) {
  bool r = prot & kProtRead, w = prot & kProtWrite, x = prot & kProtExec;
  if (x) return w ? PAGE_EXECUTE_READWRITE : (r ? PAGE_EXECUTE_READ : PAGE_EXECUTE);
  if (w) return PAGE_READWRITE;
  return r ? PAGE_READONLY : PAGE_NOACCESS;
}

struct Mapping {
  size_t size = 0;                     // bytes reserved, page multiple
  std::vector<bool> mapped;            // per page: still mapped
  std::shared_ptr<vfs::OpenFile> file; // a MAP_SHARED writable file mapping, else null
  uint64_t offset = 0;
  bool exec_registered = false;
  bool aarch64_code = false;           // some of it was AArch64 code: the translator is told of its end
  // A view of a shared memory section (MAP_SHARED of ashmem, memfd): the view's own base, which
  // may lie below the mapping (Windows maps from offsets aligned to 64 KiB); unmapped whole.
  void* view = nullptr;
};

std::mutex g_lock;
std::map<uintptr_t, Mapping>& mappings() {
  static auto* m = new std::map<uintptr_t, Mapping>();  // never destroyed: unmapped at exit by Windows
  return *m;
}

// The mapping holding `address` (g_lock held), or end().
std::map<uintptr_t, Mapping>::iterator mapping_at(uintptr_t address) {
  auto& m = mappings();
  auto it = m.upper_bound(address);
  if (it == m.begin()) return m.end();
  --it;
  return address < it->first + it->second.size ? it : m.end();
}

size_t round_up(size_t n) { return (n + kPage - 1) & ~(kPage - 1); }

// Memory AArch64 code asks to run code from (a compiler of its own, a loader of its own): code for the translator
// (runtime/arm64), not for this processor. `prot` becomes the protection of the pages, without PROT_EXEC.
bool aarch64_code(int& prot) {
  if (!(prot & kProtExec) || !elf::aarch64_translator() || !called_by_aarch64()) return false;
  prot = (prot & ~kProtExec) | kProtRead;
  return true;
}
// Those pages unmapped or replaced (g_lock held).
void end_code(const Mapping& m, uintptr_t from, uintptr_t to) {
  if (m.aarch64_code) elf::aarch64_translator()->code(from, to, false);
}

// Writes the pages [from, to) of a shared file mapping back to its file (g_lock held).
void write_back(uintptr_t base, Mapping& m, uintptr_t from, uintptr_t to) {
  if (!m.file || from >= to) return;
  uint64_t file_size = 0;
  on_vfs(0, [&](vfs::Vfs&) {
    file_size = m.file->stat().size;
    uint64_t off = m.offset + (from - base);
    if (off >= file_size) return 0;
    size_t n = size_t(std::min<uint64_t>(to - from, file_size - off));  // the file does not grow
    m.file->write(off, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(from), n));
    return 0;
  });
}

void* AA_SYSV bi_mmap(void* addr, size_t length, int prot, int flags, int fd, int64_t offset) {
  if (length == 0 || (offset & int64_t(kPage - 1)) || offset < 0) return set_errno(kEINVAL), kMapFailed;
  bool anonymous = flags & kMapAnonymous;
  bool shared = (flags & 3) == kMapShared;
  if ((flags & 3) != kMapShared && (flags & 3) != kMapPrivate && (flags & 3) != 3) return set_errno(kEINVAL), kMapFailed;
  size_t size = round_up(length);
  std::shared_ptr<vfs::OpenFile> file;
  vfs::MappedPart part;  // what /proc/self/maps says of it
  part.shared = shared;
  if (!anonymous) {
    on_vfs(0, [&](vfs::Vfs& v) {
      const vfs::VStat st = v.fstat(fd);
      part.name = v.fd_path(fd);
      part.offset = uint64_t(offset);
      part.inode = st.ino ? st.ino : 1;
      part.device = st.dev;
      return 0;
    });
    file = on_vfs<std::shared_ptr<vfs::OpenFile>>(nullptr, [&](vfs::Vfs& v) { return v.open_file(fd); });
    if (!file) return kMapFailed;  // EBADF
    if (shared && (prot & kProtWrite)) {
      int32_t mode = on_vfs(-1, [&](vfs::Vfs& v) { return v.open_flags(fd); });
      if (mode < 0 || (mode & vfs::kO_ACCMODE) == vfs::kO_RDONLY) return set_errno(kEACCES), kMapFailed;
    }
  }
  // MAP_SHARED of shared memory (ashmem, memfd, SharedMemory): a view of its section, so that
  // every mapping of it, here or in another process, shares the bytes. Not at a fixed address.
  if (file && shared && file->host_section()) {
    int32_t mask = file->prot_mask();
    if (((prot & kProtWrite) && !(mask & kProtWrite)) || ((prot & kProtRead) && !(mask & kProtRead))) {
      return set_errno(kEPERM), kMapFailed;
    }
    if (flags & kMapFixed) return set_errno(kEINVAL), kMapFailed;
    const bool translated = aarch64_code(prot);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uint64_t aligned = uint64_t(offset) - uint64_t(offset) % si.dwAllocationGranularity, delta = uint64_t(offset) - aligned;
    const DWORD access = ((prot & kProtWrite) ? FILE_MAP_WRITE : FILE_MAP_READ) | ((prot & kProtExec) ? FILE_MAP_EXECUTE : 0);
    void* view = MapViewOfFile(static_cast<HANDLE>(file->host_section()), access,
                               DWORD(aligned >> 32), DWORD(aligned), SIZE_T(size + delta));
    if (!view) return set_errno(kENOMEM), kMapFailed;
    std::lock_guard<std::mutex> lock(g_lock);
    Mapping m;
    m.size = size;
    m.mapped.assign(size / kPage, true);
    m.view = view;
    m.aarch64_code = translated;
    m.exec_registered = (prot & kProtExec) != 0;
    uintptr_t at = reinterpret_cast<uintptr_t>(view) + uintptr_t(delta);
    if (translated) elf::aarch64_translator()->code(at, at + size, true);
    if (m.exec_registered) elf::register_code(at, at + size, "mmap");
    mappings()[at] = std::move(m);
    note_mapping(at, size, std::move(part));
    return reinterpret_cast<void*>(at);
  }
  std::lock_guard<std::mutex> lock(g_lock);
  uintptr_t want = reinterpret_cast<uintptr_t>(addr);
  void* base = nullptr;
  if (flags & kMapFixed) {
    if (want & (kPage - 1)) return set_errno(kEINVAL), kMapFailed;
    auto it = mapping_at(want);
    if (it != mappings().end() && want + size <= it->first + it->second.size) {
      // Inside one of ours: those pages replaced.
      end_code(it->second, want, want + size);
      base = VirtualAlloc(addr, size, MEM_COMMIT, PAGE_READWRITE);
      if (base) {
        for (size_t p = (want - it->first) / kPage; p < (want + size - it->first) / kPage; ++p) it->second.mapped[p] = true;
      }
    } else {
      base = VirtualAlloc(addr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
      if (base) {
        Mapping m;
        m.size = size;
        m.mapped.assign(size / kPage, true);
        mappings()[uintptr_t(base)] = std::move(m);
      }
    }
    if (!base || uintptr_t(base) != want) return set_errno(kENOMEM), kMapFailed;
  } else {
    base = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!base) return set_errno(kENOMEM), kMapFailed;
    Mapping m;
    m.size = size;
    m.mapped.assign(size / kPage, true);
    mappings()[uintptr_t(base)] = std::move(m);
  }
  if (anonymous || !(flags & kMapFixed)) std::memset(base, 0, size);
  if (!anonymous) {
    // The file's bytes from `offset`; beyond its end, zeros (SIGBUS on Linux past the last page).
    std::memset(base, 0, size);
    on_vfs(0, [&](vfs::Vfs&) {
      size_t done = 0;
      while (done < length) {
        size_t n = file->read(uint64_t(offset) + done, std::span<uint8_t>(static_cast<uint8_t*>(base) + done, length - done));
        if (n == 0) break;
        done += n;
      }
      return 0;
    });
    if (shared && (prot & kProtWrite)) {
      auto it = mapping_at(uintptr_t(base));
      it->second.file = file;
      it->second.offset = uint64_t(offset) - (uintptr_t(base) - it->first);
    }
  }
  DWORD old;
  const bool translated = aarch64_code(prot);
  VirtualProtect(base, size, win_protect(prot), &old);
  if (translated) {
    elf::aarch64_translator()->code(uintptr_t(base), uintptr_t(base) + size, true);
    mapping_at(uintptr_t(base))->second.aarch64_code = true;
  }
  if (prot & kProtExec) {
    auto it = mapping_at(uintptr_t(base));
    if (!it->second.exec_registered) {
      elf::register_code(it->first, it->first + it->second.size, "mmap");
      it->second.exec_registered = true;
    }
  }
  note_mapping(uintptr_t(base), size, std::move(part));
  return base;
}

int AA_SYSV bi_munmap(void* addr, size_t length) {
  uintptr_t from = reinterpret_cast<uintptr_t>(addr);
  if ((from & (kPage - 1)) || length == 0) return fail(kEINVAL);
  uintptr_t to = from + round_up(length);
  std::lock_guard<std::mutex> lock(g_lock);
  auto& all = mappings();
  for (auto it = all.begin(); it != all.end();) {
    uintptr_t base = it->first, end = base + it->second.size;
    uintptr_t a = std::max(from, base), b = std::min(to, end);
    if (a >= b) {
      ++it;
      continue;
    }
    Mapping& m = it->second;
    end_code(m, a, b);
    forget_mapping(a, b - a);
    if (m.view) {  // a view of shared memory: unmapped once none of its pages remains
      for (uintptr_t p = a; p < b; p += kPage) m.mapped[(p - base) / kPage] = false;
      if (std::none_of(m.mapped.begin(), m.mapped.end(), [](bool v) { return v; })) {
        if (m.exec_registered) elf::unregister_code(base, end);
        UnmapViewOfFile(m.view);
        it = all.erase(it);
        continue;
      }
      ++it;
      continue;
    }
    write_back(base, m, a, b);
    if (a == base && b == end) {
      if (m.exec_registered) elf::unregister_code(base, end);
      VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE);
      it = all.erase(it);
      continue;
    }
    VirtualFree(reinterpret_cast<void*>(a), b - a, MEM_DECOMMIT);
    for (uintptr_t p = a; p < b; p += kPage) m.mapped[(p - base) / kPage] = false;
    if (std::none_of(m.mapped.begin(), m.mapped.end(), [](bool v) { return v; })) {
      if (m.exec_registered) elf::unregister_code(base, end);
      VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE);
      it = all.erase(it);
      continue;
    }
    ++it;
  }
  return 0;  // unmapping pages that are not mapped is not an error
}

int AA_SYSV bi_mprotect(void* addr, size_t length, int prot) {
  uintptr_t from = reinterpret_cast<uintptr_t>(addr);
  if (from & (kPage - 1)) return fail(kEINVAL);
  DWORD old;
  const bool translated = aarch64_code(prot);
  if (!VirtualProtect(addr, round_up(length), win_protect(prot), &old)) return fail(kENOMEM);
  if (const elf::AArch64Translator* t = elf::aarch64_translator(); t && !(prot & kProtExec)) {
    t->executable(from, from + round_up(length), translated);
    if (translated) {
      std::lock_guard<std::mutex> lock(g_lock);
      if (auto it = mapping_at(from); it != mappings().end()) it->second.aarch64_code = true;
    }
  }
  if (prot & kProtExec) {
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = mapping_at(from);
    if (it != mappings().end() && !it->second.exec_registered) {
      elf::register_code(it->first, it->first + it->second.size, "mmap");
      it->second.exec_registered = true;
    }
  }
  return 0;
}

// madvise: MADV_DONTNEED (4) and MADV_FREE (8) on private anonymous memory read back zeros
// after it; the other advice is accepted without effect, as hints.
int AA_SYSV bi_madvise(void* addr, size_t length, int advice) {
  uintptr_t from = reinterpret_cast<uintptr_t>(addr);
  if (from & (kPage - 1)) return fail(kEINVAL);
  if (advice == 4) {
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(addr, &info, sizeof info) && (info.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) {
      std::memset(addr, 0, round_up(length));
      std::lock_guard<std::mutex> lock(g_lock);
      if (auto it = mapping_at(from); it != mappings().end() && it->second.aarch64_code && elf::aarch64_translator()->is_code(from)) {
        elf::aarch64_translator()->code(from, from + round_up(length), true);  // what was translated of it is gone
      }
    }
    return 0;
  }
  if (advice < 0 || advice > 100) return fail(kEINVAL);
  return 0;
}

int AA_SYSV bi_msync(void* addr, size_t length, int) {
  uintptr_t from = reinterpret_cast<uintptr_t>(addr);
  if (from & (kPage - 1)) return fail(kEINVAL);
  std::lock_guard<std::mutex> lock(g_lock);
  auto it = mapping_at(from);
  if (it == mappings().end()) return fail(kENOMEM);
  write_back(it->first, it->second, from, std::min(from + round_up(length), it->first + it->second.size));
  return 0;
}

// mremap: shrinking unmaps the tail; growing moves an anonymous mapping (MREMAP_MAYMOVE, 1) to a
// new one with its contents, else ENOMEM.
void* AA_SYSV bi_mremap(void* old_addr, size_t old_size, size_t new_size, int flags, ...) {
  uintptr_t from = reinterpret_cast<uintptr_t>(old_addr);
  if ((from & (kPage - 1)) || new_size == 0) return set_errno(kEINVAL), kMapFailed;
  old_size = round_up(old_size);
  new_size = round_up(new_size);
  if (new_size <= old_size) {
    if (new_size < old_size) bi_munmap(reinterpret_cast<void*>(from + new_size), old_size - new_size);
    return old_addr;
  }
  if (!(flags & 1)) return set_errno(kENOMEM), kMapFailed;
  DWORD prot = PAGE_READWRITE;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = mapping_at(from);
    if (it == mappings().end() || it->second.file) return set_errno(kEFAULT), kMapFailed;
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(old_addr, &info, sizeof info)) prot = info.Protect;
  }
  int p = prot == PAGE_READONLY ? kProtRead : prot == PAGE_NOACCESS ? 0 : kProtRead | kProtWrite;
  if (const elf::AArch64Translator* t = elf::aarch64_translator(); t && t->is_code(from)) p |= kProtExec;
  void* to = bi_mmap(nullptr, new_size, kProtRead | kProtWrite, kMapPrivate | kMapAnonymous, -1, 0);
  if (to == kMapFailed) return to;
  std::memcpy(to, old_addr, old_size);
  bi_munmap(old_addr, old_size);
  bi_mprotect(to, new_size, p);
  return to;
}

int AA_SYSV bi_mlock(const void*, size_t) { return 0; }
int AA_SYSV bi_getpagesize() { return int(kPage); }

}  // namespace

// memfd_create and libandroid's ASharedMemory: shared memory,
// whose MAP_SHARED mappings share their bytes, also with another process that receives the
// descriptor.
int AA_SYSV bi_memfd_create(const char* name, unsigned flags) {
  constexpr size_t kLongestName = 249;
  if (!name) return fail(kEFAULT);
  if (strnlen(name, kLongestName + 1) > kLongestName) return fail(kEINVAL);
  const int close_on_exec = flags & 1 ? vfs::kO_CLOEXEC : 0;  // MFD_CLOEXEC; MFD_ALLOW_SEALING: no seals here
  const std::string path = "/memfd:" + std::string(name) + " (deleted)";
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(vfs::shared_memory(0), vfs::kO_RDWR | close_on_exec, path); });
}
int AA_SYSV bi_ashared_create(const char* name, size_t size) {
  (void)name;
  if (size == 0) return set_errno(kEINVAL), -1;
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(vfs::shared_memory(size), vfs::kO_RDWR | vfs::kO_CLOEXEC, "/dev/ashmem"); });
}
size_t AA_SYSV bi_ashared_get_size(int fd) {
  return on_vfs(size_t(0), [&](vfs::Vfs& v) {
    std::shared_ptr<vfs::OpenFile> f = v.open_file(fd);
    return f && f->host_section() ? size_t(f->stat().size) : size_t(0);
  });
}
int AA_SYSV bi_ashared_set_prot(int fd, int prot) {
  return on_vfs(-1, [&](vfs::Vfs& v) {
    std::shared_ptr<vfs::OpenFile> f = v.open_file(fd);
    if (!f || !f->host_section()) return set_errno(kEINVAL), -1;
    return f->set_prot_mask(prot & 7) ? 0 : (set_errno(kEINVAL), -1);
  });
}

void add_mman(Table& t) {
  t["memfd_create"] = addr(&bi_memfd_create);
  t["ASharedMemory_create"] = addr(&bi_ashared_create);
  t["ASharedMemory_getSize"] = addr(&bi_ashared_get_size);
  t["ASharedMemory_setProt"] = addr(&bi_ashared_set_prot);
  t["mmap"] = addr(&bi_mmap);
  t["mmap64"] = addr(&bi_mmap);
  t["munmap"] = addr(&bi_munmap);
  t["mprotect"] = addr(&bi_mprotect);
  t["madvise"] = addr(&bi_madvise);
  t["msync"] = addr(&bi_msync);
  t["mremap"] = addr(&bi_mremap);
  t["mlock"] = addr(&bi_mlock);
  t["munlock"] = addr(&bi_mlock);
  t["getpagesize"] = addr(&bi_getpagesize);
}

}  // namespace aa::bionic
