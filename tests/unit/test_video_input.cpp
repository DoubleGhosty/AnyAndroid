// The input surface of the video encoders (framework-bridge/video_input.h) without an encoder: the conversion of the
// pictures, the times, what is left out, the end of the stream, the producers that wait.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/video_input.h"
#include "test.h"

using namespace aa;
using bridge::VideoInput;

namespace {

constexpr int64_t kSecond = 1'000'000'000;

// What the encoder was given; it can be made to wait.
struct Sink {
  std::mutex lock;
  std::condition_variable changed;
  std::vector<int64_t> times;
  std::vector<uint8_t> lumas;
  int ends = 0;
  bool open = true;

  VideoInput::Sink function() {
    return [this](std::vector<uint8_t> nv12, int64_t time_us, bool end) {
      std::unique_lock<std::mutex> guard(lock);
      changed.wait(guard, [&] { return open; });
      if (end) {
        ++ends;
      } else {
        times.push_back(time_us);
        lumas.push_back(nv12.empty() ? 0 : nv12[0]);
      }
      changed.notify_all();
    };
  }
  bool wait_end() {
    std::unique_lock<std::mutex> guard(lock);
    return changed.wait_for(guard, std::chrono::seconds(60), [&] { return ends > 0; });
  }
  bool wait_pictures(size_t n) {
    std::unique_lock<std::mutex> guard(lock);
    return changed.wait_for(guard, std::chrono::seconds(60), [&] { return times.size() >= n; });
  }
  void set_open(bool value) {
    {
      std::lock_guard<std::mutex> guard(lock);
      open = value;
    }
    changed.notify_all();
  }
};

VideoInput::Options options(int32_t width, int32_t height) {
  VideoInput::Options o;
  o.width = width, o.height = height;
  o.colors = {4, 2, 3};  // BT.601 NTSC, limited, SDR
  return o;
}

bridge::QueuedImage picture(int64_t time_us, uint32_t color = 0xFFFFFFFF, int32_t width = 16, int32_t height = 16) {
  bridge::QueuedImage i;
  i.pixels = std::make_shared<bridge::PixelBuffer>();
  i.pixels->data.assign(size_t(width) * size_t(height), color);
  i.width = width, i.height = height;
  i.timestamp = time_us * 1000;
  return i;
}

void queue(VideoInput& input, bridge::QueuedImage i) {
  while (!input.has_room(kSecond)) {
  }
  input.queue_image(std::move(i));
}

bool near(int a, int b, int by) { return std::abs(a - b) <= by; }

}  // namespace

TEST(video_input_colors) {
  // R'G'B' and the Y'CbCr of BT.601 and BT.709, limited then full range (ITU-R BT.601-7, BT.709-6).
  struct Case {
    bridge::VideoColors colors;
    uint32_t rgba;
    int y, u, v;
  };
  const Case cases[] = {
      {{4, 2, 3}, 0xFFFFFFFF, 235, 128, 128}, {{4, 2, 3}, 0xFF000000, 16, 128, 128}, {{4, 2, 3}, 0xFF0000FF, 81, 90, 240},
      {{4, 2, 3}, 0xFF00FF00, 145, 54, 34},   {{4, 2, 3}, 0xFFFF0000, 41, 240, 110}, {{1, 2, 3}, 0xFF0000FF, 63, 102, 240},
      {{1, 2, 3}, 0xFF00FF00, 173, 42, 26},   {{1, 1, 3}, 0xFFFFFFFF, 255, 128, 128}, {{1, 1, 3}, 0x00000000, 0, 128, 128},
      {{1, 1, 3}, 0xFFFF0000, 18, 255, 116},
  };
  for (const Case& c : cases) {
    const std::vector<uint32_t> rgba(6 * 4, c.rgba);
    // Bytes after the picture stay as they were.
    std::vector<uint8_t> out(6 * 4 * 3 / 2 + 8, 0xA5);
    bridge::rgba_to_nv12(rgba.data(), 6, 4, c.colors, out.data());
    for (size_t i = 0; i < 24; ++i) CHECK(near(out[i], c.y, 1));
    for (size_t i = 24; i < 36; i += 2) CHECK(near(out[i], c.u, 1) && near(out[i + 1], c.v, 1));
    for (size_t i = 36; i < out.size(); ++i) CHECK_EQ(int(out[i]), 0xA5);
  }
}

