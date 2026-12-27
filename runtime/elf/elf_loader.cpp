#include "elf/elf_loader.h"

#include <windows.h>

#include "elf/elf_tls.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <set>

namespace aa::elf {

namespace {

// --- ELF-64 structures (System V gABI, x86_64 psABI) --------------------------------------------

struct Ehdr {
  uint8_t ident[16];
  uint16_t type, machine;
  uint32_t version;
  uint64_t entry, phoff, shoff;
  uint32_t flags;
  uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct Phdr {
  uint32_t type, flags;
  uint64_t offset, vaddr, paddr, filesz, memsz, align;
};
struct Dyn {
  int64_t tag;
  uint64_t val;
};
struct ElfSym {
  uint32_t name;
  uint8_t info, other;
  uint16_t shndx;
  uint64_t value, size;
};
struct Rela {
  uint64_t offset, info;
  int64_t addend;
};
static_assert(sizeof(Ehdr) == 64 && sizeof(Phdr) == 56 && sizeof(Dyn) == 16 && sizeof(ElfSym) == 24 && sizeof(Rela) == 24);

constexpr uint16_t kEtDyn = 3, kEmX8664 = 62, kEmAArch64 = 183;
constexpr uint32_t kPtLoad = 1, kPtDynamic = 2, kPtTls = 7, kPtGnuRelro = 0x6474e552;
constexpr uint32_t kPfX = 1, kPfW = 2;
constexpr int64_t kDtNull = 0, kDtNeeded = 1, kDtPltRelSz = 2, kDtHash = 4, kDtStrTab = 5, kDtSymTab = 6, kDtRela = 7,
                  kDtRelaSz = 8, kDtRelaEnt = 9, kDtStrSz = 10, kDtSymEnt = 11, kDtInit = 12, kDtFini = 13,
                  kDtSoname = 14, kDtRel = 17, kDtPltRel = 20, kDtTextRel = 22, kDtJmpRel = 23, kDtInitArray = 25,
                  kDtFiniArray = 26, kDtInitArraySz = 27, kDtFiniArraySz = 28, kDtRelrSz = 35, kDtRelr = 36,
                  kDtGnuHash = 0x6ffffef5, kDtAndroidRel = 0x6000000f, kDtAndroidRela = 0x60000011,
                  kDtAndroidRelaSz = 0x60000012, kDtAndroidRelr = 0x6fffe000, kDtAndroidRelrSz = 0x6fffe001;
constexpr uint32_t kRNone = 0, kR64 = 1, kRCopy = 5, kRGlobDat = 6, kRJumpSlot = 7, kRRelative = 8,
                   kRDtpMod64 = 16, kRDtpOff64 = 17, kRTpOff64 = 18, kRIRelative = 37;
// AArch64 (ELF for the Arm 64-bit Architecture, "Dynamic relocations").
constexpr uint32_t kRA64Abs64 = 257, kRA64GlobDat = 1025, kRA64JumpSlot = 1026, kRA64Relative = 1027,
                   kRA64TlsDtpMod = 1028, kRA64TlsDtpRel = 1029, kRA64TlsTpRel = 1030, kRA64TlsDesc = 1031,
                   kRA64IRelative = 1032;
constexpr uint8_t kStbLocal = 0, kStbGlobal = 1, kStbWeak = 2, kSttTls = 6, kSttGnuIfunc = 10;
constexpr uint64_t kPage = 4096;

// The AArch64 translator (ADR-013), when the arm64 module installed it.
const AArch64Translator* g_aarch64 = nullptr;

uint64_t page_floor(uint64_t v) { return v & ~(kPage - 1); }
uint64_t page_ceil(uint64_t v) { return (v + kPage - 1) & ~(kPage - 1); }

[[noreturn]] void fail(const std::string& name, const std::string& what) { throw LoadError("\"" + name + "\" : " + what); }

struct FileView {
  std::span<const uint8_t> data;
  std::string name;
  template <typename T>
  T read(uint64_t offset) const {
    if (offset > data.size() || sizeof(T) > data.size() - offset) fail(name, "fichier tronqué");
    T v;
    std::memcpy(&v, data.data() + offset, sizeof(T));
    return v;
  }
};

// Header and program headers, checked.
struct Parsed {
  Ehdr eh;
  std::vector<Phdr> ph;
};

Parsed parse(const FileView& f) {
  Parsed p;
  if (f.data.size() < sizeof(Ehdr) || std::memcmp(f.data.data(), "\x7f" "ELF", 4) != 0) fail(f.name, "pas un fichier ELF");
  p.eh = f.read<Ehdr>(0);
  if (p.eh.ident[4] != 2) fail(f.name, "ELF 32 bits (classe " + std::to_string(p.eh.ident[4]) + "), ELF 64 bits attendu");
  if (p.eh.ident[5] != 1) fail(f.name, "ELF gros-boutiste, petit-boutiste attendu");
  if (p.eh.machine != kEmX8664 && !(p.eh.machine == kEmAArch64 && g_aarch64)) {
    fail(f.name, "machine ELF " + std::to_string(p.eh.machine) + " (x86_64, 62, attendue : ARM et AArch64 ne sont pas exécutés)");
  }
  if (p.eh.type != kEtDyn) fail(f.name, "type ELF " + std::to_string(p.eh.type) + ", bibliothèque partagée (ET_DYN) attendue");
  if (p.eh.phentsize != sizeof(Phdr) || p.eh.phnum == 0) fail(f.name, "en-têtes de programme invalides");
  for (uint16_t i = 0; i < p.eh.phnum; ++i) p.ph.push_back(f.read<Phdr>(p.eh.phoff + uint64_t(i) * sizeof(Phdr)));
  return p;
}

// File offset of a virtual address, through the PT_LOAD segments (nullopt-like: UINT64_MAX).
uint64_t file_offset(const Parsed& p, uint64_t vaddr) {
  for (const Phdr& ph : p.ph) {
    if (ph.type == kPtLoad && vaddr >= ph.vaddr && vaddr < ph.vaddr + ph.filesz) return ph.offset + (vaddr - ph.vaddr);
  }
  return UINT64_MAX;
}

// SLEB128 stream of Android's packed relocations.
struct Sleb {
  const uint8_t* p;
  const uint8_t* end;
  const std::string& name;
  int64_t next() {
    uint64_t v = 0;
    unsigned shift = 0;
    uint8_t b;
    do {
      if (p >= end) fail(name, "relocations empaquetées tronquées");
      b = *p++;
      if (shift < 64) v |= uint64_t(b & 0x7f) << shift;
      shift += 7;
    } while (b & 0x80);
    if (shift < 64 && (b & 0x40)) v |= ~uint64_t(0) << shift;
    return int64_t(v);
  }
};

uint32_t gnu_hash(std::string_view s) {
  uint32_t h = 5381;
  for (unsigned char c : s) h = h * 33 + c;
  return h;
}

uint32_t sysv_hash(std::string_view s) {
  uint32_t h = 0;
  for (unsigned char c : s) {
    h = (h << 4) + c;
    uint32_t g = h & 0xf0000000;
    if (g) h ^= g >> 24;
    h &= ~g;
  }
  return h;
}

using IfuncResolver = uintptr_t(AA_SYSV*)();
using InitFn = void(AA_SYSV*)(int, char**, char**);
using FiniFn = void(AA_SYSV*)();

// An IFUNC resolver, in the code of the library: x86_64 (System V, no argument) or AArch64 (the translator, with
// AT_HWCAP and an __ifunc_arg_t as bionic's __bionic_call_ifunc_resolver passes them).
uintptr_t call_resolver(bool aarch64, uintptr_t fn) {
  if (!aarch64) return reinterpret_cast<IfuncResolver>(fn)();
  // _size, then AT_HWCAP, AT_HWCAP2, AT_HWCAP3 and AT_HWCAP4.
  static const uint64_t arg[5] = {sizeof arg, g_aarch64->hwcap, 0, 0, 0};
  const uint64_t args[] = {g_aarch64->hwcap | uint64_t(1) << 62 /* _IFUNC_ARG_HWCAP */, reinterpret_cast<uintptr_t>(arg)};
  return uintptr_t(g_aarch64->run(fn, std::span<const uint64_t>(args)));
}

}  // namespace

// --- read_dynamic_info --------------------------------------------------------------------------

DynamicInfo read_dynamic_info(std::span<const uint8_t> file) {
  FileView f{file, "ELF"};
  Parsed p = parse(f);
  DynamicInfo info;
  const Phdr* dyn = nullptr;
  for (const Phdr& ph : p.ph) {
    if (ph.type == kPtDynamic) dyn = &ph;
  }
  if (!dyn) return info;
  std::vector<uint64_t> needed;
  uint64_t strtab = 0, strsz = 0, soname = UINT64_MAX;
  for (uint64_t off = dyn->offset; off + sizeof(Dyn) <= dyn->offset + dyn->filesz; off += sizeof(Dyn)) {
    Dyn d = f.read<Dyn>(off);
    if (d.tag == kDtNull) break;
    if (d.tag == kDtNeeded) needed.push_back(d.val);
    if (d.tag == kDtStrTab) strtab = d.val;
    if (d.tag == kDtStrSz) strsz = d.val;
    if (d.tag == kDtSoname) soname = d.val;
  }
  uint64_t base = file_offset(p, strtab);
  auto str = [&](uint64_t at) {
    if (base == UINT64_MAX || at >= strsz) fail(f.name, "table de chaînes invalide");
    std::string s;
    for (uint64_t i = at; i < strsz; ++i) {
      char c = char(f.read<uint8_t>(base + i));
      if (!c) return s;
      s.push_back(c);
    }
    fail(f.name, "chaîne sans fin");
  };
  for (uint64_t n : needed) info.needed.push_back(str(n));
  if (soname != UINT64_MAX) info.soname = str(soname);
  return info;
}

// --- Library ------------------------------------------------------------------------------------

struct Library::Sym : ElfSym {};

std::unique_ptr<Library> Library::load(std::span<const uint8_t> file, std::string name, const ImportResolver& resolve,
                                       const TlsResolver& resolve_tls) {
  FileView f{file, name};
  Parsed p = parse(f);
  std::unique_ptr<Library> lib(new Library());
  lib->aarch64_ = p.eh.machine == kEmAArch64;
  lib->name_ = name;

  uint64_t lo = UINT64_MAX, hi = 0;
  const Phdr* dyn = nullptr;
  const Phdr* tls = nullptr;
  for (const Phdr& ph : p.ph) {
    if (ph.type == kPtTls) {
      if (tls) fail(name, "plusieurs segments PT_TLS");
      if (ph.filesz > ph.memsz) fail(name, "segment PT_TLS plus grand dans le fichier qu'en mémoire");
      if (ph.align > kPage) fail(name, "alignement de PT_TLS supérieur à une page");
      tls = &ph;
    }
    if (ph.type == kPtDynamic) dyn = &ph;
    if (ph.type != kPtLoad) continue;
    if (ph.filesz > ph.memsz) fail(name, "segment PT_LOAD plus grand dans le fichier qu'en mémoire");
    if (ph.offset > file.size() || ph.filesz > file.size() - ph.offset) fail(name, "segment PT_LOAD hors du fichier");
    if (ph.memsz > (uint64_t(1) << 40) || ph.vaddr > (uint64_t(1) << 40)) fail(name, "segment PT_LOAD démesuré");
    lo = std::min(lo, page_floor(ph.vaddr));
    hi = std::max(hi, page_ceil(ph.vaddr + ph.memsz));
  }
  if (lo >= hi) fail(name, "aucun segment PT_LOAD");
  if (!dyn) fail(name, "pas de segment PT_DYNAMIC");
  lib->size_ = size_t(hi - lo);
  lib->min_vaddr_ = uintptr_t(lo);
  lib->mapping_ = VirtualAlloc(nullptr, lib->size_, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  if (!lib->mapping_) fail(name, "mémoire insuffisante pour projeter " + std::to_string(lib->size_) + " octets");
  lib->base_ = reinterpret_cast<uintptr_t>(lib->mapping_) - uintptr_t(lo);
  const uintptr_t base = lib->base_;
  for (const Phdr& ph : p.ph) {
    if (ph.type == kPtLoad && ph.filesz) std::memcpy(reinterpret_cast<void*>(base + ph.vaddr), file.data() + ph.offset, ph.filesz);
  }
  // The program headers as the loaded image holds them (PT_PHDR, else the PT_LOAD whose file
  // range covers them), else a copy: what dl_iterate_phdr reports.
  lib->phnum_ = p.eh.phnum;
  const uint64_t phsize = uint64_t(p.eh.phnum) * sizeof(Phdr);
  for (const Phdr& ph : p.ph) {
    if (ph.type == 6 /* PT_PHDR */) lib->phdr_ = reinterpret_cast<const void*>(base + ph.vaddr);
  }
  for (const Phdr& ph : p.ph) {
    if (!lib->phdr_ && ph.type == kPtLoad && p.eh.phoff >= ph.offset && p.eh.phoff + phsize <= ph.offset + ph.filesz) {
      lib->phdr_ = reinterpret_cast<const void*>(base + ph.vaddr + (p.eh.phoff - ph.offset));
    }
  }
  if (!lib->phdr_) {
    lib->phdr_copy_.assign(file.data() + p.eh.phoff, file.data() + p.eh.phoff + phsize);
    lib->phdr_ = lib->phdr_copy_.data();
  }

  const uintptr_t map_lo = base + lo, map_hi = base + hi;
  auto in_map = [&](uint64_t vaddr, uint64_t len) {
    uintptr_t a = base + uintptr_t(vaddr);
    if (a < map_lo || a > map_hi || len > map_hi - a) fail(name, "table dynamique hors de la projection");
    return a;
  };
  // ELF TLS: the segment's template (in the mapping) is the library's module.
  if (tls) {
    uintptr_t image = in_map(tls->vaddr, tls->filesz);
    lib->tls_module_ = register_tls_module(reinterpret_cast<const void*>(image), size_t(tls->filesz),
                                           size_t(tls->memsz), size_t(tls->align));
  }

  // Dynamic section.
  uint64_t rela = 0, relasz = 0, jmprel = 0, pltrelsz = 0, arela = 0, arelasz = 0, relr = 0, relrsz = 0;
  uint64_t strtab = 0, symtab = 0;
  std::vector<uint64_t> needed;
  uint64_t soname = UINT64_MAX;
  uintptr_t dyn_at = in_map(dyn->vaddr, dyn->memsz);
  for (size_t i = 0; (i + 1) * sizeof(Dyn) <= dyn->memsz; ++i) {
    Dyn d;
    std::memcpy(&d, reinterpret_cast<const void*>(dyn_at + i * sizeof(Dyn)), sizeof(Dyn));
    if (d.tag == kDtNull) break;
    switch (d.tag) {
      case kDtNeeded: needed.push_back(d.val); break;
      case kDtSoname: soname = d.val; break;
      case kDtStrTab: strtab = d.val; break;
      case kDtStrSz: lib->strsz_ = size_t(d.val); break;
      case kDtSymTab: symtab = d.val; break;
      case kDtSymEnt: if (d.val != sizeof(ElfSym)) fail(name, "DT_SYMENT inattendu"); break;
      case kDtHash: lib->sysv_hash_ = reinterpret_cast<const uint32_t*>(in_map(d.val, 8)); break;
      case kDtGnuHash: lib->gnu_hash_ = reinterpret_cast<const uint32_t*>(in_map(d.val, 16)); break;
      case kDtRela: rela = d.val; break;
      case kDtRelaSz: relasz = d.val; break;
      case kDtRelaEnt: if (d.val != sizeof(Rela)) fail(name, "DT_RELAENT inattendu"); break;
      case kDtJmpRel: jmprel = d.val; break;
      case kDtPltRelSz: pltrelsz = d.val; break;
      case kDtPltRel: if (d.val != uint64_t(kDtRela)) fail(name, "DT_PLTREL autre que DT_RELA"); break;
      case kDtAndroidRela: arela = d.val; break;
      case kDtAndroidRelaSz: arelasz = d.val; break;
      case kDtRelr: case kDtAndroidRelr: relr = d.val; break;
      case kDtRelrSz: case kDtAndroidRelrSz: relrsz = d.val; break;
      case kDtInit: lib->init_ = base + d.val; break;
      case kDtFini: lib->fini_ = base + d.val; break;
      case kDtInitArray: lib->init_array_ = base + d.val; break;
      case kDtFiniArray: lib->fini_array_ = base + d.val; break;
      case kDtInitArraySz: lib->init_array_count_ = size_t(d.val / 8); break;
      case kDtFiniArraySz: lib->fini_array_count_ = size_t(d.val / 8); break;
      case kDtRel: case kDtAndroidRel: fail(name, "relocations REL (sans addende) invalides en x86_64");
      case kDtTextRel: fail(name, "relocations de texte (DT_TEXTREL) refusées, comme par bionic");
      default: break;
    }
  }
  if (!strtab || !symtab) fail(name, "DT_STRTAB ou DT_SYMTAB absent");
  if (!lib->gnu_hash_ && !lib->sysv_hash_) fail(name, "ni DT_GNU_HASH ni DT_HASH");
  lib->strtab_ = reinterpret_cast<const char*>(in_map(strtab, lib->strsz_));
  lib->symtab_ = reinterpret_cast<const uint8_t*>(in_map(symtab, sizeof(ElfSym)));
  if (lib->init_array_) in_map(lib->init_array_ - base, lib->init_array_count_ * 8);
  if (lib->fini_array_) in_map(lib->fini_array_ - base, lib->fini_array_count_ * 8);
  auto str = [&](uint64_t at) -> std::string {
    if (at >= lib->strsz_) fail(name, "nom hors de la table de chaînes");
    return std::string(lib->strtab_ + at, strnlen(lib->strtab_ + at, lib->strsz_ - at));
  };
  for (uint64_t n : needed) lib->needed_.push_back(str(n));
  if (soname != UINT64_MAX) lib->soname_ = str(soname);

  // Page protections: the union of the flags of the segments sharing a page. The code has its own before the
  // relocations, whose IFUNC resolvers run it; the rest stays writable until they are done.
  const size_t pages = lib->size_ / kPage;
  std::vector<uint32_t> page_flags(pages, 0);
  for (const Phdr& ph : p.ph) {
    if (ph.type != kPtLoad || !ph.memsz) continue;
    for (uint64_t a = page_floor(ph.vaddr); a < page_ceil(ph.vaddr + ph.memsz); a += kPage) page_flags[(a - lo) / kPage] |= ph.flags | 4;
  }
  // Each run of pages with the same flags, among those `wanted` takes.
  auto protect = [&](auto&& wanted) {
    for (size_t i = 0, j; i < pages; i = j) {
      const uint32_t flags = page_flags[i];
      for (j = i + 1; j < pages && page_flags[j] == flags; ++j) {
      }
      if (!wanted(flags)) continue;
      const uintptr_t from = reinterpret_cast<uintptr_t>(lib->mapping_) + i * kPage, to = from + (j - i) * kPage;
      const bool code = (flags & kPfX) != 0;
      const DWORD prot = !flags                     ? PAGE_NOACCESS
                         : code && !lib->aarch64_ ? ((flags & kPfW) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ)
                         : (flags & kPfW)           ? PAGE_READWRITE
                                                    : PAGE_READONLY;
      DWORD old;
      if (!VirtualProtect(reinterpret_cast<void*>(from), to - from, prot, &old)) fail(name, "VirtualProtect a échoué");
      if (!code) continue;
      // x86_64: where %fs accesses are patched on their first run (elf_tls.h). AArch64 code is read by the translator,
      // never run by the host, which faults there: it is given to it.
      lib->code_.emplace_back(from, to);
      if (lib->aarch64_) {
        g_aarch64->code(from, to, true);
      } else {
        register_code(from, to, name);
      }
    }
  };
  FlushInstructionCache(GetCurrentProcess(), lib->mapping_, lib->size_);
  protect([](uint32_t flags) { return (flags & kPfX) != 0; });

  // Symbols of relocations, each resolved once. The strong ones not found are gathered: the load
  // fails once the relocations are read, before any code of the library runs.
  std::vector<std::string> missing;
  std::vector<std::pair<bool, uintptr_t>> resolved;
  auto symbol_value = [&](uint32_t index) -> uintptr_t {
    if (index < resolved.size() && resolved[index].first) return resolved[index].second;
    in_map(symtab + uint64_t(index) * sizeof(ElfSym), sizeof(ElfSym));
    ElfSym s;
    std::memcpy(&s, lib->symtab_ + size_t(index) * sizeof(ElfSym), sizeof(ElfSym));
    uint8_t bind = s.info >> 4, type = s.info & 0xf;
    uintptr_t v = 0;
    if (s.shndx != 0) {  // defined here
      v = base + s.value;
      if (type == kSttGnuIfunc && missing.empty()) v = call_resolver(lib->aarch64_, v);
    } else {
      std::string sym = str(s.name);
      void* found = resolve ? resolve(sym) : nullptr;
      // The host's functions are x86_64 code: AArch64 code calls them through trampolines (or
      // the translator's stand-ins, which may exist where the host has nothing).
      if (lib->aarch64_) found = reinterpret_cast<void*>(g_aarch64->import(reinterpret_cast<uintptr_t>(found), sym));
      if (found) {
        v = reinterpret_cast<uintptr_t>(found);
      } else if (bind != kStbWeak) {
        missing.push_back(std::move(sym));
      }
    }
    (void)kStbLocal;
    (void)kStbGlobal;
    if (index >= resolved.size()) resolved.resize(index + 1);
    resolved[index] = {true, v};
    return v;
  };
  // The symbol of a TLS relocation, as bionic's process_relocation_impl finds it: index 0 is
  // this library; a local symbol is refused; otherwise the definition here or in a dependency
  // (an unresolved weak one is absent: module 0, offset 0). Same checks and messages.
  struct TlsTarget {
    bool found = false;
    size_t module = 0;
    uint64_t value = 0;
    std::string library, symbol;
  };
  auto tls_target = [&](uint32_t index, uint32_t type) -> TlsTarget {
    TlsTarget t;
    if (index == 0) {
      t.found = true;
      t.library = name;
    } else {
      in_map(symtab + uint64_t(index) * sizeof(ElfSym), sizeof(ElfSym));
      ElfSym s;
      std::memcpy(&s, lib->symtab_ + size_t(index) * sizeof(ElfSym), sizeof(ElfSym));
      t.symbol = str(s.name);
      uint8_t sym_type = s.info & 0xf;
      if ((s.info >> 4) == kStbLocal) {
        if (sym_type == 3 /* STT_SECTION */) {
          fail(name, "unexpected TLS reference to local section in \"" + name + "\": sym type 3, rel type " + std::to_string(type));
        }
        fail(name, "unexpected TLS reference to local symbol \"" + t.symbol + "\" in \"" + name + "\": sym type " +
                       std::to_string(sym_type) + ", rel type " + std::to_string(type));
      }
      bool is_tls = sym_type == kSttTls;
      if (s.shndx != 0) {
        t.found = true;
        t.library = name;
        t.value = s.value;
      } else if (std::optional<TlsSymbol> d = resolve_tls ? resolve_tls(t.symbol) : std::nullopt) {
        t.found = true;
        t.library = d->library;
        t.module = d->module;
        t.value = d->value;
        is_tls = d->is_tls;
        if (!t.module) {
          fail(name, "TLS relocation refers to symbol \"" + t.symbol + "\" in solib \"" + t.library + "\" with no TLS segment");
        }
      } else if ((s.info >> 4) != kStbWeak) {
        fail(name, "cannot locate symbol \"" + t.symbol + "\" referenced by \"" + name + "\"");
      }
      if (t.found && !is_tls) {
        fail(name, "reference to non-TLS symbol \"" + t.symbol + "\" from TLS relocation in \"" + name + "\"");
      }
    }
    if (t.found && t.library == name) {
      if (!lib->tls_module_) {
        fail(name, "TLS relocation refers to symbol \"" + t.symbol + "\" in solib \"" + name + "\" with no TLS segment");
      }
      t.module = lib->tls_module_;
    }
    return t;
  };
  // A relocation of the code itself, without the DT_TEXTREL that says so: bionic would crash there.
  auto writable = [&](uintptr_t at) {
    for (const uintptr_t a : {at, at + 7}) {
      if ((page_flags[(a - map_lo) / kPage] & (kPfX | kPfW)) == kPfX) fail(name, "relocation dans du code en lecture seule");
    }
  };
  auto apply = [&](uint64_t offset, uint64_t info, int64_t addend) {
    uint32_t type = uint32_t(info), index = uint32_t(info >> 32);
    if (type == kRNone) return;
    if (lib->aarch64_) {
      if (type == kRA64TlsDesc) {
        // A TLS descriptor (two words): the translator's resolver, then the variable's TlsIndex
        // (module 0 with the addend for an unresolved weak symbol, as bionic's
        // tlsdesc_resolver_unresolved_weak).
        TlsTarget t = tls_target(index, type);
        auto* idx = lib->tls_descriptors_
                        .emplace_back(std::make_unique<std::pair<uint64_t, uint64_t>>(
                            t.found ? t.module : 0, (t.found ? t.value : 0) + uint64_t(addend)))
                        .get();
        uintptr_t where = in_map(offset, 16);
        writable(where);
        const uint64_t desc[2] = {g_aarch64->tls_descriptor, reinterpret_cast<uintptr_t>(idx)};
        std::memcpy(reinterpret_cast<void*>(where), desc, 16);
        return;
      }
      // The same relocations under their AArch64 numbers.
      switch (type) {
        case kRA64Relative: type = kRRelative; break;
        case kRA64Abs64: type = kR64; break;
        case kRA64GlobDat: type = kRGlobDat; break;
        case kRA64JumpSlot: type = kRJumpSlot; break;
        case kRA64IRelative: type = kRIRelative; break;
        case kRA64TlsDtpMod: type = kRDtpMod64; break;
        case kRA64TlsDtpRel: type = kRDtpOff64; break;
        case kRA64TlsTpRel: type = kRTpOff64; break;
        default: fail(name, "type de relocation AArch64 non pris en charge : " + std::to_string(type));
      }
    }
    uintptr_t where = in_map(offset, 8);
    uint64_t value;
    switch (type) {
      case kRRelative: value = base + uint64_t(addend); break;
      case kR64: case kRGlobDat: case kRJumpSlot: value = symbol_value(index) + uint64_t(addend); break;
      case kRIRelative: value = missing.empty() ? call_resolver(lib->aarch64_, base + uint64_t(addend)) : 0; break;
      case kRCopy: fail(name, "relocation R_X86_64_COPY dans une bibliothèque partagée");
      case kRDtpMod64: value = tls_target(index, type).module; break;
      case kRDtpOff64: value = tls_target(index, type).value + uint64_t(addend); break;  // TLS_DTV_OFFSET 0
      case kRTpOff64: {
        // Initial-exec: bionic gives a static offset only to the libraries loaded with the
        // executable; every library here is dlopened.
        TlsTarget t = tls_target(index, type);
        if (t.found) {
          fail(name, "TLS symbol \"" + t.symbol + "\" in dlopened \"" + t.library + "\" referenced from \"" + name +
                         "\" using IE access model");
        }
        value = uint64_t(addend);  // unresolved weak: &symbol is the thread pointer
        break;
      }
      default: fail(name, "type de relocation x86_64 non pris en charge : " + std::to_string(type));
    }
    writable(where);
    std::memcpy(reinterpret_cast<void*>(where), &value, 8);
  };
  auto apply_table = [&](uint64_t at, uint64_t size) {
    if (!at || !size) return;
    uintptr_t t = in_map(at, size);
    for (uint64_t i = 0; i + sizeof(Rela) <= size; i += sizeof(Rela)) {
      Rela r;
      std::memcpy(&r, reinterpret_cast<const void*>(t + i), sizeof(Rela));
      apply(r.offset, r.info, r.addend);
    }
  };

  // RELR: relative relocations as addresses and bitmaps.
  if (relr && relrsz) {
    uintptr_t t = in_map(relr, relrsz);
    uint64_t where = 0;
    for (uint64_t i = 0; i + 8 <= relrsz; i += 8) {
      uint64_t e;
      std::memcpy(&e, reinterpret_cast<const void*>(t + i), 8);
      if ((e & 1) == 0) {
        uintptr_t a = in_map(e, 8);
        uint64_t v;
        writable(a);
        std::memcpy(&v, reinterpret_cast<void*>(a), 8);
        v += base;
        std::memcpy(reinterpret_cast<void*>(a), &v, 8);
        where = e + 8;
      } else {
        for (unsigned bit = 0; bit < 63; ++bit) {
          if ((e >> (bit + 1)) & 1) {
            uintptr_t a = in_map(where + bit * 8, 8);
            uint64_t v;
            writable(a);
            std::memcpy(&v, reinterpret_cast<void*>(a), 8);
            v += base;
            std::memcpy(reinterpret_cast<void*>(a), &v, 8);
          }
        }
        where += 63 * 8;
      }
    }
  }
  // Android packed relocations ("APS2", bionic's packed_reloc_iterator).
  if (arela && arelasz) {
    uintptr_t t = in_map(arela, arelasz);
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(t);
    if (arelasz < 4 || std::memcmp(bytes, "APS2", 4) != 0) fail(name, "relocations empaquetées sans en-tête APS2");
    Sleb s{bytes + 4, bytes + arelasz, name};
    constexpr int64_t kByInfo = 1, kByOffsetDelta = 2, kByAddend = 4, kHasAddend = 8;
    int64_t count = s.next();
    uint64_t offset = uint64_t(s.next()), info = 0;
    int64_t addend = 0;
    for (int64_t done = 0; done < count;) {
      int64_t group = s.next(), flags = s.next(), delta = 0;
      if (group <= 0 || group > count - done) fail(name, "groupe de relocations empaquetées invalide");
      if (flags & kByOffsetDelta) delta = s.next();
      if (flags & kByInfo) info = uint64_t(s.next());
      if ((flags & kHasAddend) && (flags & kByAddend)) addend += s.next();
      else if (!(flags & kHasAddend)) addend = 0;
      for (int64_t i = 0; i < group; ++i) {
        offset += (flags & kByOffsetDelta) ? uint64_t(delta) : uint64_t(s.next());
        if (!(flags & kByInfo)) info = uint64_t(s.next());
        if ((flags & kHasAddend) && !(flags & kByAddend)) addend += s.next();
        apply(offset, info, addend);
      }
      done += group;
    }
  }
  apply_table(rela, relasz);
  apply_table(jmprel, pltrelsz);
  if (!missing.empty()) {
    LoadError e("\"" + name + "\" : cannot locate symbol \"" + missing.front() + "\" referenced by \"" + name + "\"");
    e.missing = std::move(missing);
    throw e;
  }

  // The data's protections, PT_GNU_RELRO read-only (rounded as bionic's phdr_table_protect_gnu_relro).
  for (const Phdr& ph : p.ph) {
    if (ph.type != kPtGnuRelro || !ph.memsz) continue;
    uint64_t from = page_floor(ph.vaddr), to = page_floor(ph.vaddr + ph.memsz);
    for (uint64_t a = std::max(from, lo); a < std::min(to, hi); a += kPage) page_flags[(a - lo) / kPage] &= ~kPfW;
  }
  protect([](uint32_t flags) { return !(flags & kPfX); });
  return lib;
}

Library::~Library() {
  auto call_fini = [&](uintptr_t fn) {
    if (!aarch64_) return reinterpret_cast<FiniFn>(fn)();
    g_aarch64->run(fn, {});
  };
  if (initialized_) {
    for (size_t i = fini_array_count_; i-- > 0;) {
      uintptr_t fn = reinterpret_cast<const uintptr_t*>(fini_array_)[i];
      if (fn && fn != uintptr_t(-1)) call_fini(fn);
    }
    if (fini_) call_fini(fini_);
  }
  for (const auto& [from, to] : code_) {
    if (aarch64_) {
      g_aarch64->code(from, to, false);
    } else {
      unregister_code(from, to);
    }
  }
  if (tls_module_) unregister_tls_module(tls_module_);
  if (mapping_) VirtualFree(mapping_, 0, MEM_RELEASE);
}

void Library::run_initializers() {
  if (initialized_) return;
  initialized_ = true;
  attach_thread();
  static char* argv[] = {const_cast<char*>("app_process64"), nullptr};
  static char* envp[] = {nullptr};
  auto call_init = [&](uintptr_t fn) {
    if (!aarch64_) return reinterpret_cast<InitFn>(fn)(1, argv, envp);
    const uint64_t args[] = {1, reinterpret_cast<uintptr_t>(argv), reinterpret_cast<uintptr_t>(envp)};
    g_aarch64->run(fn, std::span<const uint64_t>(args, 3));
  };
  if (init_) call_init(init_);
  for (size_t i = 0; i < init_array_count_; ++i) {
    uintptr_t fn = reinterpret_cast<const uintptr_t*>(init_array_)[i];
    if (fn && fn != uintptr_t(-1)) call_init(fn);
  }
}

void set_aarch64_translator(const AArch64Translator* translator) { g_aarch64 = translator; }
const AArch64Translator* aarch64_translator() { return g_aarch64; }

const void* Library::find_sym(std::string_view name) const {
  auto sym_at = [&](uint32_t i) { return reinterpret_cast<const ElfSym*>(symtab_ + size_t(i) * sizeof(ElfSym)); };
  auto matches = [&](const ElfSym* s) {
    if (s->name >= strsz_) return false;
    const char* n = strtab_ + s->name;
    size_t len = strnlen(n, strsz_ - s->name);
    uint8_t bind = s->info >> 4;
    return len == name.size() && std::memcmp(n, name.data(), len) == 0 && s->shndx != 0 &&
           (bind == kStbGlobal || bind == kStbWeak);
  };
  if (gnu_hash_) {
    uint32_t nbuckets = gnu_hash_[0], symoffset = gnu_hash_[1], bloom_size = gnu_hash_[2], shift = gnu_hash_[3];
    if (!nbuckets || !bloom_size) return nullptr;
    const uint64_t* bloom = reinterpret_cast<const uint64_t*>(gnu_hash_ + 4);
    const uint32_t* buckets = reinterpret_cast<const uint32_t*>(bloom + bloom_size);
    const uint32_t* chains = buckets + nbuckets;
    uint32_t h = gnu_hash(name);
    uint64_t word = bloom[(h / 64) % bloom_size];
    uint64_t mask = (uint64_t(1) << (h % 64)) | (uint64_t(1) << ((h >> shift) % 64));
    if ((word & mask) != mask) return nullptr;
    uint32_t i = buckets[h % nbuckets];
    if (i < symoffset) return nullptr;
    for (;; ++i) {
      uint32_t h2 = chains[i - symoffset];
      if ((h | 1) == (h2 | 1) && matches(sym_at(i))) return sym_at(i);
      if (h2 & 1) return nullptr;
    }
  }
  uint32_t nbucket = sysv_hash_[0];
  if (!nbucket) return nullptr;
  const uint32_t* bucket = sysv_hash_ + 2;
  const uint32_t* chain = bucket + nbucket;
  uint32_t nchain = sysv_hash_[1];
  for (uint32_t i = bucket[sysv_hash(name) % nbucket], steps = 0; i != 0 && i < nchain && steps < nchain; i = chain[i], ++steps) {
    if (matches(sym_at(i))) return sym_at(i);
  }
  return nullptr;
}

// bionic's soinfo::find_symbol_by_address: the first that matches, in the hash table's order.
std::optional<std::pair<const char*, uintptr_t>> Library::symbol_at(uintptr_t address) const {
  const uintptr_t offset = address - base_;
  const auto found = [&](uint32_t i) -> const ElfSym* {
    const auto* s = reinterpret_cast<const ElfSym*>(symtab_ + size_t(i) * sizeof(ElfSym));
    return s->shndx != 0 && offset >= s->value && offset - s->value < s->size && s->name < strsz_ ? s : nullptr;
  };
  const ElfSym* symbol = nullptr;
  if (gnu_hash_) {
    const uint32_t nbuckets = gnu_hash_[0], symoffset = gnu_hash_[1], bloom_size = gnu_hash_[2];
    const uint32_t* buckets = gnu_hash_ + 4 + 2 * size_t(bloom_size);
    const uint32_t* chains = buckets + nbuckets;
    for (uint32_t b = 0; b < nbuckets && !symbol; ++b) {
      if (buckets[b] < symoffset) continue;
      for (uint32_t i = buckets[b];; ++i) {
        if ((symbol = found(i)) || (chains[i - symoffset] & 1)) break;
      }
    }
  } else if (sysv_hash_) {
    for (uint32_t i = 0; i < sysv_hash_[1] && !symbol; ++i) symbol = found(i);
  }
  if (!symbol) return std::nullopt;
  return std::pair{strtab_ + symbol->name, base_ + uintptr_t(symbol->value)};
}

std::optional<TlsSymbol> Library::tls_symbol(std::string_view name) const {
  const auto* s = static_cast<const ElfSym*>(find_sym(name));
  if (!s) return std::nullopt;
  return TlsSymbol{tls_module_, s->value, (s->info & 0xf) == kSttTls, name_};
}

void* Library::symbol(std::string_view name) const {
  const auto* s = static_cast<const ElfSym*>(find_sym(name));
  if (!s) return nullptr;
  uintptr_t v = base_ + s->value;
  if ((s->info & 0xf) == kSttGnuIfunc) v = call_resolver(aarch64_, v);
  return reinterpret_cast<void*>(v);
}

// --- Linker -------------------------------------------------------------------------------------

namespace {
std::string_view basename(std::string_view s) {
  size_t slash = s.find_last_of("/\\");
  return slash == std::string_view::npos ? s : s.substr(slash + 1);
}
}  // namespace

Linker::~Linker() {
  // Dependents first: reverse load order (dependencies were loaded before their users).
  while (!libraries_.empty()) libraries_.pop_back();
}

Library* Linker::find_loaded(std::string_view name) const {
  std::string_view base = basename(name);
  for (const auto& l : libraries_) {
    if (l->name() == name || (!l->soname().empty() && l->soname() == base) || basename(l->name()) == base) return l.get();
  }
  return nullptr;
}

Library* Linker::library_at(uintptr_t address) const {
  for (const auto& l : libraries_) {
    if (l->contains(address)) return l.get();
  }
  return nullptr;
}

std::vector<Library*> Linker::breadth_first(Library& root) {
  std::vector<Library*> order{&root};
  std::set<Library*> seen{&root};
  for (size_t i = 0; i < order.size(); ++i) {
    size_t index = 0;
    while (index < libraries_.size() && libraries_[index].get() != order[i]) ++index;
    if (index >= deps_.size()) continue;
    for (Library* d : deps_[index]) {
      if (seen.insert(d).second) order.push_back(d);
    }
  }
  return order;
}

void* Linker::symbol(Library& lib, std::string_view name) {
  for (Library* l : breadth_first(lib)) {
    if (void* p = l->symbol(name)) return p;
  }
  return nullptr;
}

Library& Linker::load_one(const std::string& name, std::vector<std::string>& loading) {
  if (Library* l = find_loaded(name)) return *l;
  if (std::find(loading.begin(), loading.end(), std::string(basename(name))) != loading.end()) {
    throw LoadError("\"" + name + "\" : dépendance circulaire");
  }
  std::vector<uint8_t> bytes = open_(name);
  if (bytes.empty()) throw LoadError("library \"" + name + "\" not found");
  DynamicInfo info = read_dynamic_info(bytes);
  loading.emplace_back(basename(name));
  std::vector<Library*> deps;
  for (const std::string& n : info.needed) {
    if (host_library_ && host_library_(n)) continue;  // resolved among the host's exports
    deps.push_back(&load_one(n, loading));
  }
  loading.pop_back();
  // Undefined symbols: the dependencies breadth first, then the host.
  std::vector<Library*> scope;
  std::set<Library*> seen;
  for (Library* d : deps) {
    if (seen.insert(d).second) scope.push_back(d);
  }
  for (size_t i = 0; i < scope.size(); ++i) {
    size_t index = 0;
    while (index < libraries_.size() && libraries_[index].get() != scope[i]) ++index;
    for (Library* d : deps_[index]) {
      if (seen.insert(d).second) scope.push_back(d);
    }
  }
  ImportResolver resolve = [&](std::string_view sym) -> void* {
    for (Library* l : scope) {
      if (void* p = l->symbol(sym)) return p;
    }
    return host_ ? host_(sym) : nullptr;
  };
  TlsResolver resolve_tls = [&](std::string_view sym) -> std::optional<TlsSymbol> {
    for (Library* l : scope) {
      if (std::optional<TlsSymbol> t = l->tls_symbol(sym)) return t;
    }
    return std::nullopt;
  };
  std::unique_ptr<Library> lib = Library::load(bytes, name, resolve, resolve_tls);
  libraries_.push_back(std::move(lib));
  deps_.push_back(std::move(deps));
  return *libraries_.back();
}

Library& Linker::load(const std::string& name) {
  size_t before = libraries_.size();
  std::vector<std::string> loading;
  Library& lib = load_one(name, loading);
  // Initializers of the libraries this call loaded, dependencies first (load order).
  for (size_t i = before; i < libraries_.size(); ++i) libraries_[i]->run_initializers();
  return lib;
}

}  // namespace aa::elf
