// The PC's input method writes in the applications' editors (bridge.h, commit_text): what InputMethodService tells it of
// the focused editor. The text itself goes through the input dispatcher, in the order of the keys.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

#include "framework-bridge/bridge.h"
#include "framework-bridge/input_dispatcher.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::NativeArgs;
using rt::Runtime;

struct Followed {
  std::mutex lock;
  std::function<void(const HostEditor&)> changed;
  HostEditor editor;
};

Followed& followed() {
  static auto* f = new Followed;  // never destroyed
  return *f;
}

}  // namespace

void set_host_input_method(std::function<void(const HostEditor& editor)> changed) {
  Followed& f = followed();
  std::lock_guard<std::mutex> guard(f.lock);
  f.changed = std::move(changed);
}

void register_host_input_method(rt::NativeRegistry& r) {
  const char* service = "Laa/host/services/InputMethodService;";
  r.bind(service, "nativeEditorChanged", "(ZZ)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    Followed& f = followed();
    std::lock_guard<std::mutex> guard(f.lock);
    f.editor = {a.i32(0) != 0, a.i32(1) != 0, f.editor.turn + 1, {}, {}};
    if (f.changed) f.changed(f.editor);
    return 0;
  });
  r.bind(service, "nativeFollowsCaret", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    Followed& f = followed();
    std::lock_guard<std::mutex> guard(f.lock);
    return rt::ret_bool(f.changed != nullptr);
  });
  r.bind(service, "nativeCaretMoved", "([F)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto& bytes = rt.array(a.h(0), "float[]").data;
    std::vector<HostEditor::Area> areas(bytes.size() / sizeof(HostEditor::Area));
    if (areas.empty()) return 0;
    std::memcpy(areas.data(), bytes.data(), areas.size() * sizeof(HostEditor::Area));
    Followed& f = followed();
    std::lock_guard<std::mutex> guard(f.lock);
    f.editor.caret = areas.front();
    f.editor.composed.assign(areas.begin() + 1, areas.end());
    if (f.changed) f.changed(f.editor);
    return 0;
  });
  r.bind(service, "nativeTextDone", "(I)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    input_method_text_done(uint32_t(a.i32(0)));
    return 0;
  });
}

}  // namespace aa::bridge
