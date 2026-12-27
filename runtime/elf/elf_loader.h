#pragma once

// ELF-64 x86_64 loader for Android shared objects (G4, ADR-009): what bionic's linker does for a
// library of the NDK's x86_64 ABI, on Windows memory.
//
//  - Library::load validates the file (ELF64, little endian, EM_X86_64, ET_DYN), maps its PT_LOAD
//    segments into one VirtualAlloc reservation (page aligned, bss zeroed), applies its dynamic
//    relocations (DT_RELA, DT_JMPREL, Android's packed DT_ANDROID_RELA "APS2", DT_RELR and
//    DT_ANDROID_RELR), then sets each page's protection from its segment's flags (W^X:
//    PAGE_EXECUTE_READ for code, PAGE_READONLY for read-only data and PT_GNU_RELRO).
//  - Undefined symbols are resolved by a callback (the Linker: the library's DT_NEEDED
//    dependencies, breadth first, then the host's exports); a strong one that stays unresolved
//    fails the load ("cannot locate symbol", as bionic), a weak one is 0.
//  - Symbols are looked up through DT_GNU_HASH (Bloom filter, buckets, chains), else DT_HASH.
//  - Initializers (DT_INIT, then DT_INIT_ARRAY) run once, after the dependencies' ones;
//    finalizers (DT_FINI_ARRAY in reverse, then DT_FINI) run when the library is unloaded.
// Code of the library uses the System V AMD64 convention (AA_SYSV); the host calls it through
// function pointers declared with that attribute.
//
//  - ELF TLS (PT_TLS, R_X86_64_DTPMOD64 and DTPOFF64 of the general-dynamic model, through
//    __tls_get_addr, the variable defined here or by a dependency) and bionic's %fs slots (the
//    stack guard...): elf_tls.h. As bionic's linker (linker_relocate.cpp), the initial-exec
//    model (R_X86_64_TPOFF64) is refused for a TLS variable of a dlopened library, which every
//    library loaded here is, and the same malformed TLS relocations are refused.
//  - AArch64 objects (EM_AARCH64, lib/arm64-v8a) once the translator is installed
//    (set_aarch64_runner, runtime/arm64, ADR-013): same mapping and relocations under their AArch64
//    numbers; their code pages are not executable for the host, and their initializers,
//    finalizers and IFUNC resolvers run through the translator; their imports of host functions
//    go through its trampolines; their code ranges are given to it (the host calling a function
//    of theirs faults there); their TLS relocations are AArch64's, TLSDESC included.
// Not yet: symbol versions (names only), DT_SYMBOLIC lookup order.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define AA_SYSV __attribute__((sysv_abi))

namespace aa::elf {

struct LoadError : std::runtime_error {
  using std::runtime_error::runtime_error;
  // After "cannot locate symbol", which names the first: all of them, in the order of the
  // relocations.
  std::vector<std::string> missing;
};

// Address of an undefined symbol, or nullptr when unknown.
using ImportResolver = std::function<void*(std::string_view name)>;

// A symbol as a TLS relocation needs it: its library's TLS module (0 without PT_TLS), its raw
// st_value and type.
struct TlsSymbol {
  size_t module = 0;
  uint64_t value = 0;
  bool is_tls = false;
  std::string library;
};
// The definition of an undefined symbol of a TLS relocation, among the library's dependencies.
using TlsResolver = std::function<std::optional<TlsSymbol>(std::string_view name)>;

// The DT_NEEDED and DT_SONAME of a file, read without mapping it (throws LoadError).
struct DynamicInfo {
  std::string soname;
  std::vector<std::string> needed;
};
DynamicInfo read_dynamic_info(std::span<const uint8_t> file);

// The AArch64 translator (runtime/arm64, ADR-013).
struct AArch64Translator {
  // Runs the AArch64 function at `fn` with integer arguments (X0-X7) and returns X0.
  uint64_t (*run)(uintptr_t fn, std::span<const uint64_t> args) = nullptr;
  // The address AArch64 code uses for a symbol of the host found at `host`: a trampoline into the
  // translator for a function, the object itself for data or AArch64 code; `host` 0 when the host
  // has no such symbol (the result is 0 unless the translator stands in for it).
  uintptr_t (*import)(uintptr_t host, std::string_view name) = nullptr;
  // The guest resolver of R_AARCH64_TLSDESC (the descriptor's first word; its second is a
  // TlsIndex*).
  uintptr_t tls_descriptor = 0;
  // AArch64 code mapped (added) or unmapped: a library's, or memory the application makes executable (mman.cpp).
  void (*code)(uintptr_t begin, uintptr_t end, bool added) = nullptr;
  // mprotect: AArch64 code can be run from there, or no longer. As on the processor, what changed in it meanwhile
  // is seen once the application has cleared the instruction cache (IC IVAU); what has run once may also go on
  // running from the translator's cache, where a phone would fault (a compiler that writes its code between two
  // mprotect would otherwise have all of it translated again each time).
  void (*executable)(uintptr_t begin, uintptr_t end, bool executable) = nullptr;
  // Whether AArch64 code can be run at `address`.
  bool (*is_code)(uintptr_t address) = nullptr;
  // AT_HWCAP of the translated CPU, passed to IFUNC resolvers.
  uint64_t hwcap = 0;
};
// Installs the translator: AArch64 objects are refused without it.
void set_aarch64_translator(const AArch64Translator* translator);
const AArch64Translator* aarch64_translator();

class Library {
 public:
  // Maps and relocates `file` (its bytes are copied); `name` is used in messages.
  static std::unique_ptr<Library> load(std::span<const uint8_t> file, std::string name, const ImportResolver& resolve,
                                       const TlsResolver& resolve_tls = {});
  ~Library();
  Library(const Library&) = delete;
  Library& operator=(const Library&) = delete;

