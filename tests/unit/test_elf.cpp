// The ELF loader (runtime/elf, G4) on Android x86_64 libraries built by clang and lld from
// tests/native/elf: three relocation layouts (Android packed, RELR, plain RELA with lazy PLT) and
// both hash tables, DT_NEEDED, imports from the host (also variadic), initializers in priority
// order, W^X page protections, and the refusals bionic reports (unresolved symbol, ARM, initial-exec TLS,
// truncated file, missing library).
#include <windows.h>

#include <cstdarg>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "elf/elf_loader.h"
#include "linked_group.h"
#include "test.h"

using namespace aa;

namespace {

std::vector<uint8_t> read_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

std::vector<uint8_t> test_lib(const std::string& name) { return read_file(std::string(AA_ELF_TEST_DIR) + "/" + name); }

int AA_SYSV host_add(int a, int b) { return a + b; }

// A variadic import: the library passes its arguments in the System V way (register save area
// and overflow area), read through GCC's System V va_list.
int AA_SYSV host_format(char* out, const char* fmt, ...) {
  __builtin_sysv_va_list ap;
  __builtin_sysv_va_start(ap, fmt);
  std::string s;
  for (const char* p = fmt; *p; ++p) {
    if (p[0] == '%' && p[1] == 'd') {
      s += std::to_string(__builtin_va_arg(ap, int));
      ++p;
    } else {
      s += *p;
    }
  }
  __builtin_sysv_va_end(ap);
  std::memcpy(out, s.c_str(), s.size() + 1);
  return int(s.size());
}

elf::Linker make_linker() {
  return elf::Linker([](const std::string& name) { return test_lib(name); },
                     [](std::string_view sym) -> void* {
                       if (sym == "host_add") return reinterpret_cast<void*>(&host_add);
                       if (sym == "host_format") return reinterpret_cast<void*>(&host_format);
                       return nullptr;
                     });
}

template <typename F>
F fn(elf::Library& lib, const char* name) {
  void* p = lib.symbol(name);
  CHECK(p != nullptr);
  return reinterpret_cast<F>(p);
}

DWORD protection(const void* p) {
  MEMORY_BASIC_INFORMATION mbi{};
  VirtualQuery(p, &mbi, sizeof(mbi));
  return mbi.Protect;
}

std::string load_error(const std::string& name) {
  elf::Linker linker = make_linker();
  try {
    linker.load(name);
  } catch (const elf::LoadError& e) {
    return e.what();
  }
  return "chargée";
}

}  // namespace

TEST(elf_loads_and_runs_android_x86_64_libraries) {
  elf::Linker linker = make_linker();
  size_t expected_libraries = 1;  // libaa_elfdep.so, shared by the three
  for (const char* name : {"libaa_elftest.so", "libaa_elftest_relr.so", "libaa_elftest_rela.so"}) {
    elf::Library& lib = linker.load(name);
    ++expected_libraries;
    CHECK_EQ(linker.libraries().size(), expected_libraries);
    CHECK_EQ(lib.soname(), std::string(name));
    CHECK_EQ(lib.needed().size(), size_t(1));
    CHECK_EQ(lib.needed()[0], std::string("libaa_elfdep.so"));
    // Initializers ran once, in priority order (101 then 102).
    CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "init_order")(), 12);
    CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "answer")(), 42);
    CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "call_through")(), 42);
    CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "use_dep")(), 107);
    CHECK_EQ(fn<int(AA_SYSV*)(int, int)>(lib, "use_host")(20, 22), 42);
    CHECK_EQ(fn<int(AA_SYSV*)()>(lib, "has_weak")(), 0);
    CHECK_EQ(std::string(fn<const char*(AA_SYSV*)(int)>(lib, "word")(14)), std::string("quinze"));
    CHECK_EQ(fn<double(AA_SYSV*)(double, int)>(lib, "scale")(1.5, 4), 6.0);
    CHECK_EQ(fn<long(AA_SYSV*)(long, long, long, long, long, long, long, long, long)>(lib, "sum9")(1, 2, 3, 4, 5, 6, 7, 8, 9),
             285L);
    CHECK_EQ(fn<int(AA_SYSV*)(int, ...)>(lib, "sum_va")(4, 1, 2, 3, 4), 10);
    char out[32] = {};
    CHECK_EQ(fn<int(AA_SYSV*)(char*, int)>(lib, "format")(out, 17), 4);
    CHECK_EQ(std::string(out), std::string("v=17"));
    // Symbols: the library's own, its dependency's through the linker, none for the others.
    CHECK(lib.symbol("dep_value") == nullptr);
    CHECK(linker.symbol(lib, "dep_value") != nullptr);
    CHECK(lib.symbol("first") == nullptr);  // static
    CHECK(lib.symbol("nowhere") == nullptr);
    CHECK(linker.library_at(reinterpret_cast<uintptr_t>(lib.symbol("answer"))) == &lib);
    // W^X: code executable and read-only, data writable and not executable.
    CHECK_EQ(protection(lib.symbol("answer")), DWORD(PAGE_EXECUTE_READ));
    CHECK_EQ(protection(linker.symbol(lib, "dep_data")), DWORD(PAGE_READWRITE));
  }
  // Loading again returns the same library, without running its initializers again.
  elf::Library& again = linker.load("libaa_elftest.so");
  CHECK_EQ(linker.libraries().size(), expected_libraries);
  CHECK_EQ(fn<int(AA_SYSV*)()>(again, "init_order")(), 12);
  CHECK(linker.find_loaded("libaa_elfdep.so") != nullptr);
  CHECK(linker.find_loaded("/data/app/lib/x86_64/libaa_elfdep.so") == nullptr);  // another file, as far as is known
}

