#pragma once

// ELF-64 x86_64 loader for Android shared objects (G4, ADR-009): what bionic's linker does for a
// library of the NDK's x86_64 ABI, on Windows memory.
//
//  - Library::map validates the file (ELF64, little endian, EM_X86_64, ET_DYN) and maps its PT_LOAD
//    segments into one VirtualAlloc reservation (page aligned, bss zeroed); Library::link applies
//    its dynamic relocations (DT_RELA, DT_JMPREL, Android's packed DT_ANDROID_RELA "APS2", DT_RELR
//    and DT_ANDROID_RELR). Each page has its segment's protection (W^X: PAGE_EXECUTE_READ for code,
//    PAGE_READONLY for read-only data and PT_GNU_RELRO).
//  - The Linker maps a library and all its dependencies, breadth first, then links them together:
//    each symbol, those a library defines itself included, is the first definition among the global
//    libraries (DF_1_GLOBAL, the program; not RTLD_GLOBAL, which is for dlsym), then the library asked
//    for and its dependencies, breadth first (the library itself before all of them with DT_SYMBOLIC),
//    then the host's exports. So a
//    dependency can use symbols of its user, and two libraries can need each other. A strong one
//    that stays unresolved fails the load ("cannot locate symbol", as bionic), a weak one is 0.
//  - Symbols are looked up through DT_GNU_HASH (Bloom filter, buckets, chains), else DT_HASH, with
//    their versions (DT_VERSYM, DT_VERDEF, DT_VERNEED). The host's exports have none, and come last
//    where bionic finds libc.so at its place among the dependencies.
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
//  - Namespaces (Namespace): an application's libraries, those of a module of the system image.

#include <cstdint>
#include <deque>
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

// Memory its caller has reserved, for libraries put there one after the other (android_dlopen_ext): what is left of it.
struct ReservedSpace {
  void* address = nullptr;
  size_t size = 0;
  bool required = false;  // when it is too small: refuse the library rather than put it elsewhere
};

struct Namespace;

class Library {
 public:
  // Maps `file` (its bytes are copied); `name` is its path, used in messages. Nothing of it can be used before link().
  static std::unique_ptr<Library> map(std::span<const uint8_t> file, std::string name, ReservedSpace* space = nullptr);
  // Relocates it: its symbols are looked up in `scope`, in order, then among the host's exports.
  void link(std::span<Library* const> scope, const ImportResolver& host);
  // Both, for a library without dependencies: `host` gives the symbols it does not define.
  static std::unique_ptr<Library> load(std::span<const uint8_t> file, std::string name, const ImportResolver& host);
  ~Library();
  Library(const Library&) = delete;
  Library& operator=(const Library&) = delete;

  // dlsym in this library alone: a global or weak symbol it defines, or nullptr. That of a TLS variable is the calling
  // thread's. With a version, the definition of that version (dlvsym), else the default one.
  void* symbol(std::string_view name, const char* version = nullptr) const;
  // The symbol whose object or function holds `address` (dladdr) and where it starts, or nullopt.
  std::optional<std::pair<const char*, uintptr_t>> symbol_at(uintptr_t address) const;
  // DT_INIT then DT_INIT_ARRAY, once (bionic passes argc, argv, envp).
  void run_initializers();
  // DT_FINI_ARRAY in reverse then DT_FINI, once, if the initializers have run.
  void run_finalizers();

