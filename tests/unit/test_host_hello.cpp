// Windows Hello (framework-bridge/host_hello.h) by its simulated answers: what AA_HOST_HELLO takes, one answer for each
// request, the cancellation, and that nothing but "ok" is ever a success. Windows is never asked anything here.
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "framework-bridge/host_hello.h"
#include "test.h"

namespace hello = aa::bridge::hello;
using hello::Result;
using Mode = hello::Options::Mode;

namespace {

void use(const char* text) { hello::configure(hello::parse_options(text)); }

Result ask() {
  std::string why;
  const auto one = hello::start("titre\nsous-titre", why);
  CHECK(one ? why.empty() : !why.empty());
  return one ? one->wait() : Result::kFailed;
}

}  // namespace

TEST(host_hello_options) {
  CHECK(hello::parse_options(nullptr).mode == Mode::kWindows);
  CHECK(hello::parse_options("").mode == Mode::kWindows);
  for (const char* text : {"none", "x", "OK", "ok,", ",ok", "ok,,ok", "ok@", "ok@-1", "ok@1s", "ok@99999999999", "ok ", "@5", "ok@5@5", "ok,none"}) {
    const auto o = hello::parse_options(text);
    CHECK(o.mode == Mode::kNone && o.answers.empty());
  }
  const auto o = hello::parse_options("refus,ok@200,annule,epuise@0,occupe");
  CHECK(o.mode == Mode::kSimulated);
  CHECK_EQ(o.answers.size(), size_t(5));
  CHECK(o.answers[0].result == Result::kFailed && o.answers[1].result == Result::kVerified);
  CHECK(o.answers[2].result == Result::kCanceled && o.answers[3].result == Result::kRetriesExhausted);
  CHECK(o.answers[4].result == Result::kBusy);
  CHECK(o.answers[0].delay.count() == 0 && o.answers[1].delay.count() == 200);
}

TEST(host_hello_none_and_without_a_window) {
  use("none");
  CHECK(!hello::exists() && !hello::configured());
  CHECK(ask() == Result::kFailed);
  // Windows' own, for a process without a window: never asked, not even whether it is set up.
  use("");
  hello::set_owner_window(nullptr);
  CHECK(!hello::exists() && !hello::configured());
  CHECK(ask() == Result::kFailed);
  hello::set_owner_window([]() -> void* { return nullptr; });
  CHECK(ask() == Result::kFailed);
  hello::set_owner_window(nullptr);
  use("none");
}

TEST(host_hello_one_answer_for_each_request) {
  use("refus,ok,annule,epuise,occupe");
  CHECK(hello::exists() && hello::configured());
  CHECK(ask() == Result::kFailed);
  CHECK(ask() == Result::kVerified);
  CHECK(ask() == Result::kCanceled);
  CHECK(ask() == Result::kRetriesExhausted);
  CHECK(ask() == Result::kBusy);
  for (int i = 0; i < 3; i++) CHECK(ask() == Result::kFailed);  // used up
  CHECK(hello::configured());
  use("none");
}

TEST(host_hello_canceled_is_never_a_success) {
  use("ok@60000,ok");
  std::string why;
  const std::shared_ptr<hello::Verification> late = hello::start("a", why);
  CHECK(late != nullptr);
  const auto since = std::chrono::steady_clock::now();
  std::thread other([late] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    late->cancel();
  });
  CHECK(late->wait() == Result::kCanceled);
  other.join();
  CHECK(std::chrono::steady_clock::now() - since < std::chrono::seconds(30));
  // Canceled before it is waited for, with its success already there.
  const auto early = hello::start("b", why);
  CHECK(early != nullptr);
  early->cancel();
  CHECK(early->wait() == Result::kCanceled);
  use("none");
}