TEST(video_input_times_and_end) {
  auto input = VideoInput::create();
  Sink sink;
  input->configure(options(16, 16));
  int32_t w = 0, h = 0;
  CHECK(input->default_size(w, h) && w == 16 && h == 16);
  queue(*input, picture(1000));  // before start: it waits
  input->start(sink.function());
  queue(*input, picture(2000, 0xFF000000));
  queue(*input, picture(2000));  // not later than the one before: left out
  queue(*input, picture(1500));
  queue(*input, picture(5000, 0xFFFFFFFF, 40, 8));  // of another size: fitted
  CHECK(input->signal_end());
  CHECK(!input->signal_end());
  CHECK(sink.wait_end());
  input->queue_image(picture(9000));  // after the end: nobody takes it
  input->stop();
  CHECK(sink.times == (std::vector<int64_t>{1000, 2000, 5000}));
  CHECK(near(sink.lumas[0], 235, 1) && near(sink.lumas[1], 16, 1));
  CHECK_EQ(sink.ends, 1);

  // Again, for the next encoder, as a persistent surface is; then no more.
  Sink next;
  input->configure(options(16, 16));
  input->start(next.function());
  queue(*input, picture(10));  // earlier than the last encoder's
  CHECK(input->signal_end());
  CHECK(next.wait_end());
  CHECK(next.times == (std::vector<int64_t>{10}));
  input->close();
  CHECK(!input->default_size(w, h));
  CHECK(input->has_room(0));
}

TEST(video_input_paces_its_producer) {
  auto input = VideoInput::create();
  Sink sink;
  sink.open = false;
  input->configure(options(16, 16));
  input->start(sink.function());
  std::atomic<int> queued{0};
  std::thread producer([&] {
    for (int i = 0; i < 40; ++i) {
      queue(*input, picture(1000 * (i + 1)));
      ++queued;
    }
  });
  // The encoder is stuck: the queue fills, and the producer waits.
  while (input->has_room(0)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(!input->has_room(20'000'000));
  CHECK(queued.load() < 40);
  sink.set_open(true);
  producer.join();
  CHECK(input->signal_end());
  CHECK(sink.wait_end());
  CHECK_EQ(sink.times.size(), size_t(40));  // none dropped
  // A producer that waits when the surface goes is let go.
  Sink stuck;
  stuck.open = false;
  input->configure(options(16, 16));
  input->start(stuck.function());
  std::thread late([&] {
    for (int i = 0; i < 40; ++i) queue(*input, picture(1000 * (i + 1)));
  });
  while (input->has_room(0)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  input->close();
  late.join();
  stuck.set_open(true);
}

TEST(video_input_parameters) {
  auto run = [](VideoInput::Options o, const std::vector<int64_t>& times, const auto& before) {
    auto input = VideoInput::create();
    Sink sink;
    input->configure(o);
    before(*input);
    input->start(sink.function());
    for (int64_t t : times) queue(*input, picture(t));
    input->signal_end();
    CHECK(sink.wait_end());
    input->close();
    return sink.times;
  };
  const auto nothing = [](VideoInput&) {};
  // "max-fps-to-encoder" 10: of a picture every 50 ms, one in two.
  VideoInput::Options slower = options(16, 16);
  slower.max_fps = 10;
  CHECK(run(slower, {0, 50000, 100000, 150000, 200000}, nothing) == (std::vector<int64_t>{0, 100000, 200000}));
  // "capture-rate" 1 for a "frame-rate" of 10: a second of capture is a tenth of the video.
  VideoInput::Options lapse = options(16, 16);
  lapse.capture_fps = 1, lapse.frame_rate = 10;
  CHECK(run(lapse, {1000000, 2000000, 3000000}, nothing) == (std::vector<int64_t>{100000, 200000, 300000}));
  // "time-offset-us", "skip-frames-before".
  CHECK(run(options(16, 16), {1000, 2000}, [](VideoInput& i) { i.set_time_offset(500); }) == (std::vector<int64_t>{1500, 2500}));
  CHECK(run(options(16, 16), {1000, 2000, 3000}, [](VideoInput& i) { i.skip_frames_before(2000); }) == (std::vector<int64_t>{0, 1000}));
  // "drop-input-frames" from a time, then no more.
  CHECK(run(options(16, 16), {1000, 2000, 3000, 4000},
            [](VideoInput& i) {
              i.suspend(true, 2000);
              i.suspend(false, 4000);
            }) == (std::vector<int64_t>{1000, 4000}));
  // "create-input-buffers-suspended".
  VideoInput::Options suspended = options(16, 16);
  suspended.suspended = true;
  CHECK(run(suspended, {1000, 2000}, nothing).empty());
  // "repeat-previous-frame-after": the last picture again, ten times.
  VideoInput::Options repeated = options(16, 16);
  repeated.repeat_after_us = 1000;
  auto input = VideoInput::create();
  Sink sink;
  input->configure(repeated);
  input->start(sink.function());
  queue(*input, picture(1000));
  CHECK(sink.wait_pictures(11));
  input->signal_end();
  CHECK(sink.wait_end());
  CHECK_EQ(sink.times.size(), size_t(11));
  CHECK_EQ(sink.times.back(), int64_t(11000));
}
