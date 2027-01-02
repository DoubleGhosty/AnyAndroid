// aa.host.HostVoices: the voices of the PC (host_voices.h), for the speech engine of the device and the package manager.
#include <atomic>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/host_voices.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::NativeArgs;
using rt::Runtime;

// The engine says one text at a time and numbers them: what stops one has stopped those before it.
std::atomic<int32_t> g_cancelled{0};

void put(Runtime& rt, Handle array, size_t index, Handle value) {
  std::memcpy(rt.array(array, "out").data.data() + index * sizeof value, &value, sizeof value);
}

}  // namespace

void register_framework_voices(rt::NativeRegistry& r) {
  const char* host = "Laa/host/HostVoices;";
  r.bind(host, "nativeList", "()[Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    std::vector<voices::Voice> found;
    rt.run_blocking([&] { found = voices::list(); });
    std::vector<std::string> flat;
    for (const auto& v : found) {
      for (const std::string& field : {v.id, v.name, v.language, std::string(v.female ? "1" : "0"), std::string(v.is_default ? "1" : "0")}) {
        flat.push_back(field);
      }
    }
    return rt::ret_obj(string_array(rt, flat));
  });
  // (number, text, voice, rate, pitch, out): the status; out[0] the WAV file, out[1] the words (start in units of 100 ns,
  // first, end), or out[2] why it failed.
  r.bind(host, "nativeSynthesize", "(ILjava/lang/String;Ljava/lang/String;DD[Ljava/lang/Object;)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const int32_t number = a.i32(0);
           voices::Request request;
           request.text = rt.string_value(a.h(1));
           request.voice = rt.string_utf8(a.h(2));
           request.rate = a.f64(3);
           request.pitch = a.f64(5);
           const Handle out = a.h(7);
           voices::Speech speech;
           rt.run_blocking([&] {
             speech = voices::synthesize(request, [&] { return g_cancelled.load() >= number || rt.shutting_down(); });
           });
           if (speech.wav.size() > size_t(std::numeric_limits<int32_t>::max())) {
             speech = {};
             speech.why = "trop long";
           }
           if (speech.status == voices::Status::kDone) {
             const Handle wav = rt.new_array("[B", int32_t(speech.wav.size()));
             if (!speech.wav.empty()) std::memcpy(rt.array(wav, "byte[]").data.data(), speech.wav.data(), speech.wav.size());
             put(rt, out, 0, wav);
             std::vector<int64_t> words;
             for (const auto& w : speech.words) words.insert(words.end(), {w.start, w.first, w.end});
             const Handle array = rt.new_array("[J", int32_t(words.size()));
             if (!words.empty()) std::memcpy(rt.array(array, "long[]").data.data(), words.data(), words.size() * sizeof words[0]);
             put(rt, out, 1, array);
           } else if (!speech.why.empty()) {
             put(rt, out, 2, rt.new_string_utf8(speech.why));
           }
           return rt::ret_int(int32_t(speech.status));
         });
  r.bind(host, "nativeCancel", "(I)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    const int32_t number = a.i32(0);
    int32_t before = g_cancelled.load();
    while (before < number && !g_cancelled.compare_exchange_weak(before, number)) {
    }
    return 0;
  });
}

}  // namespace aa::bridge
