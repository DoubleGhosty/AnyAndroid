// The images of an application's windows on their way to the first process, and the layers it lets go
// (shared_frames.h, framework_surface.cpp; ADR-012 M2a). Both sides run here in one process.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "framework-bridge/bridge.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/shared_frames.h"
#include "test.h"

namespace bridge = aa::bridge;

namespace {

std::string unique_name(const char* what) {
  static int serial = 0;
  return "Local\\anyandroid-test-" + std::to_string(GetCurrentProcessId()) + "-" + what + std::to_string(++serial);
}

}  // namespace

// A writer that never waits against a reader told only of the images it has to look for: each image
// read is whole, none is older than the one before, and the last one written is always read.
TEST(shared_frames_are_whole_and_the_last_one_arrives) {
  constexpr uint32_t kWidth = 256, kHeight = 128, kImages = 4000;
  const std::string name = unique_name("frames");
  auto writer = bridge::SharedFrameWriter::create(name, kWidth * kHeight);
  auto reader = bridge::SharedFrameReader::open(name, kWidth * kHeight);
  CHECK(writer && reader);
  if (!writer || !reader) return;
  bridge::SharedFrameReader::Image image;
  CHECK(!reader->read(image));  // nothing yet
  std::atomic<uint32_t> told{0};
  std::atomic<bool> done{false};
  std::thread writing([&] {
    std::vector<uint32_t> pixels(size_t(kWidth) * kHeight);
    for (uint32_t i = 1; i <= kImages; ++i) {
      std::fill(pixels.begin(), pixels.end(), i);
      if (writer->write(pixels.data(), kWidth, kHeight, i)) ++told;
    }
    done = true;
  });
  uint32_t heard = 0, read = 0, last = 0, torn = 0, backwards = 0;
  for (;;) {
    const bool over = done;
    if (heard == told) {
      if (over) break;
      std::this_thread::yield();
      continue;
    }
    ++heard;
    if (!reader->read(image)) continue;
    ++read;
    for (size_t i = 0; i < size_t(kWidth) * kHeight; ++i) {
      if (image.pixels[i] != image.format) {
        ++torn;
        break;
      }
    }
    if (image.format <= last) ++backwards;
    last = image.format;
  }
  writing.join();
  CHECK_EQ(torn, 0u);
  CHECK_EQ(backwards, 0u);
  CHECK_EQ(last, kImages);
  CHECK_EQ(read, heard);  // told once per image read, never for nothing
  CHECK(!reader->read(image));
}

TEST(shared_frames_check_the_writer) {
  const std::string name = unique_name("sizes");
  auto writer = bridge::SharedFrameWriter::create(name, 12);
  CHECK(writer != nullptr);
  const std::vector<uint32_t> pixels(12, 7);
  CHECK(bridge::SharedFrameReader::open(unique_name("absent"), 12) == nullptr);
  CHECK(bridge::SharedFrameReader::open(name, 4096) == nullptr);  // more than the mapping has
  auto reader = bridge::SharedFrameReader::open(name, 12);
  CHECK(reader != nullptr);
  if (!writer || !reader) return;
  bridge::SharedFrameReader::Image image;
  CHECK(writer->write(pixels.data(), 5, 5, 1));  // a size that is not the image's
  CHECK(!reader->read(image));
  CHECK(writer->write(pixels.data(), 4, 3, 2));
  CHECK(!writer->write(pixels.data(), 3, 4, 3));  // not taken yet: replaced
  CHECK(reader->read(image));
  CHECK_EQ(image.width, 3u);
  CHECK_EQ(image.height, 4u);
  CHECK_EQ(image.format, 3u);
  // Still readable when the writer is gone, as an application's last image.
  writer.reset();
  CHECK_EQ(image.pixels[11], 7u);
}

