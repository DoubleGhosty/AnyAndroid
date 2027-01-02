// aa.host.HostRecognizers: the recognizers of the PC (host_recognizers.h), for the recognition service of the device and the
// package manager.
#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/host_recognizers.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using recognizers::Session;
using rt::Handle;
using rt::NativeArgs;
using rt::Runtime;

// A session by its number. Each call holds the one it uses: nativeRelease can come from another thread meanwhile.
struct Sessions {
  std::mutex lock;
  std::map<int32_t, std::shared_ptr<Session>> all;
  int32_t last = 0;
};
Sessions& sessions() {
  static auto* s = new Sessions();  // never destroyed: a thread may ask at the very end
  return *s;
}

std::shared_ptr<Session> session(int32_t number) {
  Sessions& s = sessions();
  std::lock_guard<std::mutex> guard(s.lock);
  const auto it = s.all.find(number);
  return it == s.all.end() ? nullptr : it->second;
}

void put(Runtime& rt, Handle array, size_t index, Handle value) {
  std::memcpy(rt.array(array, "out").data.data() + index * sizeof value, &value, sizeof value);
}

}  // namespace

void register_framework_recognizers(rt::NativeRegistry& r) {
  const char* host = "Laa/host/HostRecognizers;";
  r.bind(host, "nativeList", "()[Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    std::vector<recognizers::Language> found;
    rt.run_blocking([&] { found = recognizers::languages(); });
    std::vector<std::string> flat;
    for (const auto& l : found) {
      flat.push_back(l.tag);
      flat.emplace_back(l.is_default ? "1" : "0");
    }
    return rt::ret_obj(string_array(rt, flat));
  });
  // (language, sample rate, hypotheses, most results, out): the number of the session, from 1, or a recognizers::Start, and
  // out[0] why.
  r.bind(host, "nativeStart", "(Ljava/lang/String;IZI[Ljava/lang/Object;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    recognizers::Request request;
    request.language = rt.string_utf8(a.h(0));
    request.sample_rate = a.i32(1);
    request.hypotheses = a.i32(2) != 0;
    request.max_results = a.i32(3);
    recognizers::Started started;
    rt.run_blocking([&] { started = recognizers::start(request); });
    if (!started.session) {
      if (!started.why.empty()) put(rt, a.h(4), 0, rt.new_string_utf8(started.why));
      return rt::ret_int(int32_t(started.status));
    }
    Sessions& s = sessions();
    std::lock_guard<std::mutex> guard(s.lock);
    s.all[++s.last] = std::move(started.session);
    return rt::ret_int(s.last);
  });
  r.bind(host, "nativeWrite", "(I[SI)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto one = session(a.i32(0));
    const auto& data = rt.array(a.h(1), "short[]").data;
    std::vector<int16_t> samples(std::min(size_t(std::max(a.i32(2), 0)), data.size() / sizeof(int16_t)));
    if (!one || samples.empty()) return 0;
    std::memcpy(samples.data(), data.data(), samples.size() * sizeof samples[0]);
    rt.run_blocking([&] { one->write(samples.data(), samples.size()); });
    return 0;
  });
  r.bind(host, "nativeEnd", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (const auto one = session(a.i32(0))) rt.run_blocking([&] { one->end(); });
    return 0;
  });
  r.bind(host, "nativeCancel", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (const auto one = session(a.i32(0))) rt.run_blocking([&] { one->cancel(); });
    return 0;
  });
  // (number, milliseconds, out): a recognizers::Kind; out[0] the texts, out[1] their confidences, out[2] why it failed.
  r.bind(host, "nativeNext", "(II[Ljava/lang/Object;)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto one = session(a.i32(0));
    if (!one) return rt::ret_int(0);
    const int32_t timeout = std::max(a.i32(1), 0);
    const Handle out = a.h(2);
    recognizers::Event event;
    rt.run_blocking([&] { event = one->next(timeout); });
    if (!event.texts.empty()) {
      put(rt, out, 0, string_array(rt, event.texts));
      const Handle confidences = rt.new_array("[F", int32_t(event.confidences.size()));
      std::memcpy(rt.array(confidences, "float[]").data.data(), event.confidences.data(),
                  event.confidences.size() * sizeof event.confidences[0]);
      put(rt, out, 1, confidences);
    }
    if (!event.why.empty()) put(rt, out, 2, rt.new_string_utf8(event.why));
    return rt::ret_int(int32_t(event.kind));
  });
  r.bind(host, "nativeRelease", "(I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::shared_ptr<Session> one;
    {
      Sessions& s = sessions();
      std::lock_guard<std::mutex> guard(s.lock);
      const auto it = s.all.find(a.i32(0));
      if (it == s.all.end()) return 0;
      one = std::move(it->second);
      s.all.erase(it);
    }
    rt.run_blocking([&] {
      one->cancel();
      one.reset();  // waits for the thread of the recognizer
    });
    return 0;
  });
}

}  // namespace aa::bridge
