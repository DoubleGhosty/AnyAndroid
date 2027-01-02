#include "headless/input_script.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include "common/text.h"
#include "framework-bridge/input_routing.h"

namespace aa::backend {

namespace {

constexpr uint64_t kMaxFrames = 1'000'000;
constexpr uint64_t kMaxSleepMs = 3'600'000;
constexpr uint64_t kSwipeMs = 300;       // InputShellCommand.sendSwipe
constexpr double kSwipeEventHz = 120;  // SWIPE_EVENT_HZ_DEFAULT
constexpr uint64_t kDragPressMs = 1000;  // more than ViewConfiguration.getLongPressTimeout
// What `quit` waits, at most, for the events sent to be finished.
constexpr int64_t kQuitIdleTimeoutMs = 10'000;

std::vector<std::string_view> words(std::string_view s) {
  std::vector<std::string_view> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    size_t start = i;
    while (i < s.size() && s[i] != ' ' && s[i] != '\t') i++;
    if (i > start) out.push_back(s.substr(start, i - start));
  }
  return out;
}

std::optional<uint64_t> parse_count(std::string_view s, uint64_t max) {
  uint64_t v = 0;
  auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (ec != std::errc() || end != s.data() + s.size() || v > max) return std::nullopt;
  return v;
}

std::optional<float> parse_coordinate(std::string_view s) {
  float v = 0;
  auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (ec != std::errc() || end != s.data() + s.size()) return std::nullopt;
  return v;
}

bool all_digits(std::string_view s) {
  if (s.empty()) return false;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

// "key" and "keys": a KEYCODE_ label or a code.
std::optional<int32_t> parse_key(std::string_view s) {
  if (!all_digits(s)) {
    const std::optional<int32_t> code = bridge::key_code_from_label(s);
    return code && *code != 0 ? code : std::nullopt;  // KEYCODE_UNKNOWN
  }
  const auto n = parse_count(s, 100000);
  if (!n || *n == 0 || bridge::key_code_label(int32_t(*n)) == std::to_string(*n)) return std::nullopt;
  return int32_t(*n);
}

// The modifiers of "keys": their key and the META_* bits it sets.
struct Modifier {
  std::string_view name;
  int32_t key_code, meta_state;
};
constexpr Modifier kModifiers[] = {{"SHIFT", 59, 0x41}, {"CTRL", 113, 0x3000}, {"ALT", 57, 0x12}, {"ALTGR", 58, 0x22}};

// One step, without its surrounding spaces; "" when valid.
std::string parse_step(std::string_view step, int32_t width, int32_t height, InputStep& out) {
  std::vector<std::string_view> w = words(step);
  std::string_view command = w[0];
  auto expect_args = [&](size_t n) { return w.size() == n + 1; };
  if (command == "after-frames") {
    if (!expect_args(1)) return "attendu « after-frames N »";
    auto n = parse_count(w[1], kMaxFrames);
    if (!n) return "nombre d'images invalide : " + std::string(w[1]);
    out.kind = InputStep::Kind::kAfterFrames;
    out.count = *n;
  } else if (command == "tap") {
    if (!expect_args(2)) return "attendu « tap X Y »";
    auto x = parse_coordinate(w[1]), y = parse_coordinate(w[2]);
    if (!x || !y) return "coordonnées invalides";
    if (*x < 0 || *y < 0 || *x >= float(width) || *y >= float(height)) {
      return "point hors de l'écran (" + std::to_string(width) + "x" + std::to_string(height) + ")";
    }
    out.kind = InputStep::Kind::kTap;
    out.x = *x;
    out.y = *y;
  } else if (command == "press") {
    if (!expect_args(3)) return "attendu « press X Y MS »";
    auto x = parse_coordinate(w[1]), y = parse_coordinate(w[2]);
    if (!x || !y) return "coordonnées invalides";
    if (*x < 0 || *y < 0 || *x >= float(width) || *y >= float(height)) {
      return "point hors de l'écran (" + std::to_string(width) + "x" + std::to_string(height) + ")";
    }
    auto n = parse_count(w[3], kMaxSleepMs);
    if (!n) return "durée invalide : " + std::string(w[3]);
    out.kind = InputStep::Kind::kPress;
    out.x = *x;
    out.y = *y;
    out.count = *n;
  } else if (command == "swipe" || command == "drag") {
    if (!expect_args(4) && !expect_args(5)) return "attendu « " + std::string(command) + " X1 Y1 X2 Y2 [MS] »";
    float at[4] = {};
    for (size_t i = 0; i < 4; i++) {
      auto v = parse_coordinate(w[i + 1]);
      if (!v) return "coordonnées invalides";
      if (*v < 0 || *v >= float(i % 2 ? height : width)) {
        return "point hors de l'écran (" + std::to_string(width) + "x" + std::to_string(height) + ")";
      }
      at[i] = *v;
    }
    auto n = expect_args(5) ? parse_count(w[5], kMaxSleepMs) : std::optional<uint64_t>(kSwipeMs);
    if (!n) return "durée invalide : " + std::string(w[5]);
    out.kind = command == "drag" ? InputStep::Kind::kDrag : InputStep::Kind::kSwipe;
    out.x = at[0], out.y = at[1], out.to_x = at[2], out.to_y = at[3];
    out.count = *n;
  } else if (command == "pinch" || command == "mouse" || command == "wheel" || command == "zoom") {
    const bool pinch = command == "pinch", mouse = command == "mouse", wheel = command == "wheel";
    const size_t given = w.size() - 1;
    if (pinch && given != 4 && given != 5) return "attendu « pinch X Y DE À [MS] »";
    if (mouse && given != 2 && given != 3) return "attendu « mouse X Y [left|right|middle[+…]] »";
    if (wheel && given != 3 && given != 4) return "attendu « wheel X Y CRANS [HORIZONTAL] »";
    if (command == "zoom" && given != 3) return "attendu « zoom X Y ÉCHELLE »";
    auto x = parse_coordinate(w[1]), y = parse_coordinate(w[2]);
    if (!x || !y) return "coordonnées invalides";
    if (*x < 0 || *y < 0 || *x >= float(width) || *y >= float(height)) {
      return "point hors de l'écran (" + std::to_string(width) + "x" + std::to_string(height) + ")";
    }
    out.x = *x;
    out.y = *y;
    if (mouse) {
      out.kind = InputStep::Kind::kMouse;
      std::string_view held = given == 3 ? w[3] : std::string_view();
      while (!held.empty()) {
        const size_t plus = held.find('+');
        const std::string_view name = held.substr(0, plus);
        const int32_t button = name == "left" ? 1 : name == "right" ? 2 : name == "middle" ? 4 : 0;
        if (button == 0) return "bouton inconnu : " + std::string(name) + " (attendu left, right ou middle)";
        out.buttons |= button;
        held = plus == std::string_view::npos ? std::string_view() : held.substr(plus + 1);
      }
      return {};
    }
    auto first = parse_coordinate(w[3]);
    auto second = pinch || given == 4 ? parse_coordinate(w[4]) : std::optional<float>(0.0f);
    if (!first || !second) return "valeur invalide";
    if (pinch) {
      if (*first <= 0 || *second <= 0) return "écart entre les doigts invalide";
      auto n = given == 5 ? parse_count(w[5], kMaxSleepMs) : std::optional<uint64_t>(kSwipeMs);
      if (!n) return "durée invalide : " + std::string(w[5]);
      out.kind = InputStep::Kind::kPinch;
      out.to_x = *first;
      out.to_y = *second;
      out.count = *n;
    } else if (wheel) {
      out.kind = InputStep::Kind::kWheel;
      out.to_y = *first;
      out.to_x = *second;
    } else {
      if (*first <= 0) return "échelle invalide : " + std::string(w[3]);
      out.kind = InputStep::Kind::kZoom;
      out.to_x = *first;
    }
  } else if (command == "mouse-leave") {
    if (!expect_args(0)) return "« mouse-leave » ne prend pas d'argument";
    out.kind = InputStep::Kind::kMouseLeave;
  } else if (command == "key") {
    if (!expect_args(1)) return "attendu « key NOM » ou « key CODE »";
    const std::optional<int32_t> code = parse_key(w[1]);
    if (!code) return "touche inconnue : " + std::string(w[1]);
    out.kind = InputStep::Kind::kKey;
    out.key_code = *code;
  } else if (command == "keys") {
    if (!expect_args(1) && !expect_args(2)) return "attendu « keys [MODIFICATEUR+…]NOM [MS] »";
    std::string_view name = w[1];
    for (size_t plus; (plus = name.find('+')) != std::string_view::npos; name.remove_prefix(plus + 1)) {
      const auto* m = std::find_if(std::begin(kModifiers), std::end(kModifiers),
                                   [&](const Modifier& k) { return k.name == name.substr(0, plus); });
      if (m == std::end(kModifiers)) {
        return "modificateur inconnu : " + std::string(name.substr(0, plus)) + " (attendu SHIFT, CTRL, ALT ou ALTGR)";
      }
      out.modifiers.push_back(m->key_code);
    }
    const std::optional<int32_t> code = parse_key(name);
    if (!code) return "touche inconnue : " + std::string(name);
    const auto n = expect_args(2) ? parse_count(w[2], kMaxSleepMs) : std::optional<uint64_t>(0);
    if (!n) return "durée invalide : " + std::string(w[2]);
    out.kind = InputStep::Kind::kKeys;
    out.key_code = *code;
    out.count = *n;
  } else if (command == "keyboard") {
    if (w.size() < 2) return "attendu « keyboard FICHIER »";
    const std::string_view file = step.substr(size_t(w[1].data() - step.data()));
    std::ifstream in(std::filesystem::path(std::u8string(file.begin(), file.end())), std::ios::binary);
    if (!in) return "fichier illisible : " + std::string(file);
    out.kind = InputStep::Kind::kKeyboard;
    out.layout.assign(std::istreambuf_iterator<char>(in), {});
  } else if (command == "copy-file" || command == "copy-image") {
    if (w.size() < 2) return "attendu « " + std::string(command) + " FICHIER »";
    const std::string_view file = step.substr(size_t(w[1].data() - step.data()));
    bridge::HostClipFile copied;
    copied.path = std::filesystem::path(std::u8string(file.begin(), file.end()));
    std::ifstream in(copied.path, std::ios::binary);
    if (!in) return "fichier illisible : " + std::string(file);
    copied.name = copied.path.filename().u16string();
    if (command == "copy-image") {
      copied = {u"image.png", "image/png", {}, std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {})};
    }
    out.kind = InputStep::Kind::kCopy;
    out.files.push_back(std::move(copied));
  } else if (command == "compose") {
    out.kind = InputStep::Kind::kCompose;
    std::u16string marked = text::utf8_to_utf16(step.substr(std::min(step.size(), command.size() + 1)));
    std::optional<int32_t> caret, start, end;
    for (char16_t c : marked) {
      const int32_t at = int32_t(out.text.size());
      if (c == u'^' && !caret) {
        caret = at;
      } else if (c == u'[' && !start) {
        start = at;
      } else if (c == u']' && start && !end) {
        end = at;
      } else {
        out.text.push_back(c);
      }
    }
    if (start && !end) return "« [ » sans « ] »";
    out.caret = caret.value_or(int32_t(out.text.size()));
    out.target_start = start.value_or(0);
    out.target_end = end.value_or(0);
  } else if (command == "text" || command == "commit" || command == "copy") {
    std::string_view rest = step.substr(command.size());
    if (rest.empty() || (rest[0] != ' ' && rest[0] != '\t') || rest.find_first_not_of(" \t") == std::string_view::npos) {
      return "attendu « " + std::string(command) + " <caractères> »";
    }
    out.kind = command == "copy"   ? InputStep::Kind::kCopy
               : command == "commit" ? InputStep::Kind::kCommit
                                     : InputStep::Kind::kText;
    out.text = text::utf8_to_utf16(rest.substr(1));
  } else if (command == "drop-file") {
    if (w.size() < 4) return "attendu « drop-file X Y FICHIER »";
    auto x = parse_coordinate(w[1]), y = parse_coordinate(w[2]);
    if (!x || !y) return "coordonnées invalides";
    const std::string_view file = step.substr(size_t(w[3].data() - step.data()));
    bridge::HostClipFile dropped;
    dropped.path = std::filesystem::path(std::u8string(file.begin(), file.end()));
    std::error_code ec;
    if (!std::filesystem::is_regular_file(dropped.path, ec)) return "fichier illisible : " + std::string(file);
    dropped.name = dropped.path.filename().u16string();
    out.kind = InputStep::Kind::kDropFile;
    out.x = *x, out.y = *y;
    out.files.push_back(std::move(dropped));
  } else if (command == "wait-copy") {
    if (!expect_args(1)) return "attendu « wait-copy MS »";
    auto n = parse_count(w[1], kMaxSleepMs);
    if (!n) return "durée invalide : " + std::string(w[1]);
    out.kind = InputStep::Kind::kWaitCopy;
    out.count = *n;
  } else if (command == "sleep") {
    if (!expect_args(1)) return "attendu « sleep MS »";
    auto n = parse_count(w[1], kMaxSleepMs);
    if (!n) return "durée invalide : " + std::string(w[1]);
    out.kind = InputStep::Kind::kSleep;
    out.count = *n;
  } else if (command == "settle") {
    if (!expect_args(1)) return "attendu « settle MS »";
    auto n = parse_count(w[1], kMaxSleepMs);
    if (!n) return "durée invalide : " + std::string(w[1]);
    out.kind = InputStep::Kind::kSettle;
    out.count = *n;
  } else if (command == "wait-pixel") {
    if (!expect_args(4)) return "attendu « wait-pixel X Y #RRGGBB MS »";
    auto x = parse_count(w[1], uint64_t(width) - 1), y = parse_count(w[2], uint64_t(height) - 1);
    if (!x || !y) {
      return "point invalide ou hors de l'écran (" + std::to_string(width) + "x" + std::to_string(height) + ")";
    }
    uint32_t rgb = 0;
    const char* last = w[3].data() + w[3].size();
    bool color = w[3].size() == 7 && w[3][0] == '#';
    if (color) {
      auto [end, ec] = std::from_chars(w[3].data() + 1, last, rgb, 16);
      color = ec == std::errc() && end == last;
    }
    if (!color) return "couleur invalide : " + std::string(w[3]) + " (attendu #RRGGBB)";
    auto n = parse_count(w[4], kMaxSleepMs);
    if (!n) return "durée invalide : " + std::string(w[4]);
    out.kind = InputStep::Kind::kWaitPixel;
    out.x = float(*x);
    out.y = float(*y);
    out.rgb = rgb;
    out.count = *n;
  } else if (command == "rotate") {
    if (!expect_args(1)) return "attendu « rotate DEGRÉS »";
    if (w[1] != "0" && w[1] != "90" && w[1] != "180" && w[1] != "270") {
      return "angle invalide : " + std::string(w[1]) + " (attendu 0, 90, 180 ou 270)";
    }
    out.kind = InputStep::Kind::kRotate;
    out.count = uint64_t(std::stoi(std::string(w[1])) / 90);
  } else if (command == "quit") {
    if (!expect_args(0)) return "« quit » ne prend pas d'argument";
    out.kind = InputStep::Kind::kQuit;
  } else {
    return "étape inconnue « " + std::string(command) +
           " » (attendu after-frames, tap, press, swipe, drag, key, keys, keyboard, copy, copy-file, copy-image, drop-file, wait-copy, text, pinch, mouse, mouse-leave, wheel, zoom, sleep, settle, wait-pixel, rotate ou quit)";
  }
  return {};
}

// InputShellCommand.sendSwipe: at most 120 moves a second, each where the finger is by then.
void send_swipe(const InputStep& s, uint64_t press_ms) {
  using Clock = std::chrono::steady_clock;
  using Millis = std::chrono::duration<double, std::milli>;
  const double duration = double(s.count);
  bridge::inject_touch(bridge::TouchAction::kDown, s.x, s.y);
  std::this_thread::sleep_for(std::chrono::milliseconds(press_ms));
  const Clock::time_point down = Clock::now();
  for (int moves = 1;; moves++) {
    const double next = moves * 1000.0 / kSwipeEventHz;
    if (std::max(next, Millis(Clock::now() - down).count()) >= duration) break;
    std::this_thread::sleep_until(down + std::chrono::duration_cast<Clock::duration>(Millis(next)));
    const float part = float(std::min(1.0, Millis(Clock::now() - down).count() / duration));
    bridge::inject_touch(bridge::TouchAction::kMove, s.x + (s.to_x - s.x) * part, s.y + (s.to_y - s.y) * part);
  }
  std::this_thread::sleep_until(down + std::chrono::milliseconds(s.count));
  bridge::inject_touch(bridge::TouchAction::kUp, s.to_x, s.to_y);
}

// Two fingers down one after the other, moved together, then up one after the other.
void send_pinch(const InputStep& s) {
  using Clock = std::chrono::steady_clock;
  const auto at = [&s](float apart) {
    return std::vector<bridge::TouchPointer>{{0, s.x - apart / 2, s.y}, {1, s.x + apart / 2, s.y}};
  };
  constexpr int32_t kSecond = 1 << 8;  // ACTION_POINTER_INDEX_SHIFT
  const Clock::time_point down = Clock::now();
  bridge::inject_fingers(0, {at(s.to_x)[0]});
  bridge::inject_fingers(5 | kSecond, at(s.to_x));
  constexpr int kMoves = 20;
  for (int i = 1; i <= kMoves; i++) {
    std::this_thread::sleep_until(down + std::chrono::milliseconds(s.count * uint64_t(i) / kMoves));
    bridge::inject_fingers(2, at(s.to_x + (s.to_y - s.to_x) * float(i) / float(kMoves)));
  }
  bridge::inject_fingers(6 | kSecond, at(s.to_y));
  bridge::inject_fingers(1, {at(s.to_y)[0]});
}

// As the PC's keyboard does it: the modifiers go down one after the other, and up in the other order.
void send_keys(const InputStep& s) {
  int32_t meta = 0;
  const auto bits = [](int32_t key_code) {
    for (const Modifier& m : kModifiers) {
      if (m.key_code == key_code) return m.meta_state;
    }
    return 0;
  };
  for (const int32_t m : s.modifiers) bridge::inject_host_key(m, 0, true, meta |= bits(m));
  bridge::inject_host_key(s.key_code, 0, true, meta);
  std::this_thread::sleep_for(std::chrono::milliseconds(s.count));
  bridge::inject_host_key(s.key_code, 0, false, meta);
  for (auto m = s.modifiers.rbegin(); m != s.modifiers.rend(); ++m) bridge::inject_host_key(*m, 0, false, meta &= ~bits(*m));
}

struct ScriptClipboard {
  std::mutex lock;
  bridge::HostClip clip;
  uint32_t sequence = 1;
  bool from_application = false;  // who copied last
  std::condition_variable copied;
};
ScriptClipboard& script_clipboard() {
  static auto* c = new ScriptClipboard;  // never destroyed: services may outlive main
  return *c;
}

}  // namespace

