// Shared pictures of native libraries, used by code compiled for Android (ndk_buffers.c), for x86_64 and, through the
// translator, for arm64: AHardwareBuffer (framework-bridge/hardware_buffer.cpp), AImageReader and AImage
// (native_image_reader.cpp), the EGLImage of a buffer and its textures (egl_image.cpp).
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#ifdef AA_HAVE_ARM64
#include "arm64/arm64.h"
#endif
#include "bionic/bionic.h"
#include "elf/elf_loader.h"
#include "framework-bridge/gl_host.h"
#include "framework-bridge/internal.h"
#include "test.h"

using namespace aa;

namespace {

std::vector<uint8_t> read_lib(const std::string& name) {
  std::ifstream in(std::string(AA_ELF_TEST_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

// Runs a function of the library, which returns 0 or the line that failed, on each architecture there is.
void on_each(const char* function, const std::function<void(int line, const std::string& where)>& check) {
#ifdef AA_HAVE_ARM64
  constexpr int kLast = 1;
#else
  constexpr int kLast = 0;
#endif
  for (int arm = 0; arm <= kLast; ++arm) {
    std::mutex lock;
    std::vector<std::string> logs;
    elf::Linker linker{&read_lib, [](std::string_view sym) { return bionic::lookup(sym); },
                       [](std::string_view name) { return bionic::is_system_library(name); }};
#ifdef AA_HAVE_ARM64
    if (arm) arm64::install();
#endif
    bionic::Process p;
    p.linker = &linker;
    p.symbols = &bridge::platform_symbol;
    p.log = [&](int, std::string_view tag, std::string_view message) {
      std::lock_guard<std::mutex> guard(lock);
      logs.push_back(std::string(tag) + ": " + std::string(message));
    };
    bionic::attach(std::move(p));
    elf::Library& lib = linker.load(arm ? "libaa_arm64ndk_buffers.so" : "libaa_ndk_bufferstest.so");
    CHECK_EQ(lib.aarch64(), arm != 0);
    void* fn = lib.symbol(function);
    CHECK(fn != nullptr);
    int line = 0;
#ifdef AA_HAVE_ARM64
    if (arm) line = int(arm64::call(reinterpret_cast<uintptr_t>(fn), {}));
#endif
    if (!arm) line = reinterpret_cast<int(AA_SYSV*)()>(fn)();
    std::string where = std::string(function) + (arm ? " (arm64)" : " (x86_64)") + ", ligne " + std::to_string(line);
    for (const std::string& l : logs) where += "\n    " + l;
    bionic::attach({});
    check(line, where);
  }
}

void passes(const char* function) {
  on_each(function, [](int line, const std::string& where) {
    if (line != 0) throw test::Failure(where);
  });
}

}  // namespace

TEST(native_buffers_locked) { passes("buffers"); }
TEST(native_buffers_reader) { passes("reader"); }
TEST(native_buffers_yuv_reader) { passes("yuv_reader"); }

// What the graphics card draws and what the processor writes, seen by the other.
TEST(native_buffers_textures) {
  std::string why;
  const bool driver = bridge::gl::available(&why);
  on_each("drawn", [&](int line, const std::string& where) {
    if (line == -1 && !driver) return void(std::printf("  [SKIP] pas de pilote OpenGL : %s\n", why.c_str()));
    if (line != 0) throw test::Failure(where);
  });
}
