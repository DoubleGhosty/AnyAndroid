// aa.host.HostHello: Windows Hello (host_hello.h), for the "auth" service of the device and what depends on its credential.
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "common/log.h"
#include "framework-bridge/host_hello.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using hello::Verification;
using rt::NativeArgs;
using rt::Runtime;

// The requests by their number, until the call that waits for one returns.
struct Requests {
  std::mutex lock;
  std::map<int32_t, std::shared_ptr<Verification>> all;
  int32_t last = 0;
};
Requests& requests() {
  static auto* r = new Requests();  // never destroyed: a thread may ask at the very end
  return *r;
}

std::shared_ptr<Verification> request(int32_t number) {
  Requests& r = requests();
  std::lock_guard<std::mutex> guard(r.lock);
  const auto it = r.all.find(number);
  return it == r.all.end() ? nullptr : it->second;
}

}  // namespace

void register_framework_hello(rt::NativeRegistry& r) {
  const char* host = "Laa/host/HostHello;";
  r.bind(host, "nativeExists", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(hello::exists()); });
  r.bind(host, "nativeConfigured", "()Z", [](Runtime& rt, NativeArgs&) -> uint64_t {
    bool configured = false;
    rt.run_blocking([&] { configured = hello::configured(); });
    return rt::ret_int(configured);
  });
  // The number of the request, from 1, or 0: nothing was asked.
  r.bind(host, "nativeStart", "(Ljava/lang/String;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const std::string message = rt.string_utf8(a.h(0));
    std::string why;
    std::shared_ptr<Verification> started;
    rt.run_blocking([&] { started = hello::start(message, why); });
    if (!started) {
      aa::log::warn("hello", why);
      return rt::ret_int(0);
    }
    Requests& all = requests();
    std::lock_guard<std::mutex> guard(all.lock);
    all.all[++all.last] = std::move(started);
    return rt::ret_int(all.last);
  });
  // A hello::Result; called once.
  r.bind(host, "nativeWait", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t number = a.i32(0);
    hello::Result result = hello::Result::kFailed;
    if (const auto one = request(number)) {
      rt.run_blocking([&] { result = one->wait(); });
      Requests& all = requests();
      std::lock_guard<std::mutex> guard(all.lock);
      all.all.erase(number);
    }
    return rt::ret_int(int32_t(result));
  });
  r.bind(host, "nativeCancel", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (const auto one = request(a.i32(0))) rt.run_blocking([&] { one->cancel(); });
    return 0;
  });
}

}  // namespace aa::bridge