  const std::string& name() const { return name_; }
  const std::string& id() const { return id_; }  // LibraryFile::id
  // DT_SONAME, else the name of the file.
  const std::string& soname() const { return soname_; }
  const std::vector<std::string>& needed() const { return needed_; }
  // The namespace of the Linker that loaded it; null: none did.
  const Namespace* space() const { return space_; }
  uintptr_t base() const { return base_; }
  uintptr_t start() const { return base_ + min_vaddr_; }  // the mapping's first address
  // Whether the library is AArch64 code (run by the translator).
  bool aarch64() const { return aarch64_; }
  size_t size() const { return size_; }
  // The program headers in memory (dl_iterate_phdr): inside the mapping when a segment holds them.
  const void* phdrs() const { return phdr_; }
  uint16_t phnum() const { return phnum_; }
  size_t tls_module() const { return tls_module_; }
  // Whether every library linked after it sees its symbols (DF_1_GLOBAL, the program).
  bool global() const { return global_; }
  // Whether dlsym(RTLD_DEFAULT) does (RTLD_GLOBAL; every global library).
  bool rtld_global() const { return rtld_global_; }
  // Whether `address` lies in the library's mapping.
  bool contains(uintptr_t address) const { return address >= base_ + min_vaddr_ && address < base_ + min_vaddr_ + size_; }

 private:
  friend class Linker;
  struct Sym;       // Elf64_Sym
  struct Query;     // a name looked up, its hash, its version
  struct Unlinked;  // what link() needs from map()
  Library();
  const Sym* find_sym(const Query& query) const;
  const Sym* symbol_table(uint32_t index) const;
  uintptr_t address_of(const Sym& symbol) const;  // an IFUNC's is what its resolver chooses
  uintptr_t in_map(uint64_t vaddr, uint64_t size) const;
  std::string string_at(uint64_t offset) const;
  void read_versions(uint64_t definitions, uint64_t definition_count, uint64_t needs, uint64_t need_count);
  void protect(bool code);

  std::string name_, soname_, id_;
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
  // A version of symbols that the library defines or asks for: its name, the name's hash, its number in DT_VERSYM.
  struct Version {
    std::string name;
    uint32_t hash = 0;
    uint16_t index = 0;
  };
  const uint16_t* versym_ = nullptr;
  std::vector<Version> defined_versions_, needed_versions_;
  uintptr_t init_ = 0, fini_ = 0;
  uintptr_t init_array_ = 0, fini_array_ = 0;
  size_t init_array_count_ = 0, fini_array_count_ = 0;
  bool initialized_ = false, finalized_ = false;
  bool aarch64_ = false;
  bool symbolic_ = false, global_ = false, rtld_global_ = false;
  bool reserved_ = false;  // in memory its caller reserved
  std::vector<std::unique_ptr<std::pair<uint64_t, uint64_t>>> tls_descriptors_;  // TlsIndex of each TLSDESC
  size_t tls_module_ = 0;  // ELF TLS module id (elf_tls.h), 0 without PT_TLS
  const void* phdr_ = nullptr;
  uint16_t phnum_ = 0;
  std::vector<uint8_t> phdr_copy_;  // when no segment maps them
  std::vector<std::pair<uintptr_t, uintptr_t>> code_;  // executable ranges registered for %fs
  std::unique_ptr<Unlinked> unlinked_;                 // until link() is done
  // The Linker's: its namespace, the dependencies it loaded, the library whose dlopen loaded this one (or the first of its
  // namespace that one of another needed), whether construct() has seen it.
  const Namespace* space_ = nullptr;
  std::vector<Library*> children_;
  Library* root_ = nullptr;
  bool constructed_ = false;
};

// How many times a library was mapped or unmapped in this process: what is remembered of the addresses of libraries holds
// while it does not change.
uint64_t library_changes();

// A file the Linker opens.
struct LibraryFile {
  LibraryFile() = default;
  LibraryFile(std::vector<uint8_t> data, std::string real_path = {}) : bytes(std::move(data)), path(std::move(real_path)) {}
  // What tells a file from another, whatever its name: its real path, its inode, and where the library starts in it.
  static std::string id_of(const std::string& path, uint64_t inode, uint64_t offset) {
    return path + "#" + std::to_string(inode) + "+" + std::to_string(offset);
  }
  std::vector<uint8_t> bytes;                  // none, and no `read`: not found
  std::function<std::vector<uint8_t>()> read;  // gives them when the library is not loaded yet
  std::string path;                            // its real path, "<apk>!/<entry>" inside a zip; none: the name asked for
  std::string id;                              // id_of; none: the path
};