void share_script_clipboard(std::function<void(const bridge::HostClip& clip)> written) {
  bridge::HostClipboard host;
  host.focused = [] { return true; };
  host.sequence = [] {
    ScriptClipboard& c = script_clipboard();
    std::lock_guard<std::mutex> guard(c.lock);
    return c.sequence;
  };
  host.read = []() -> std::optional<bridge::HostClip> {
    ScriptClipboard& c = script_clipboard();
    std::lock_guard<std::mutex> guard(c.lock);
    return c.clip;
  };
  host.write = [written = std::move(written)](const bridge::HostClip& clip) {
    written(clip);
    ScriptClipboard& c = script_clipboard();
    std::lock_guard<std::mutex> guard(c.lock);
    c.clip = clip;
    c.from_application = true;
    c.copied.notify_all();
    return ++c.sequence;
  };
  bridge::set_host_clipboard(std::move(host));
}

std::optional<std::vector<InputStep>> parse_input_script(std::string_view script, int32_t width, int32_t height,
                                                         std::string* error) {
  std::vector<InputStep> steps;
  int32_t rotation = 0;  // taps after a rotate are in the rotated display's pixels
  size_t index = 0;
  size_t start = 0;
  while (start <= script.size()) {
    size_t end = script.find_first_of(";\n", start);
    if (end == std::string_view::npos) end = script.size();
    std::string_view raw = script.substr(start, end - start);
    size_t first = raw.find_first_not_of(" \t\r\n");
    if (first != std::string_view::npos) {
      size_t last = raw.find_last_not_of(" \t\r\n");
      std::string_view step = raw.substr(first, last - first + 1);
      index++;
      InputStep s;
      std::string why = parse_step(step, (rotation & 1) ? height : width, (rotation & 1) ? width : height, s);
      if (why.empty() && s.kind == InputStep::Kind::kRotate) rotation = int32_t(s.count);
      if (!why.empty()) {
        *error = "script d'entrée, étape " + std::to_string(index) + " « " + std::string(step) + " » : " + why;
        return std::nullopt;
      }
      steps.push_back(std::move(s));
    }
    start = end + 1;
  }
  if (steps.empty()) {
    *error = "script d'entrée vide";
    return std::nullopt;
  }
  return steps;
}

