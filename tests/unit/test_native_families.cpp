// The fonts and the small families of libandroid (framework-bridge/native_fonts.cpp, native_families.cpp,
// native_services.cpp), used by code compiled for Android: ndk_families.c, for x86_64 and, through the translator, for
// arm64. No framework runs here: with it, they are the e2e process-native-system's.
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef AA_HAVE_ARM64
#include "arm64/arm64.h"
#endif
#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "framework-bridge/bridge.h"
#include "test.h"
#include "vfs/vfs.h"

using namespace aa;

namespace {

std::vector<uint8_t> read_lib(const std::string& name) {
  std::ifstream in(std::string(AA_ELF_TEST_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

// The library in a process with a / and a /data of its own; its functions return 0, or the line that failed.
struct Native {
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / ("aa-families-" + std::to_string(GetCurrentProcessId()));
  vfs::Vfs fs;
  elf::Linker linker{&read_lib, [](std::string_view sym) { return bionic::lookup(sym); },
                     [](std::string_view name) { return bionic::is_system_library(name); }};
  elf::Library* lib = nullptr;
  const bool arm64;

  Native(const std::string& name, bool arm) : arm64(arm) {
#ifdef AA_HAVE_ARM64
    if (arm64) arm64::install();
#endif
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "root");
    std::filesystem::create_directories(dir / "data");
    fs.mount("/", vfs::host_mount(dir / "root", true));
    fs.mount("/data", vfs::host_mount(dir / "data", false));
    bionic::Process p;
    p.vfs = &fs;
    p.linker = &linker;
    p.symbols = &bridge::platform_symbol;
    bionic::attach(std::move(p));
    lib = &linker.load(name);
  }
  ~Native() {
    bionic::attach({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  void file(const std::string& path, std::string_view content) const {
    const std::filesystem::path at = dir / "root" / path;
    std::filesystem::create_directories(at.parent_path());
    std::ofstream(at, std::ios::binary).write(content.data(), std::streamsize(content.size()));
  }
  std::string run(const char* name, const char* argument = nullptr) const {
    void* fn = lib->symbol(name);
    CHECK(fn != nullptr);
    int line;
#ifdef AA_HAVE_ARM64
    if (arm64) {
      const uint64_t args[] = {reinterpret_cast<uintptr_t>(argument)};
      line = int(arm64::call(reinterpret_cast<uintptr_t>(fn), std::span<const uint64_t>(args)));
      return std::string(name) + " " + std::to_string(line);
    }
#endif
    line = reinterpret_cast<int(AA_SYSV*)(const char*)>(fn)(argument);
    return std::string(name) + " " + std::to_string(line);
  }
};

// The checks on x86_64, then on arm64 where the translator is there.
void on_each(const std::function<void(Native&)>& check) {
  {
    Native native("libaa_ndk_familiestest.so", false);
    check(native);
  }
#ifdef AA_HAVE_ARM64
  Native native("libaa_arm64ndk_families.so", true);
  CHECK(native.lib->aarch64());
  check(native);
#endif
}

}  // namespace

TEST(native_families_fonts_of_the_files) {
  constexpr std::string_view kFonts = R"(<?xml version="1.0" encoding="utf-8"?>
<familyset version="23">
  <!-- first --> <family name="sans-serif">
    <font weight="100" style="normal">Var.ttf
      <axis tag="wdth" stylevalue="87.5" /> <axis tag="wght" stylevalue="100" />
      <axis tag="bad" stylevalue="1" /> <axis tag="slnt" /></font>
    <font weight="700" style="italic">
        Bold.ttf
    </font>
    <font weight="400" style="normal">Missing.ttf</font>
  </family>
  <alias name="arial" to="sans-serif" />
  <family lang="und-Arab" variant="elegant"></family>
  <family lang="ja"><font weight="400" style="normal" index="2">Cjk.ttc</font></family>
</familyset>)";
  constexpr std::string_view kProduct = R"(<fonts-modification version="1"><family customizationType="new-named-family" name="oem">
<font>Oem.ttf</font></family></fonts-modification>)";
  on_each([&](Native& n) {
    CHECK_EQ(n.run("no_fonts"), std::string("no_fonts 0"));
    for (const char* font : {"system/fonts/Var.ttf", "system/fonts/Bold.ttf", "system/fonts/Cjk.ttc", "product/fonts/Oem.ttf"}) n.file(font, "font");
    n.file("system/etc/fonts.xml", kFonts.substr(0, kFonts.size() - 5));
    CHECK_EQ(n.run("no_fonts"), std::string("no_fonts 0"));  // not well-formed
    n.file("system/etc/fonts.xml", kFonts);
    n.file("product/etc/fonts_customization.xml", kProduct);
    CHECK_EQ(n.run("fonts_of_the_files"), std::string("fonts_of_the_files 0"));
  });
}
TEST(native_families_obb_files) {
  on_each([](Native& n) { CHECK_EQ(n.run("obb_files", "/data/main.obb"), std::string("obb_files 0")); });
}
TEST(native_families_display_luts) {
  on_each([](Native& n) { CHECK_EQ(n.run("display_luts"), std::string("display_luts 0")); });
}
TEST(native_families_npu) {
  on_each([](Native& n) { CHECK_EQ(n.run("npu", "/data/weights"), std::string("npu 0")); });
}
TEST(native_families_without_services) {
  on_each([](Native& n) { CHECK_EQ(n.run("no_services"), std::string("no_services 0")); });
}
