// The host's camera (framework-bridge/host_camera.h) by its made-up source: what it shows, its pace, when it opens and
// closes, what it says when it is busy, refused or unplugged; and the pictures of a webcam turned into NV12. The webcam is
// never opened nor looked for here.
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/host_camera.h"
#include "framework-bridge/video_output.h"
#include "test.h"

using namespace aa;
namespace camera = bridge::camera;
using camera::PixelFormat;
using camera::Status;
using Kind = camera::Options::Kind;

namespace {

bool until(const std::function<bool()>& condition) {
  const int64_t start = clock::monotonic_nanos();
  while (!condition()) {
    if (clock::monotonic_nanos() - start > 20'000'000'000) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

void use(const char* text) {
  CHECK(until([] { return camera::open_sources() == 0; }));
  camera::configure(camera::parse_options(text));
}

bool near(uint32_t rgba, uint32_t rgb) {
  const int r = int(rgba & 255) - int(rgb >> 16 & 255), g = int(rgba >> 8 & 255) - int(rgb >> 8 & 255),
            b = int(rgba >> 16 & 255) - int(rgb & 255);
  return std::abs(r) <= 3 && std::abs(g) <= 3 && std::abs(b) <= 3;
}

// A 4 x 2 picture whose samples are all known: Y 10 to 17, U 100 and 101, V 200 and 201.
const std::vector<uint8_t> kNv12 = {10, 11, 12, 13, 14, 15, 16, 17, 100, 200, 101, 201};

}  // namespace

TEST(host_camera_options) {
  CHECK(camera::parse_options(nullptr).kind == Kind::kWebcam);
  CHECK(camera::parse_options("").kind == Kind::kWebcam);
  CHECK(camera::parse_options("webcam").front);
  CHECK(!camera::parse_options("webcam back").front);
  // What makes no sense is never the webcam.
  for (const char* text : {"none", " ", "Webcam", "webcam 640x480", "webcam deny", "pattern 640", "pattern 641x480", "pattern 0x480",
                           "pattern 99999x480", "pattern fps=0", "pattern fps=61", "pattern busy=x", "pattern unplug=-1",
                           "pattern colors=FF0000", "pattern colors=FF0000,00FF00,0000FF,FFFF0G", "pattern side",
                           "pattern colors=FF0000,00FF00,0000FF,FFFF00,112233", "back"}) {
    CHECK(camera::parse_options(text).kind == Kind::kNone);
  }
  const auto o = camera::parse_options("pattern front 640x480 colors=102030,a0B0c0,000000,FFFFFF fps=15 busy=2 unplug=300 deny");
  CHECK(o.kind == Kind::kPattern);
  CHECK(o.front);
  CHECK(!camera::parse_options("pattern").front);
  CHECK_EQ(o.width, 640);
  CHECK_EQ(o.height, 480);
  CHECK_EQ(o.colors[0], 0x102030u);
  CHECK_EQ(o.colors[1], 0xA0B0C0u);
  CHECK_EQ(o.colors[3], 0xFFFFFFu);
  CHECK_EQ(o.fps, 15);
  CHECK_EQ(o.busy, 2);
  CHECK_EQ(o.unplug_ms, int64_t(300));
  CHECK(o.deny);
}

TEST(host_camera_pattern) {
  use("pattern 640x480 fps=50 colors=C02010,10A030,2040D0,E0C000");
  CHECK(camera::present());
  CHECK_EQ(camera::open_sources(), 0);
  {
    camera::Capture capture;
    std::shared_ptr<const camera::Frame> first, later;
    CHECK(capture.next(0, 20'000, first) == Status::kOk);
    CHECK_EQ(camera::open_sources(), 1);
    CHECK_EQ(first->width, 640);
    CHECK_EQ(first->height, 480);
    CHECK_EQ(first->nv12.size(), size_t(640 * 480 * 3 / 2));
    std::vector<uint32_t> rgba(640 * 480);
    bridge::yuv_to_rgba(first->nv12.data(), 640, 480, true, first->colors, rgba.data());
    const auto at = [&](size_t x, size_t y) { return rgba[y * 640 + x]; };
    CHECK(near(at(100, 100), 0xC02010));
    CHECK(near(at(500, 100), 0x10A030));
    CHECK(near(at(100, 400), 0x2040D0));
    CHECK(near(at(500, 400), 0xE0C000));
    CHECK(near(at(320, 240), 0xFFFFFF));
    CHECK(near(at(262, 182), 0xFFFFFF));
    CHECK(near(at(258, 182), 0xC02010));
    // Its times are 20 ms apart, or several times that when the machine is late.
    CHECK(capture.next(first->number + 4, 20'000, later) == Status::kOk);
    CHECK(later->number >= first->number + 5);
    CHECK_EQ((later->when - first->when) % 20'000'000, int64_t(0));
    CHECK(later->when - first->when >= 100'000'000);
    CHECK(later->when <= clock::monotonic_nanos());
    // One that is there already is given at once.
    CHECK(capture.next(later->number - 1, 0, first) == Status::kOk);
  }
  CHECK(until([] { return camera::open_sources() == 0; }));
}

TEST(host_camera_stop) {
  use("pattern fps=1");
  camera::Capture capture;
  std::shared_ptr<const camera::Frame> frame;
  CHECK(capture.next(0, 20'000, frame) == Status::kOk);
  // Who waits for a picture is woken up, and the source closes without waiting for it.
  std::thread stopper([&] { capture.stop(); });
  CHECK(capture.next(1'000'000, 60'000, frame) == Status::kWaiting);
  stopper.join();
  CHECK(until([] { return camera::open_sources() == 0; }));
  CHECK(capture.next(0, 0, frame) == Status::kWaiting);
}

TEST(host_camera_failures) {
  std::shared_ptr<const camera::Frame> frame;
  use("none");
  CHECK(!camera::present());
  CHECK(camera::Capture().next(0, 20'000, frame) == Status::kAbsent);
  use("pattern deny");
  CHECK(camera::present());
  CHECK(camera::Capture().next(0, 20'000, frame) == Status::kDenied);
  use("pattern busy=2");
  for (const Status expected : {Status::kBusy, Status::kBusy, Status::kOk}) {
    camera::Capture capture;
    CHECK(capture.next(0, 20'000, frame) == expected);
    if (expected != Status::kOk) {
      CHECK(capture.next(0, 20'000, frame) == expected);
      CHECK_EQ(camera::open_sources(), 0);  // closed before it is told
    }
  }
  use("pattern fps=50 unplug=100");
  {
    camera::Capture capture;
    uint64_t seen = 0;
    Status status;
    while ((status = capture.next(seen, 20'000, frame)) == Status::kOk) seen = frame->number;
    CHECK(status == Status::kAbsent);
    CHECK(seen >= 1);
    CHECK(!camera::present());
    CHECK_EQ(camera::open_sources(), 0);
  }
  CHECK(camera::Capture().next(0, 20'000, frame) == Status::kAbsent);  // for good
  use("none");
}

TEST(host_camera_to_nv12) {
  std::vector<uint8_t> out;
  const auto convert = [&](PixelFormat f, const std::vector<uint8_t>& in, int64_t stride) {
    return camera::to_nv12(f, in.data(), in.size(), stride, 4, 2, {4, 2, 3}, out);
  };
  CHECK(convert(PixelFormat::kNv12, kNv12, 4));
  CHECK(out == kNv12);
  // Padded rows, whose last one need not be.
  CHECK(convert(PixelFormat::kNv12, {10, 11, 12, 13, 0, 0, 14, 15, 16, 17, 0, 0, 100, 200, 101, 201}, 6));
  CHECK(out == kNv12);
  CHECK(convert(PixelFormat::kI420, {10, 11, 12, 13, 14, 15, 16, 17, 100, 101, 200, 201}, 4));
  CHECK(out == kNv12);
  CHECK(convert(PixelFormat::kYv12, {10, 11, 12, 13, 0, 0, 14, 15, 16, 17, 0, 0, 200, 201, 0, 100, 101}, 6));
  CHECK(out == kNv12);
  // The chroma of two rows, averaged.
  CHECK(convert(PixelFormat::kYuy2, {10, 99, 11, 198, 12, 100, 13, 200, 14, 101, 15, 202, 16, 102, 17, 202}, 8));
  CHECK(out == kNv12);
  CHECK(convert(PixelFormat::kUyvy, {99, 10, 198, 11, 100, 12, 200, 13, 101, 14, 202, 15, 102, 16, 202, 17}, 8));
  CHECK(out == kNv12);
  // White above, black below: B, G, R, and the other way up.
  const std::vector<uint8_t> rgb24 = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  CHECK(convert(PixelFormat::kRgb24, rgb24, 12));
  CHECK_EQ(int(out[0]), 235);
  CHECK_EQ(int(out[7]), 16);
  CHECK(convert(PixelFormat::kRgb24, rgb24, -12));
  CHECK_EQ(int(out[0]), 16);
  CHECK_EQ(int(out[7]), 235);
  std::vector<uint8_t> red(32);
  for (size_t i = 0; i < 32; i += 4) red[i + 2] = 255;
  CHECK(convert(PixelFormat::kRgb32, red, 16));
  CHECK_EQ(int(out[0]), 81);
  CHECK_EQ(int(out[8]), 90);
  CHECK_EQ(int(out[9]), 240);

  // Sizes that do not hold the picture, one byte short of each.
  const auto refused = [&](PixelFormat f, size_t bytes, int64_t stride, int32_t w = 4, int32_t h = 2) {
    const std::vector<uint8_t> in(bytes);
    return !camera::to_nv12(f, in.data(), bytes, stride, w, h, {4, 2, 3}, out);
  };
  CHECK(refused(PixelFormat::kNv12, 11, 4));
  CHECK(refused(PixelFormat::kI420, 11, 4));
  CHECK(refused(PixelFormat::kYv12, 16, 6));
  CHECK(refused(PixelFormat::kYuy2, 15, 8));
  CHECK(refused(PixelFormat::kRgb24, 23, 12));
  CHECK(refused(PixelFormat::kRgb32, 31, -16));
  CHECK(refused(PixelFormat::kNv12, 1000, 3));
  CHECK(refused(PixelFormat::kNv12, 1000, -4));
  CHECK(refused(PixelFormat::kI420, 1000, 5));
  CHECK(refused(PixelFormat::kNv12, 1000, INT64_MIN));
  CHECK(refused(PixelFormat::kNv12, 1000, INT64_MAX));
  CHECK(refused(PixelFormat::kNv12, 1000, 4, 3, 2));
  CHECK(refused(PixelFormat::kNv12, 1000, 4, 4, 1));
  CHECK(refused(PixelFormat::kNv12, 1000, 4, 0, 0));
  CHECK(refused(PixelFormat::kNv12, 1000, 1 << 20, 1 << 20, 1 << 20));
  CHECK(refused(PixelFormat::kNv12, 1000, 4, -4, -2));
}
