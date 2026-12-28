// The images of native libraries (libjnigraphics: bionic/jnigraphics.cpp over framework-bridge/native_image_decoder.cpp
// and image_compress.cpp), used by code compiled for Android: ndk_images.c, for x86_64 and, through the translator, for
// arm64. The Bitmaps of Java are those of the e2e process-native-images.
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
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
#include "framework-bridge/internal.h"
#include "test.h"
#include "vfs/vfs.h"

using namespace aa;

namespace {

std::vector<uint8_t> read_lib(const std::string& name) {
  std::ifstream in(std::string(AA_ELF_TEST_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

// The library, loaded with a /data; its functions return 0, or the line that failed.
struct Native {
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / ("aa-images-" + std::to_string(GetCurrentProcessId()));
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
    fs.mount("/", vfs::host_mount(dir / "root", true));
    fs.mount("/data", vfs::host_mount(dir, false));
    attach(true);
    lib = &linker.load(name);
  }
  // `images`: with the decoder and the encoder of the bridge.
  void attach(bool images) {
    bionic::Process p;
    p.vfs = &fs;
    p.linker = &linker;
    if (images) p.image_decoder = &bridge::open_native_image;
    if (images) p.compress_image = &bridge::compress_native_image;
    bionic::attach(std::move(p));
  }
  ~Native() {
    bionic::attach({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  std::string run(const char* name, uint64_t argument = 0) {
    void* fn = lib->symbol(name);
    CHECK(fn != nullptr);
    int line;
#ifdef AA_HAVE_ARM64
    if (arm64) {
      const uint64_t args[] = {argument};
      line = int(arm64::call(reinterpret_cast<uintptr_t>(fn), std::span<const uint64_t>(args)));
      return std::string(name) + " " + std::to_string(line);
    }
#endif
    line = reinterpret_cast<int(AA_SYSV*)(uint64_t)>(fn)(argument);
    return std::string(name) + " " + std::to_string(line);
  }
};

// The checks on x86_64, then on arm64 where the translator is there.
void on_each(const std::function<void(Native&)>& check) {
  {
    Native native("libaa_ndk_imagestest.so", false);
    check(native);
  }
#ifdef AA_HAVE_ARM64
  Native native("libaa_arm64ndk_images.so", true);
  CHECK(native.lib->aarch64());
  check(native);
#endif
}

void check_all(std::initializer_list<const char*> names) {
  on_each([&](Native& n) {
    for (const char* name : names) CHECK_EQ(n.run(name), std::string(name) + " 0");
  });
}

}  // namespace

TEST(native_images_header_and_arguments) { check_all({"texts", "headers", "wrong_arguments"}); }
TEST(native_images_pixels) { check_all({"colors", "formats", "data_spaces", "sizes"}); }
TEST(native_images_animation) { check_all({"animation"}); }
TEST(native_images_cut_files) { check_all({"cut_files"}); }
TEST(native_images_hostile_files) { check_all({"hostile_files"}); }
TEST(native_images_compression) { check_all({"compression", "refused_compression"}); }
TEST(native_images_descriptors) {
  on_each([](Native& n) {
    CHECK_EQ(n.run("descriptors", reinterpret_cast<uintptr_t>("/data/picture")), std::string("descriptors 0"));
  });
}
// The process without a runtime behind it (elf-exec): no decoder, no encoder, and no crash.
TEST(native_images_without_the_bridge) {
  on_each([](Native& n) {
    n.attach(false);
    CHECK(n.run("headers") != "headers 0");
    CHECK(n.run("compression") != "compression 0");
  });
}