// A window of a child under its container, both layers of that child: shown from its shared images,
// kept while a process holds it, while it has a parent or while it may be on its way in a Parcel; out
// of the tree and of memory after that (SurfaceFlinger's RequestedLayerState::canBeDestroyed).
TEST(shared_frames_of_a_released_layer_leave_the_display) {
  using std::chrono::milliseconds;
  constexpr uint32_t kOwner = 4242, kOther = 5000, kWidth = 200, kHeight = 100;
  constexpr uint32_t kContainer = ((kOwner % 32000) + 1) << 16 | 8, kLayer = kContainer + 1;
  auto u32 = [](std::string& m, uint32_t v) { m.append(reinterpret_cast<const char*>(&v), 4); };
  auto text = [&](std::string& m, const std::string& v) { u32(m, uint32_t(v.size())), m += v; };
  constexpr char kHeld = 4, kReleased = 5;
  auto send = [&](uint32_t from, char kind, uint32_t layer) {
    std::string m(1, kind);
    u32(m, layer);
    bridge::surface_message(from, m);
  };
  std::mutex lock;  // the layers leave on a thread of the system
  bridge::PostedFrame shown;
  int frames = 0;
  bridge::set_frame_listener([&](const bridge::PostedFrame& f) {
    std::lock_guard<std::mutex> guard(lock);
    shown = f, ++frames;
  });
  auto count = [&] {
    std::lock_guard<std::mutex> guard(lock);
    return frames;
  };
  auto pixel = [&] {
    std::lock_guard<std::mutex> guard(lock);
    return shown.pixels ? shown.pixels->at(0) : 0u;
  };
  auto create = [&](uint32_t layer, uint32_t parent, const char* name) {
    std::string m(1, char(1));
    for (uint32_t v : {layer, parent, kWidth, kHeight, 1u, 0u}) u32(m, v);
    text(m, name);
    bridge::surface_message(kOwner, m);
  };
  create(kContainer, 0, "conteneur");
  create(kLayer, kContainer, "fenêtre");

  const std::string name = unique_name("layer");
  auto writer = bridge::SharedFrameWriter::create(name, kWidth * kHeight);
  CHECK(writer != nullptr);
  if (!writer) return;
  auto post = [&](uint32_t color) {
    const std::vector<uint32_t> pixels(size_t(kWidth) * kHeight, color);
    if (!writer->write(pixels.data(), kWidth, kHeight, 1)) return;
    std::string m(1, char(3));
    u32(m, kLayer), u32(m, kWidth * kHeight), text(m, name);
    bridge::surface_message(kOwner, m);
  };
  post(0xFF0000FF);
  CHECK_EQ(count(), 1);
  CHECK_EQ(pixel(), 0xFF0000FFu);
  const auto first = shown.pixels;
  post(0xFF00FF00);
  CHECK_EQ(count(), 2);
  CHECK_EQ(pixel(), 0xFF00FF00u);
  CHECK_EQ(first->at(0), 0xFF0000FFu);  // an image still held is not written over

  const milliseconds kept(400), well_past(900);
  bridge::keep_unheld_layers_for(std::chrono::nanoseconds(kept).count());
  auto stays = [&](uint32_t color) {
    std::this_thread::sleep_for(well_past);
    post(color);
    return pixel() == color;
  };
  send(kOwner, kReleased, kLayer);  // nobody has it: it stays under its container
  CHECK(stays(0xFF00FF01));
  send(kOther, kHeld, kContainer);  // another process has the container
  send(kOwner, kReleased, kContainer);
  CHECK(stays(0xFF00FF02));
  send(kOther, kReleased, kContainer);  // in a Parcel, which its owner reads a bit later
  send(kOwner, kHeld, kContainer);
  CHECK(stays(0xFF00FF03));
  const int before = count();
  send(kOwner, kReleased, kContainer);
  for (int i = 0; i < 100 && count() == before; ++i) std::this_thread::sleep_for(milliseconds(50));
  CHECK_EQ(count(), before + 1);  // both at once
  CHECK_EQ(pixel(), 0xFF000000u);  // the empty display

  // The first process let the mapping go: with the writer's handle, its name is free again.
  writer.reset();
  CHECK(bridge::SharedFrameReader::open(name, kWidth * kHeight) == nullptr);
  bridge::set_frame_listener(nullptr);
  bridge::keep_unheld_layers_for(std::chrono::nanoseconds(std::chrono::seconds(2)).count());
}
