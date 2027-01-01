// The sensors of the device (framework-bridge/host_sensors.h) by its simulated ones: what a queue receives and when, the
// 200 Hz an application is held to, the one out of sight. Windows is never asked anything here.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/host_sensors.h"
#include "test.h"

using namespace aa;
namespace sensors = bridge::sensors;
using sensors::Event;
using sensors::Queue;
using Kind = sensors::Options::Kind;

namespace {

void use(const char* text) {
  sensors::set_access(true);
  sensors::configure(sensors::parse_options(text));
}

struct Client {
  std::atomic<int> wakes{0};
  Queue queue;
  explicit Client(sensors::Limits limits = {}) : queue(limits, [this] { ++wakes; }) {}
  // Past the last wake that may be running.
  ~Client() {
    for (const auto& s : sensors::list()) queue.disable(s.handle);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  }

  std::vector<Event> during(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    return queue.take(1000);
  }
  // Until `count` have come.
  std::vector<Event> next(size_t count, int ms = 10'000) {
    std::vector<Event> all;
    const int64_t end = clock::monotonic_nanos() + int64_t(ms) * 1'000'000;
    while (all.size() < count && clock::monotonic_nanos() < end) {
      for (auto& e : queue.take(count - all.size())) all.push_back(e);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return all;
  }
};

// The mean time between them, in milliseconds.
double pace(const std::vector<Event>& events) {
  return events.size() < 2 ? 0 : double(events.back().timestamp - events.front().timestamp) / 1e6 / double(events.size() - 1);
}

}  // namespace

TEST(host_sensors_options) {
  CHECK(sensors::parse_options(nullptr).kind == Kind::kWindows);
  CHECK(sensors::parse_options("").kind == Kind::kWindows);
  // What makes no sense is never Windows.
  for (const char* text : {"none", " ", "accelerometer", "accelerometer=", "accelerometer=1,2", "accelerometer=1,2,3,4", "light=x", "light=nan",
                           "light=1,", "light=1@", "light=1@5", "light=1@0:2", "light=1@20:2@10:3", "light=1@-5:2", "pressure=1013",
                           "light=1 none", "rotation_vector=0,0,0", "light=1@2x:3"}) {
    CHECK(sensors::parse_options(text).kind == Kind::kNone);
  }
  const auto o = sensors::parse_options("accelerometer=0,0,9.81 light=250@1500:40@2000:1e3");
  CHECK(o.kind == Kind::kSimulated);
  CHECK_EQ(o.sensors.size(), size_t(2));
  CHECK_EQ(o.sensors[0].type, int(sensors::kAccelerometer));
  CHECK_EQ(o.sensors[1].values.size(), size_t(3));
  CHECK_EQ(o.sensors[1].values[1].first, int64_t(1500));
  CHECK_EQ(o.sensors[1].values[2].second[0], 1000.0f);
}

TEST(host_sensors_none) {
  use("none");
  CHECK(sensors::list().empty());
  Client c;
  CHECK_EQ(c.queue.enable(1, 1000), sensors::kBadValue);
  CHECK_EQ(c.queue.disable(1), sensors::kBadValue);
  CHECK_EQ(c.queue.set_rate(1, 1000), sensors::kBadValue);
  CHECK_EQ(c.queue.flush(), sensors::kOk);
  CHECK(c.queue.empty());
}

TEST(host_sensors_pace) {
  use("accelerometer=0.5,0,9.81 rotation_vector=0,0,0.6,0.8");
  CHECK_EQ(sensors::list().size(), size_t(2));
  Client c;
  CHECK_EQ(c.queue.enable(1, 10'000), sensors::kOk);
  const auto events = c.next(50);
  CHECK_EQ(events.size(), size_t(50));
  CHECK_EQ(events[0].reading.values[0], 0.5f);
  CHECK_EQ(events[0].reading.values[2], 9.81f);
  CHECK_EQ(events[0].reading.accuracy, 3);
  CHECK(std::is_sorted(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.timestamp < b.timestamp; }));
  // Never faster than asked; slower when the machine is loaded.
  CHECK(pace(events) > 9.5 && pace(events) < 30);
  // Another period for the same sensor, by the two ways.
  CHECK_EQ(c.queue.enable(1, 40'000), sensors::kOk);
  c.queue.take(1000);
  CHECK(pace(c.next(8)) > 35);
  CHECK_EQ(c.queue.set_rate(1, 5'000'000), sensors::kOk);
  c.next(2);
  CHECK(pace(c.next(30)) < 25);
  CHECK_EQ(c.queue.set_rate(1, -1), sensors::kBadValue);
  CHECK_EQ(c.queue.set_rate(2, 5'000'000), sensors::kBadValue);  // not enabled
  CHECK_EQ(c.queue.disable(1), sensors::kOk);
  c.during(30);
  CHECK(c.during(60).empty());
  CHECK_EQ(c.queue.disable(1), sensors::kBadValue);
  // The heading of a rotation has no accuracy.
  CHECK_EQ(c.queue.enable(2, 5'000), sensors::kOk);
  const auto turned = c.next(1);
  CHECK_EQ(turned.at(0).reading.values[3], 0.8f);
  CHECK_EQ(turned.at(0).reading.values[4], -1.0f);
}

TEST(host_sensors_rate_cap) {
  use("accelerometer=0,0,9.81 rotation_vector=0,0,0,1");
  const sensors::Limits capped{true, false}, debuggable{true, true};
  const sensors::Sensor &accelerometer = sensors::list()[0], &rotation = sensors::list()[1];
  CHECK_EQ(sensors::min_delay_us(accelerometer, {}), 2500);
  CHECK_EQ(sensors::min_delay_us(accelerometer, capped), 5000);
  CHECK_EQ(sensors::min_delay_us(rotation, capped), 2500);
  {
    Client slow(capped), fast;
    CHECK_EQ(slow.queue.enable(1, 0), sensors::kOk);
    CHECK_EQ(fast.queue.enable(1, 0), sensors::kOk);
    CHECK(pace(slow.next(40)) > 4.8);
    // Faster than 200 Hz, when nothing else keeps the machine busy.
    double best = 100;
    for (int attempt = 0; attempt < 20 && best > 4; ++attempt) {
      fast.queue.take(1000);
      best = std::min(best, pace(fast.next(20)));
    }
    CHECK(best > 2.3 && best < 4);
  }
  Client told(debuggable);
  CHECK_EQ(told.queue.enable(1, 4'999), sensors::kPermissionDenied);
  CHECK_EQ(told.queue.enable(1, 5'000), sensors::kOk);
  CHECK_EQ(told.queue.set_rate(1, 1'000'000), sensors::kPermissionDenied);
  CHECK_EQ(told.queue.enable(2, 0), sensors::kOk);  // not a sensor of that set
}

TEST(host_sensors_light_changes) {
  use("light=250@300:40");
  Client c;
  CHECK_EQ(c.queue.enable(1, 0), sensors::kOk);
  const auto changes = c.next(2);
  CHECK_EQ(changes.size(), size_t(2));
  CHECK_EQ(changes[0].reading.values[0], 250.0f);
  CHECK_EQ(changes[1].reading.values[0], 40.0f);
  CHECK(changes[1].timestamp - changes[0].timestamp > 290'000'000);
  CHECK(c.during(100).empty());
  // Whoever comes next is told the present value at once.
  Client other;
  CHECK_EQ(other.queue.enable(1, 200'000), sensors::kOk);
  CHECK_EQ(other.next(1).at(0).reading.values[0], 40.0f);
  CHECK(c.queue.empty());
}

TEST(host_sensors_flush) {
  use("accelerometer=0,0,9.81 light=250");
  Client c;
  CHECK_EQ(c.queue.flush(), sensors::kOk);
  CHECK(c.queue.empty());  // nothing enabled
  CHECK_EQ(c.queue.enable(2, 0), sensors::kOk);
  CHECK(!c.next(1).at(0).flushed);
  c.wakes = 0;
  CHECK_EQ(c.queue.flush(), sensors::kOk);
  CHECK_EQ(c.wakes.load(), 1);
  auto done = c.queue.take(10);
  CHECK(done.size() == 1 && done[0].flushed && done[0].handle == 2);
  // Values are lost before the end of a flush is.
  CHECK_EQ(c.queue.enable(1, 0), sensors::kOk);
  CHECK_EQ(c.queue.flush(), sensors::kOk);
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  const auto all = c.queue.take(1000);
  CHECK_EQ(all.size(), size_t(256));
  CHECK_EQ(std::count_if(all.begin(), all.end(), [](const Event& e) { return e.flushed; }), std::ptrdiff_t(2));
}

TEST(host_sensors_out_of_sight) {
  use("accelerometer=0,0,9.81 light=250");
  Client c;
  CHECK_EQ(c.queue.enable(1, 5'000), sensors::kOk);
  CHECK_EQ(c.queue.enable(2, 0), sensors::kOk);
  CHECK_EQ(c.next(5).size(), size_t(5));
  sensors::set_access(false);
  c.queue.take(1000);
  CHECK(c.during(100).empty());
  CHECK_EQ(c.queue.flush(), sensors::kInvalidOperation);
  CHECK_EQ(c.queue.set_rate(1, 10'000'000), sensors::kOk);  // it stays enabled
  // Back: the light is told again though it has not changed.
  sensors::set_access(true);
  bool light = false;
  for (const auto& e : c.next(5)) light |= e.type == sensors::kLight;
  CHECK(light);
}

TEST(host_sensors_queue_ends) {
  use("accelerometer=0,0,9.81");
  // Queues that come and go while the others are served.
  Client steady;
  CHECK_EQ(steady.queue.enable(1, 1'000), sensors::kOk);
  std::atomic<int> wakes{0};
  for (int i = 0; i < 200; ++i) {
    Queue brief({}, [&wakes] { ++wakes; });
    CHECK_EQ(brief.enable(1, 1'000), sensors::kOk);
    if (i % 10 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  steady.queue.take(1000);
  CHECK_EQ(steady.next(5).size(), size_t(5));
  CHECK(wakes > 0);
}