// One of bionic's linker namespaces (linker/linker_namespaces.h): its libraries see each other, whatever those of another
// are called, and the libraries that another shares with it.
struct Namespace {
  using Opener = std::function<LibraryFile(const std::string& name)>;
  std::string name;  // in messages
  Opener open;       // finds a library by its DT_NEEDED name or path
  struct Link {
    const Namespace* to;
    std::vector<std::string> shared;  // by DT_SONAME
  };
  std::vector<Link> links;  // searched in order, for what it does not have itself
  std::function<void(Library&)> constructed;  // called when the constructors of one of its libraries have run
};

// The libraries of a process: loads a library and its DT_NEEDED dependencies, each once in its namespace, and links them
// together.
class Linker {
 public:
  // A library by its DT_NEEDED name or path.
  using Opener = Namespace::Opener;
  // Whether a DT_NEEDED name is a library the host itself stands for (bionic's libc.so, libm.so,
  // libdl.so, liblog.so: runtime/bionic): such a dependency is not opened, its symbols are the
  // host's exports.
  using HostLibrary = std::function<bool(std::string_view name)>;

  // `open`: of the default namespace, an application's.
  Linker(Opener open, ImportResolver host, HostLibrary host_library = {})
      : default_{"(default)", std::move(open), {}, {}}, host_(std::move(host)), host_library_(std::move(host_library)) {}
  ~Linker();
  Linker(const Linker&) = delete;
  Linker& operator=(const Linker&) = delete;

  Namespace& default_namespace() { return default_; }
  Namespace& add_namespace(std::string name, Opener open) {
    return namespaces_.emplace_back(Namespace{std::move(name), std::move(open), {}, {}});
  }

  struct Options {
    bool global = false;       // RTLD_GLOBAL: also for the dependencies loaded with it
    bool loaded_only = false;  // RTLD_NOLOAD
    bool program = false;      // the program itself, whose symbols every library sees
    const Namespace* in = nullptr;  // where it is searched and loaded; none: the default one
    // android_dlopen_ext's, for the library itself; `recursive`: `space` and `linked` also for those loaded with it.
    Opener open;               // in place of the Linker's
    bool force = false;        // even if its file is loaded already
    ReservedSpace space;
    bool recursive = false;
    std::function<void(const Library&)> linked;  // called once it is relocated, before its initializers; may throw
  };
  // dlopen: the library `name`, its dependencies and their initializers. Throws LoadError with dlerror()'s message; what
  // was mapped for it is then gone.
  Library& load(const std::string& name, const Options& options);
  Library& load(const std::string& name) { return load(name, Options()); }
  // dlsym on a loaded library: its symbol, else its dependencies' (breadth first).
  void* symbol(Library& lib, std::string_view name, const char* version = nullptr);
  // dlsym(RTLD_DEFAULT), or RTLD_NEXT with `next`, for code of the library `caller` (null: of none): the libraries loaded
  // with RTLD_GLOBAL (`all`: every one, for old applications), then the group that the caller was loaded with.
  void* symbol(const Library* caller, bool next, bool all, std::string_view name, const char* version = nullptr);
  // The library of the namespace (none: the default one) loaded under this DT_SONAME, or from this path when there is a '/' in it.
  Library* find_loaded(std::string_view name, const Namespace* in = nullptr) const;
  // The library mapping `address` (dladdr), or nullptr.
  Library* library_at(uintptr_t address) const;
  const std::vector<std::unique_ptr<Library>>& libraries() const { return libraries_; }

 private:
  // A library and what it needs; of what another namespace shares, not what that needs in its turn.
  static std::vector<Library*> breadth_first(Library& root);
  Library& map_all(const std::string& name, const Options& options);
  void construct(Library& lib);

  Namespace default_;
  std::deque<Namespace> namespaces_;  // the others; they never move
  ImportResolver host_;
  HostLibrary host_library_;
  std::vector<std::unique_ptr<Library>> libraries_;  // in load order
  std::vector<Library*> constructed_;                // in the order of their initializers
};

}  // namespace aa::elf
