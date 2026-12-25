#include "headless/input_script.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <thread>

#include "common/text.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/input_routing.h"

namespace aa::backend {

namespace {

constexpr uint64_t kMaxFrames = 1'000'000;
constexpr uint64_t kMaxSleepMs = 3'600'000;
constexpr uint64_t kSwipeMs = 300;       // InputShellCommand.sendSwipe
constexpr double kSwipeEventHz = 120;  // SWIPE_EVENT_HZ_DEFAULT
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
  } else if (command == "swipe") {
    if (!expect_args(4) && !expect_args(5)) return "attendu « swipe X1 Y1 X2 Y2 [MS] »";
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
    out.kind = InputStep::Kind::kSwipe;
    out.x = at[0], out.y = at[1], out.to_x = at[2], out.to_y = at[3];
    out.count = *n;
  } else if (command == "key") {
    if (!expect_args(1)) return "attendu « key NOM » ou « key CODE »";
    std::optional<int32_t> code;
    if (all_digits(w[1])) {
      auto n = parse_count(w[1], 100000);
      if (n && *n > 0 && bridge::key_code_label(int32_t(*n)) != std::to_string(*n)) code = int32_t(*n);
    } else {
      code = bridge::key_code_from_label(w[1]);
      if (code && *code == 0) code.reset();  // KEYCODE_UNKNOWN
    }
    if (!code) return "touche inconnue : " + std::string(w[1]);
    out.kind = InputStep::Kind::kKey;
    out.key_code = *code;
  } else if (command == "text") {
    std::string_view rest = step.substr(command.size());
    if (rest.empty() || (rest[0] != ' ' && rest[0] != '\t') || rest.find_first_not_of(" \t") == std::string_view::npos) {
      return "attendu « text <caractères> »";
    }
    out.kind = InputStep::Kind::kText;
    out.text = text::utf8_to_utf16(rest.substr(1));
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
           " » (attendu after-frames, tap, press, swipe, key, text, sleep, settle, wait-pixel, rotate ou quit)";
  }
  return {};
}

// InputShellCommand.sendSwipe: at most 120 moves a second, each where the finger is by then.
void send_swipe(const InputStep& s) {
  using Clock = std::chrono::steady_clock;
  using Millis = std::chrono::duration<double, std::milli>;
  const Clock::time_point down = Clock::now();
  const double duration = double(s.count);
  bridge::inject_touch(bridge::TouchAction::kDown, s.x, s.y);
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

}  // namespace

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
        send_swipe(s);
        break;
      case InputStep::Kind::kKey:
        bridge::inject_key(s.key_code, true);
        bridge::inject_key(s.key_code, false);
        break;
      case InputStep::Kind::kText:
        bridge::inject_text(s.text);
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
