// OpenGL ES over the driver's desktop OpenGL (ADR-014, GL1): the host side of EGL. Without a
// hardware OpenGL driver (Windows Server of the CI), only the refusal is checked.

#include <cstdint>
#include <cstdio>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "framework-bridge/gl_host.h"
#include "framework-bridge/internal.h"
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
using GetIntegerv = void(__stdcall*)(unsigned, int*);
using GetError = unsigned(__stdcall*)();
constexpr unsigned kColorBufferBit = 0x4000, kScissorTest = 0x0C11, kDrawFramebufferBinding = 0x8CA6;

// The image eglSwapBuffers shows, waited for.
std::vector<uint32_t> swapped(gl::Surface& surface) {
  std::vector<uint32_t> image;
  const bool ok = gl::swap(surface, [&](std::shared_ptr<aa::bridge::PixelBuffer> pixels, int32_t, int32_t, int64_t) {
    image = pixels->data;
  });
  gl::finish(surface);
  CHECK(ok);
  return image;
}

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
  auto pixels = swapped(*surface);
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
    auto image = swapped(*surface);
    if (!image.empty()) seen[i] = image[0];
    gl::make_current(nullptr, nullptr);
  };
  std::thread a(run, 0, 0.0f), b(run, 1, 1.0f);
  a.join();
  b.join();
  CHECK_EQ(seen[0], 0xFF00FF00u);
  CHECK_EQ(seen[1], 0xFF00FFFFu);
}

// eglSwapBuffers does not wait for its image: the application draws the next ones meanwhile, in
// other buffers, until two are on their way. The images come in their order, each at the size it was
// drawn at, and one still held by the compositor is not written over.
TEST(gl_images_are_delivered_in_order_while_drawing) {
  if (skip_without_gpu()) return;
  auto context = gl::create_context(nullptr, 2);
  auto surface = gl::create_surface(64, 32, true);
  CHECK(gl::make_current(context, surface));
  auto clear_color = reinterpret_cast<ClearColor>(gl::proc("glClearColor"));
  auto clear = reinterpret_cast<Clear>(gl::proc("glClear"));
  auto get = reinterpret_cast<GetIntegerv>(gl::proc("glGetIntegerv"));
  auto error = reinterpret_cast<GetError>(gl::proc("glGetError"));
  CHECK(clear_color && clear && get && error);
  struct Image {
    std::shared_ptr<aa::bridge::PixelBuffer> pixels;
    int32_t width, height;
  };
  std::vector<Image> images;  // written by the reader's thread, read here after finish
  std::promise<void> open;
  std::shared_future<void> gate = open.get_future().share();
  auto draw = [&](int i) {
    clear_color(float(i) / 255.0f, 0, 0, 1);
    clear(kColorBufferBit);
    return gl::swap(*surface, [&](std::shared_ptr<aa::bridge::PixelBuffer> pixels, int32_t w, int32_t h, int64_t) {
      gate.wait();
      images.push_back({std::move(pixels), w, h});
    });
  };
  CHECK(draw(0) && draw(1));  // both return while the compositor still has not taken the first one
  open.set_value();
  for (int i = 2; i < 10; ++i) CHECK(draw(i));
  // Resized with images on their way: they keep their size, the next ones have the new one.
  gl::resize_surface(*surface, 16, 8);
  int bound = 0;
  get(kDrawFramebufferBinding, &bound);
  CHECK_EQ(uint32_t(bound), gl::default_framebuffer());  // still the application's framebuffer 0
  for (int i = 10; i < 14; ++i) CHECK(draw(i));
  gl::finish(*surface);
  CHECK_EQ(images.size(), size_t(14));
  for (size_t i = 0; i < images.size(); ++i) {
    const bool resized = i >= 10;
    CHECK_EQ(images[i].width, resized ? 16 : 64);
    CHECK_EQ(images[i].height, resized ? 8 : 32);
    CHECK_EQ(images[i].pixels->data.size(), size_t(images[i].width) * size_t(images[i].height));
    CHECK_EQ(images[i].pixels->data.front(), 0xFF000000u | uint32_t(i));
    CHECK_EQ(images[i].pixels->data.back(), 0xFF000000u | uint32_t(i));
  }
  // The surface goes while an image of it is on its way; another one takes its place.
  CHECK(draw(14));
  std::weak_ptr<gl::Surface> gone = surface;
  surface = gl::create_surface(8, 8, false);
  CHECK(gl::make_current(context, surface));
  CHECK(gone.expired());
  CHECK(draw(15));
  gl::finish(*surface);
  CHECK_EQ(images.size(), size_t(16));
  CHECK_EQ(images[14].pixels->data.front(), 0xFF00000Eu);
  CHECK_EQ(images.back().pixels->data.front(), 0xFF00000Fu);
  CHECK_EQ(error(), 0u);
  gl::make_current(nullptr, nullptr);
}

// AA_NO_GPU is honoured at the first question only; the refusal names its cause.
TEST(gl_refusal_names_its_cause) {
  std::string why;
  bool ok = gl::available(&why);
  CHECK(ok || !why.empty());
}

// The buffers of the size before go while those of the new one are made: no image may be another's.
TEST(gl_images_after_a_resize_are_their_own) {
  if (skip_without_gpu()) return;
  auto context = gl::create_context(nullptr, 2);
  auto surface = gl::create_surface(64, 32, true);
  CHECK(gl::make_current(context, surface));
  auto clear_color = reinterpret_cast<ClearColor>(gl::proc("glClearColor"));
  auto clear = reinterpret_cast<Clear>(gl::proc("glClear"));
  int bad = 0, total = 0;
  for (int round = 0; round < 400; ++round) {
    const int w = 16 + (round % 5) * 16;
    gl::resize_surface(*surface, w, w / 2);
    for (int i = 0; i < 6; ++i) {
      const int v = (round * 6 + i) % 255 + 1;
      clear_color(float(v) / 255.0f, 0, 0, 1);
      clear(kColorBufferBit);
      CHECK(gl::swap(*surface, [&, v, i, round](std::shared_ptr<aa::bridge::PixelBuffer> p, int32_t, int32_t, int64_t) {
        ++total;
        if (p->data.front() != (0xFF000000u | uint32_t(v)) || p->data.back() != p->data.front()) {
          if (++bad < 5) std::printf("  tour %d, image %d : %08x %08x au lieu de %02x\n", round, i, p->data.front(), p->data.back(), v);
        }
      }));
    }
  }
  gl::finish(*surface);
  CHECK_EQ(total, 2400);
  CHECK_EQ(bad, 0);
}