bool uses_mouse(const std::vector<InputStep>& steps) {
  return std::any_of(steps.begin(), steps.end(), [](const InputStep& s) {
    return s.kind == InputStep::Kind::kMouse || s.kind == InputStep::Kind::kWheel || s.kind == InputStep::Kind::kZoom;
  });
}

void run_input_script(const std::vector<InputStep>& steps, const InputScriptHooks& hooks) {
  for (const InputStep& s : steps) {
    switch (s.kind) {
      case InputStep::Kind::kAfterFrames:
        if (!hooks.wait_for_frames(s.count)) {
          hooks.error("script d'entrée : délai dépassé en attendant " + std::to_string(s.count) + " images");
          hooks.quit(1);
          return;
        }
        break;
      case InputStep::Kind::kTap:
        // As the shell's `input tap`: the up right after the down, same point.
        bridge::inject_touch(bridge::TouchAction::kDown, s.x, s.y);
        bridge::inject_touch(bridge::TouchAction::kUp, s.x, s.y);
        break;
      case InputStep::Kind::kPress:
        bridge::inject_touch(bridge::TouchAction::kDown, s.x, s.y);
        std::this_thread::sleep_for(std::chrono::milliseconds(s.count));
        bridge::inject_touch(bridge::TouchAction::kUp, s.x, s.y);
        break;
      case InputStep::Kind::kSwipe:
        send_swipe(s, 0);
        break;
      case InputStep::Kind::kDrag:
        send_swipe(s, kDragPressMs);
        break;
      case InputStep::Kind::kPinch:
        send_pinch(s);
        break;
      case InputStep::Kind::kMouse:
        bridge::inject_mouse(s.x, s.y, s.buttons);
        break;
      case InputStep::Kind::kMouseLeave:
        bridge::inject_mouse_leave();
        break;
      case InputStep::Kind::kWheel:
        bridge::inject_scroll(s.x, s.y, s.to_x, s.to_y);
        break;
      case InputStep::Kind::kZoom:
        for (int i = 0; i < 5; i++) bridge::inject_pinch(s.x, s.y, std::pow(s.to_x, 0.2f));
        bridge::inject_pinch_end();
        break;
      case InputStep::Kind::kKey:
        bridge::inject_key(s.key_code, true);
        bridge::inject_key(s.key_code, false);
        break;
      case InputStep::Kind::kKeys:
        send_keys(s);
        break;
      case InputStep::Kind::kKeyboard:
        bridge::set_host_keyboard(s.layout);
        break;
      case InputStep::Kind::kCopy: {
        {
          ScriptClipboard& c = script_clipboard();
          std::lock_guard<std::mutex> guard(c.lock);
          c.clip = {s.text, {}, false, s.files};
          c.sequence++;
          c.from_application = false;
        }
        bridge::host_clipboard_changed();
        break;
      }
      case InputStep::Kind::kDropFile:
        bridge::host_drag(bridge::HostDrag::kEnter, s.x, s.y, {{}, {}, false, s.files});
        bridge::host_drag(bridge::HostDrag::kMove, s.x, s.y);
        bridge::host_drag(bridge::HostDrag::kDrop, s.x, s.y);
        break;
      case InputStep::Kind::kWaitCopy: {
        ScriptClipboard& c = script_clipboard();
        std::unique_lock<std::mutex> guard(c.lock);
        if (!c.copied.wait_for(guard, std::chrono::milliseconds(s.count), [&c] { return c.from_application; })) {
          guard.unlock();
          hooks.error("script d'entrée : délai dépassé en attendant une copie de l'application");
          hooks.quit(1);
          return;
        }
        break;
      }
      case InputStep::Kind::kText:
        bridge::inject_text(s.text);
        break;
      case InputStep::Kind::kCommit:
        bridge::commit_text(s.text);
        break;
      case InputStep::Kind::kCompose:
        bridge::compose_text(s.text, s.caret, s.target_start, s.target_end);
        break;
      case InputStep::Kind::kSleep:
        std::this_thread::sleep_for(std::chrono::milliseconds(s.count));
        break;
      case InputStep::Kind::kSettle:
        if (!bridge::wait_for_input_idle(kQuitIdleTimeoutMs)) {
          hooks.error("script d'entrée : des événements envoyés ne sont pas terminés");
        }
        if (!hooks.wait_for_quiet_frames(s.count)) {
          hooks.error("script d'entrée : l'écran ne se stabilise pas");
          hooks.quit(1);
          return;
        }
        break;
      case InputStep::Kind::kWaitPixel: {
        std::string seen;
        if (!hooks.wait_for_pixel(int32_t(s.x), int32_t(s.y), s.rgb, s.count, &seen)) {
          char wanted[8];
          std::snprintf(wanted, sizeof wanted, "#%06X", unsigned(s.rgb & 0xFFFFFF));
          hooks.error("script d'entrée : délai dépassé en attendant " + std::string(wanted) + " en " +
                      std::to_string(int32_t(s.x)) + "," + std::to_string(int32_t(s.y)) + " (" + seen + ")");
          hooks.quit(1);
          return;
        }
        break;
      }
      case InputStep::Kind::kRotate:
        bridge::request_display_rotation(int32_t(s.count));
        break;
      case InputStep::Kind::kQuit:
        if (!bridge::wait_for_input_idle(kQuitIdleTimeoutMs)) {
          hooks.error("script d'entrée : des événements envoyés ne sont pas terminés");
        }
        hooks.quit(0);
        return;
    }
  }
}

}  // namespace aa::backend