  // A symbol the library defines (global or weak, not hidden), or nullptr.
  void* symbol(std::string_view name) const;
  // The symbol whose object or function holds `address` (dladdr) and where it starts, or nullopt.
  std::optional<std::pair<const char*, uintptr_t>> symbol_at(uintptr_t address) const;
  // The same symbol for a TLS relocation (TlsSymbol), or nullopt.
  std::optional<TlsSymbol> tls_symbol(std::string_view name) const;
  // DT_INIT then DT_INIT_ARRAY, once (bionic passes argc, argv, envp).
  void run_initializers();

  const std::string& name() const { return name_; }
  const std::string& soname() const { return soname_; }
  const std::vector<std::string>& needed() const { return needed_; }
  uintptr_t base() const { return base_; }
  uintptr_t start() const { return base_ + min_vaddr_; }  // the mapping's first address
  // Whether the library is AArch64 code (run by the translator).
  bool aarch64() const { return aarch64_; }
  size_t size() const { return size_; }
  // The program headers in memory (dl_iterate_phdr): inside the mapping when a segment holds them.
  const void* phdrs() const { return phdr_; }
  uint16_t phnum() const { return phnum_; }
  size_t tls_module() const { return tls_module_; }
  // Whether `address` lies in the library's mapping.
  bool contains(uintptr_t address) const { return address >= base_ + min_vaddr_ && address < base_ + min_vaddr_ + size_; }

 private:
  Library() = default;
  struct Sym;
  const void* find_sym(std::string_view name) const;  // Elf64_Sym*

  std::string name_, soname_;
  std::vector<std::string> needed_;
  void* mapping_ = nullptr;
  uintptr_t base_ = 0;       // load bias: address = base_ + p_vaddr
  uintptr_t min_vaddr_ = 0;  // page-aligned lowest p_vaddr
  size_t size_ = 0;
  // Dynamic tables (load-biased addresses).
  const char* strtab_ = nullptr;
  size_t strsz_ = 0;
  const uint8_t* symtab_ = nullptr;
  const uint32_t* gnu_hash_ = nullptr;
  const uint32_t* sysv_hash_ = nullptr;
  uintptr_t init_ = 0, fini_ = 0;
  uintptr_t init_array_ = 0, fini_array_ = 0;
  size_t init_array_count_ = 0, fini_array_count_ = 0;
  bool initialized_ = false;
  bool aarch64_ = false;
  std::vector<std::unique_ptr<std::pair<uint64_t, uint64_t>>> tls_descriptors_;  // TlsIndex of each TLSDESC
  size_t tls_module_ = 0;  // ELF TLS module id (elf_tls.h), 0 without PT_TLS
  const void* phdr_ = nullptr;
  uint16_t phnum_ = 0;
  std::vector<uint8_t> phdr_copy_;  // when no segment maps them
  std::vector<std::pair<uintptr_t, uintptr_t>> code_;  // executable ranges registered for %fs
};

// The libraries of a process (bionic's linker namespace, simplified): loads a library and its
// DT_NEEDED dependencies (found by `open`, by name), each once, resolving undefined symbols in the
// library's dependencies breadth first, then among the host's exports (`host`).
class Linker {
 public:
  // The bytes of a library by its DT_NEEDED name or path (empty: not found).
  using Opener = std::function<std::vector<uint8_t>(const std::string& name)>;
  // Whether a DT_NEEDED name is a library the host itself stands for (bionic's libc.so, libm.so,
  // libdl.so, liblog.so: runtime/bionic): such a dependency is not opened, its symbols are the
  // host's exports.
  using HostLibrary = std::function<bool(std::string_view name)>;

  Linker(Opener open, ImportResolver host, HostLibrary host_library = {})
      : open_(std::move(open)), host_(std::move(host)), host_library_(std::move(host_library)) {}
  ~Linker();

  // dlopen: the library `name` (opened by the Opener unless already loaded under that name or
  // soname), its dependencies and their initializers. Throws LoadError, as dlerror() reports.
  Library& load(const std::string& name);
  // dlsym on a loaded library: its symbol, else its dependencies' (breadth first).
  void* symbol(Library& lib, std::string_view name);
  Library* find_loaded(std::string_view name) const;
  // The library mapping `address` (dladdr), or nullptr.
  Library* library_at(uintptr_t address) const;
  const std::vector<std::unique_ptr<Library>>& libraries() const { return libraries_; }

 private:
  std::vector<Library*> breadth_first(Library& root);
  Library& load_one(const std::string& name, std::vector<std::string>& loading);

  Opener open_;
  ImportResolver host_;
  HostLibrary host_library_;
  std::vector<std::unique_ptr<Library>> libraries_;  // in load order
  std::vector<std::vector<Library*>> deps_;          // direct dependencies, by library index
};

}  // namespace aa::elf