TEST(elf_links_libraries_together) {
  test::LinkedGroup{"libaa_", "stand_ins_x86_64", &test_lib, [](const elf::Library& lib, const char* name) {
    void* f = lib.symbol(name);
    CHECK(f != nullptr);
    return reinterpret_cast<int(AA_SYSV*)()>(f)();
  }}.check();
}

TEST(elf_runs_ifunc_resolvers) {
  elf::Linker linker = make_linker();
  elf::Library& lib = linker.load("libaa_ifunctest.so");
  CHECK(fn<int(AA_SYSV*)()>(lib, "resolved")() >= 2);
  CHECK_EQ(fn<int(AA_SYSV*)(int)>(lib, "call_chosen")(7), 21);
  CHECK_EQ(fn<int(AA_SYSV*)(int)>(lib, "call_inside")(7), 21);
  CHECK_EQ(fn<int(AA_SYSV*)(int)>(lib, "call_table")(7), 21021);
  CHECK_EQ(fn<int(AA_SYSV*)(int)>(lib, "chosen")(5), 15);  // dlsym gives what the resolver chooses
}

TEST(elf_refuses_what_bionic_refuses) {
  CHECK_EQ(load_error("libaa_elfunresolved.so"),
           std::string("cannot locate symbol \"nowhere\" referenced by \"libaa_elfunresolved.so\"..."));
  {
    elf::Linker linker = make_linker();
    std::vector<std::string> missing;
    try {
      linker.load("libaa_elfunresolved.so");
    } catch (const elf::LoadError& e) {
      missing = e.missing;
    }
    CHECK_EQ(missing.size(), size_t(2));
    CHECK_EQ(missing[0], std::string("nowhere"));
    CHECK_EQ(missing[1], std::string("elsewhere"));
    CHECK(linker.find_loaded("libaa_elfunresolved.so") == nullptr);
  }
  CHECK_EQ(load_error("libaa_elftls_ie.so"),
           std::string("TLS symbol \"ie\" in dlopened \"libaa_elftls_ie.so\" referenced from "
                       "\"libaa_elftls_ie.so\" using IE access model"));
  if (!elf::aarch64_translator()) {  // without the translator (runtime/arm64, ADR-013)
    CHECK(load_error("libaa_elfarm64.so").find("machine ELF 183") != std::string::npos);
  }
  CHECK_EQ(load_error("libabsente.so"), std::string("library \"libabsente.so\" not found"));

  std::vector<uint8_t> good = test_lib("libaa_elftest.so");
  CHECK(good.size() > 4096);
  for (size_t keep : {size_t(3), size_t(40), size_t(200), size_t(1000)}) {
    std::vector<uint8_t> cut(good.begin(), good.begin() + std::ptrdiff_t(keep));
    bool refused = false;
    try {
      elf::Library::load(cut, "tronquée", nullptr);
    } catch (const elf::LoadError&) {
      refused = true;
    }
    CHECK(refused);
  }
  std::vector<uint8_t> bad = good;
  bad[4] = 1;  // ELFCLASS32
  CHECK_THROWS(elf::Library::load(bad, "32 bits", nullptr), elf::LoadError);
  elf::DynamicInfo info = elf::read_dynamic_info(good);
  CHECK_EQ(info.soname, std::string("libaa_elftest.so"));
  CHECK_EQ(info.needed.size(), size_t(1));
}
