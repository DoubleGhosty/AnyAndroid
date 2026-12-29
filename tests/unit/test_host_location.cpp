// The host's position (framework-bridge/host_location.h) by its made-up source: when it opens and closes, what it
// says when it is refused, unplugged or failing. Windows is never asked anything here. The places are public ones
// of Paris: the Eiffel Tower, the Louvre.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>

#include "common/clock.h"
#include "framework-bridge/host_location.h"
#include "test.h"

using namespace aa;
namespace location = bridge::location;
using location::Access;
using Kind = location::Options::Kind;

namespace {

constexpr const char* kTower = "48.8584,2.2945,5,35";

// Nothing of the test before: its request withdrawn, its source closed, its news taken.
void use(const char* text) {
  location::set_request({});
  while (location::open()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  location::configure(location::parse_options(text));
}

location::Request every(int64_t ms) { return {true, ms, false}; }

int64_t since(int64_t start) { return (clock::monotonic_nanos() - start) / 1'000'000; }

bool until(const std::function<bool()>& condition, int64_t ms = 10'000) {
  const int64_t start = clock::monotonic_nanos();
  while (!condition()) {
    if (since(start) > ms) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

std::optional<location::Fix> next_fix(int64_t ms = 10'000) {
  const int64_t start = clock::monotonic_nanos();
  while (since(start) < ms) {
    if (auto news = location::await(20); news.fix) return news.fix;
  }
  return std::nullopt;
}

bool told(Access expected, int64_t ms = 20'000) {
  return until([&] { return location::await(20).access == expected; }, ms);
}

}  // namespace

TEST(host_location_options) {
  CHECK(location::parse_options(nullptr).kind == Kind::kWindows);
  CHECK(location::parse_options("").kind == Kind::kWindows);
  CHECK(location::parse_options("denied").kind == Kind::kDenied);
  // What makes no sense is never Windows.
  for (const char* text : {"none", "Paris", "48.8", "91,0", "0,181", "1,2,-1", "1,2,3,4,5", "1,2x", "nan,2", "1,2 fail=x", "1,2 loin=3",
                           "fail=1", "1,2 0:3,4", "1,2 5:3,4 5:5,6", "1,2 unplug=-1", " "}) {
    CHECK(location::parse_options(text).kind == Kind::kNone);
  }
  const auto o = location::parse_options("48.8584,2.2945,5,35 10:48.8606,2.3376 fail=2 unplug=300 deny=400");
  CHECK(o.kind == Kind::kPlaces);
  CHECK_EQ(o.places.size(), size_t(2));
  CHECK_EQ(o.places[0].altitude, 35.0);
  CHECK_EQ(o.places[1].seconds, 10.0);
  CHECK_EQ(o.places[1].accuracy, 10.0);
  CHECK(std::isnan(o.places[1].altitude));
  CHECK_EQ(o.fail, 2);
  CHECK_EQ(o.unplug_ms, int64_t(300));
  CHECK_EQ(o.deny_ms, int64_t(400));
}

TEST(host_location_journey) {
  const auto places = location::parse_options("0,0 100:0,1 200:1,1").places;
  const auto start = location::place_at(places, 0);
  // A degree of the equator is 111195 m on this sphere.
  CHECK(std::abs(start.speed - 1111.95) < 0.01);
  CHECK(std::abs(start.bearing - 90) < 1e-9);
  CHECK_EQ(location::place_at(places, 25).longitude, 0.25);
  const auto north = location::place_at(places, 150);
  CHECK_EQ(north.latitude, 0.5);
  CHECK_EQ(north.longitude, 1.0);
  CHECK(std::abs(north.bearing) < 1e-9);
  const auto end = location::place_at(places, 500);
  CHECK_EQ(end.latitude, 1.0);
  CHECK_EQ(end.speed, 0.0);
  CHECK(std::isnan(end.bearing));
}

TEST(host_location_opens_with_the_first_request_and_closes_with_the_last) {
  use(kTower);
  CHECK(location::access() == Access::kAllowed);
  location::set_request({true, -1, false});
  CHECK(!next_fix(200));  // watching is not reading
  CHECK(!location::open());
  location::set_request(every(50));
  const auto fix = next_fix();
  CHECK(fix.has_value());
  CHECK(location::open());
  CHECK_EQ(fix->latitude, 48.8584);
  CHECK_EQ(fix->longitude, 2.2945);
  CHECK_EQ(fix->accuracy, 5.0);
  CHECK_EQ(fix->altitude, 35.0);
  CHECK(next_fix().has_value());
  location::set_request({});
  CHECK(until([] { return !location::open(); }));
  CHECK(!next_fix(200));
}

TEST(host_location_keeps_the_pace_asked) {
  use(kTower);
  location::set_request(every(300));
  const auto first = next_fix(), second = next_fix();
  CHECK(first && second);
  CHECK(second->when - first->when >= 299'000'000);
  // A faster request does not wait for the end of the slower one's interval.
  location::set_request(every(3'600'000));
  CHECK(!next_fix(200));
  const int64_t start = clock::monotonic_nanos();
  location::set_request(every(50));
  CHECK(next_fix().has_value());
  CHECK(since(start) < 5'000);
}

TEST(host_location_none_and_denied) {
  use("none");
  CHECK(location::access() == Access::kUnavailable);
  location::set_request(every(50));
  CHECK(!next_fix(200));
  use("denied");
  CHECK(location::access() == Access::kDenied);
  location::set_request(every(50));
  CHECK(!next_fix(200));
  CHECK(!location::open());
}

TEST(host_location_unplugged_then_refused) {
  use("48.8584,2.2945 unplug=200");
  CHECK(location::access() == Access::kAllowed);
  location::set_request(every(50));
  CHECK(next_fix().has_value());
  CHECK(told(Access::kUnavailable));
  CHECK(!location::open());
  CHECK(!next_fix(200));
  use("48.8584,2.2945 deny=200");
  CHECK(location::access() == Access::kAllowed);
  location::set_request(every(50));
  CHECK(next_fix().has_value());
  CHECK(told(Access::kDenied));
  CHECK(!location::open());
}

TEST(host_location_tells_a_watcher_when_the_answer_changes) {
  use("48.8584,2.2945 deny=100");
  CHECK(location::access() == Access::kAllowed);
  location::set_request(every(50));
  CHECK(next_fix().has_value());
  location::set_request({true, -1, false});  // nobody reads any more, the answer is still followed
  CHECK(told(Access::kDenied));
}

TEST(host_location_a_request_after_a_failure_does_not_wait) {
  use("48.8584,2.2945 fail=1");
  location::set_request(every(50));
  const int64_t start = clock::monotonic_nanos();
  // The first opening fails: alone, the next would come a second later.
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  location::set_request(every(60));
  CHECK(next_fix().has_value());
  CHECK(since(start) < 900);
  // Without a new request, it is tried again by itself.
  use("48.8584,2.2945 fail=1");
  location::set_request(every(50));
  CHECK(next_fix().has_value());
  CHECK_EQ(location::open(), true);
  use("none");
}
