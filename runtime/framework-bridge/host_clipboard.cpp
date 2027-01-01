// The PC's clipboard and the device's are one (bridge.h, HostClipboard): what ClipboardService asks the host.
// Nothing is read before an application that may read the clipboard asks for it.
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "framework-bridge/bridge.h"
#include "framework-bridge/input_dispatcher.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

std::mutex host_clipboard_lock;
std::optional<HostClipboard>& slot() {
  static auto* s = new std::optional<HostClipboard>;  // never destroyed
  return *s;
}

std::optional<HostClipboard> host_clipboard() {
  std::lock_guard<std::mutex> guard(host_clipboard_lock);
  return slot();
}

}  // namespace

void set_host_clipboard(HostClipboard clipboard) {
  std::lock_guard<std::mutex> guard(host_clipboard_lock);
  slot() = std::move(clipboard);
}

void host_clipboard_changed() {
  run_on_dispatcher([](Runtime& rt) {
    rt.call_static("Laa/host/services/ClipboardService;", "hostClipboardChanged", "()V", {});
  });
}

void register_host_clipboard(rt::NativeRegistry& r) {
  const char* service = "Laa/host/services/ClipboardService;";
  r.bind(service, "nativeHostFocused", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    const auto host = host_clipboard();
    return rt::ret_bool(!host || host->focused());
  });
  // 0 without a clipboard of the host.
  r.bind(service, "nativeHostSequence", "()I", [](Runtime&, NativeArgs&) -> uint64_t {
    const auto host = host_clipboard();
    return rt::ret_int(host ? int32_t(host->sequence()) : 0);
  });
  // The text, its HTML or null, then "" when it is a secret or null; null while another program keeps the clipboard.
  r.bind(service, "nativeReadHostClip", "()[Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    const auto host = host_clipboard();
    std::optional<HostClip> clip;
    if (host) rt.run_blocking([&] { clip = host->read(); });  // another program may hold the clipboard a moment
    if (!clip) return rt::ret_obj(kNull);
    const Handle out = rt.new_array("[Ljava/lang/String;", 3);
    rt::GlobalRef keep(rt, out);
    const auto put = [&](size_t i, const std::u16string& s) {
      const Handle h = rt.new_string(s);
      std::memcpy(rt.array(out, "String[]").data.data() + i * 4, &h, 4);
    };
    put(0, clip->text);
    if (!clip->html.empty()) put(1, clip->html);
    if (clip->sensitive) put(2, {});
    return rt::ret_obj(out);
  });
  // The clipboard's number after the change, 0 when the host refused it.
  r.bind(service, "nativeWriteHostClip", "(Ljava/lang/String;Ljava/lang/String;Z)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto host = host_clipboard();
    if (!host) return 0;
    HostClip clip;
    if (a.h(0) != kNull) clip.text = rt.string_value(a.h(0));
    if (a.h(1) != kNull) clip.html = rt.string_value(a.h(1));
    clip.sensitive = a.i32(2) != 0;
    uint32_t sequence = 0;
    rt.run_blocking([&] { sequence = host->write(clip); });
    return rt::ret_int(int32_t(sequence));
  });
}

}  // namespace aa::bridge
