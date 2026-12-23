// OpenGL ES over the driver's desktop OpenGL (ADR-014, GL1): the host side of EGL. Without a
// hardware OpenGL driver (Windows Server of the CI), only the refusal is checked.

#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>

#include "framework-bridge/gl_host.h"
#include "test.h"

namespace gl = aa::bridge::gl;

namespace {

bool skip_without_gpu() {
  std::string why;
  if (gl::available(&why)) return false;
  std::printf("  (pas de pilote OpenGL, test non exécuté : %s)\n", why.c_str());
  return true;
}

using ClearColor = void(__stdcall*)(float, float, float, float);
using Clear = void(__stdcall*)(unsigned);
using Scissor = void(__stdcall*)(int, int, int, int);
using Enable = void(__stdcall*)(unsigned);
constexpr unsigned kColorBufferBit = 0x4000, kScissorTest = 0x0C11;

}  // namespace

// A context, an offscreen surface, a clear and a scissored clear, read back top row first.
TEST(gl_surface_is_cleared_and_read_back) {
  if (skip_without_gpu()) return;
  auto context = gl::create_context(nullptr, 2);
  CHECK(context != nullptr);
  auto surface = gl::create_surface(4, 2, true);
  CHECK(gl::make_current(context, surface));
  CHECK(gl::default_framebuffer() != 0);
  auto clear_color = reinterpret_cast<ClearColor>(gl::proc("glClearColor"));
  auto clear = reinterpret_cast<Clear>(gl::proc("glClear"));
  auto scissor = reinterpret_cast<Scissor>(gl::proc("glScissor"));
  auto enable = reinterpret_cast<Enable>(gl::proc("glEnable"));
  CHECK(clear_color && clear && scissor && enable);
  clear_color(1, 0, 0, 1);
  clear(kColorBufferBit);
  // The bottom row (GL's y 0) blue: the read-back puts it last.
  enable(kScissorTest);
  scissor(0, 0, 4, 1);
  clear_color(0, 0, 1, 1);
  clear(kColorBufferBit);
  auto pixels = gl::read_back(*surface);
  CHECK_EQ(pixels.size(), size_t(8));
  // RGBA bytes: red is 0xFF0000FF as a little-endian word, blue 0xFFFF0000.
  CHECK_EQ(pixels[0], 0xFF0000FFu);
  CHECK_EQ(pixels[3], 0xFF0000FFu);
  CHECK_EQ(pixels[4], 0xFFFF0000u);
  CHECK_EQ(pixels[7], 0xFFFF0000u);
  gl::make_current(nullptr, nullptr);
  CHECK(gl::current_context() == nullptr);
}

// Two contexts on two threads, each current on its own thread at once (eglMakeCurrent per thread).
TEST(gl_contexts_are_current_per_thread) {
  if (skip_without_gpu()) return;
  uint32_t seen[2] = {0, 0};
  auto run = [&](int i, float red) {
    auto context = gl::create_context(nullptr, 2);
    auto surface = gl::create_surface(2, 2, false);
    if (!context || !gl::make_current(context, surface)) return;
    auto clear_color = reinterpret_cast<ClearColor>(gl::proc("glClearColor"));
    auto clear = reinterpret_cast<Clear>(gl::proc("glClear"));
    clear_color(red, 1, 0, 1);
    clear(kColorBufferBit);
    seen[i] = gl::read_back(*surface)[0];
    gl::make_current(nullptr, nullptr);
  };
  std::thread a(run, 0, 0.0f), b(run, 1, 1.0f);
  a.join();
  b.join();
  CHECK_EQ(seen[0], 0xFF00FF00u);
  CHECK_EQ(seen[1], 0xFF00FFFFu);
}

// AA_NO_GPU is honoured at the first question only; the refusal names its cause.
TEST(gl_refusal_names_its_cause) {
  std::string why;
  bool ok = gl::available(&why);
  CHECK(ok || !why.empty());
}
