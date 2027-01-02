// See host_hello.h: the choice of the source, the simulated one, and what is remembered of Windows' availability.
#include "framework-bridge/host_hello.h"

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>

#include "common/log.h"

namespace aa::bridge::hello {

namespace {

using Clock = std::chrono::steady_clock;
using Mode = Options::Mode;

constexpr auto kAskAgain = std::chrono::seconds(5);
// While Windows is busy (its own prompt is open) the last answer holds, but not for ever.
constexpr auto kHolds = std::chrono::minutes(10);
constexpr int64_t kLongestDelay = 3'600'000;

struct State {
  std::mutex lock;
  std::optional<Options> options;
  size_t next = 0;
  std::function<void*()> window;
  std::mutex asking;  // one question to Windows at a time; taken before `lock`
  bool configured = false;
  std::optional<Clock::time_point> asked, answered;
};
State& state() {
  static auto* s = new State();  // never destroyed: a thread may ask at the very end
  return *s;
}

// With the lock.
const Options& options(State& s) {
  if (!s.options) s.options = parse_options(std::getenv("AA_HOST_HELLO"));
  return *s.options;
}

class Simulated final : public Verification {
 public:
  explicit Simulated(const Options::Answer& answer) : answer_(answer) {}

  Result wait() override {
    std::unique_lock<std::mutex> guard(lock_);
    changed_.wait_for(guard, answer_.delay, [this] { return canceled_; });
    if (canceled_) aa::log::print_error("[AnyAndroid] Windows Hello simulé : demande retirée\n");
    return canceled_ ? Result::kCanceled : answer_.result;
  }
  void cancel() override {
    std::lock_guard<std::mutex> guard(lock_);
    canceled_ = true;
    changed_.notify_all();
  }

 private:
  const Options::Answer answer_;
  std::mutex lock_;
  std::condition_variable changed_;
  bool canceled_ = false;
};

std::optional<Options::Answer> parse_answer(std::string_view text) {
  static constexpr std::pair<std::string_view, Result> kNames[] = {{"ok", Result::kVerified},
                                                                   {"refus", Result::kFailed},
                                                                   {"annule", Result::kCanceled},
                                                                   {"epuise", Result::kRetriesExhausted},
                                                                   {"occupe", Result::kBusy}};
  Options::Answer out;
  const size_t at = text.find('@');
  if (at != std::string_view::npos) {
    const std::string_view digits = text.substr(at + 1);
    int64_t ms = 0;
    if (digits.empty()) return std::nullopt;
    for (const char c : digits) {
      if (c < '0' || c > '9') return std::nullopt;
      ms = ms * 10 + (c - '0');
      if (ms > kLongestDelay) return std::nullopt;
    }
    out.delay = std::chrono::milliseconds(ms);
  }
  const auto* found = std::find_if(std::begin(kNames), std::end(kNames), [&](const auto& n) { return n.first == text.substr(0, at); });
  if (found == std::end(kNames)) return std::nullopt;
  out.result = found->second;
  return out;
}

}  // namespace

Options parse_options(const char* text) {
  Options out;
  if (!text || !*text) return out;
  out.mode = Mode::kNone;
  std::vector<Options::Answer> answers;
  std::string_view rest = text;
  for (;;) {
    const size_t comma = rest.find(',');
    const auto answer = parse_answer(rest.substr(0, comma));
    if (!answer) return out;
    answers.push_back(*answer);
    if (comma == std::string_view::npos) break;
    rest.remove_prefix(comma + 1);
  }
  out.mode = Mode::kSimulated;
  out.answers = std::move(answers);
  return out;
}

void configure(const Options& options) {
  State& s = state();
  std::lock_guard<std::mutex> guard(s.lock);
  s.options = options;
  s.next = 0;
}

void set_owner_window(std::function<void*()> window) {
  State& s = state();
  std::lock_guard<std::mutex> guard(s.lock);
  s.window = std::move(window);
}

bool exists() {
  State& s = state();
  std::lock_guard<std::mutex> guard(s.lock);
  const Mode mode = options(s).mode;
  return mode == Mode::kSimulated || (mode == Mode::kWindows && s.window);
}

bool configured() {
  State& s = state();
  {
    std::lock_guard<std::mutex> guard(s.lock);
    if (options(s).mode != Mode::kWindows) return s.options->mode == Mode::kSimulated;
    if (!s.window) return false;
  }
  std::lock_guard<std::mutex> one(s.asking);
  if (s.asked && Clock::now() - *s.asked < kAskAgain) return s.configured;
  const Availability found = windows_availability();
  s.asked = Clock::now();
  if (found != Availability::kUnknown) {
    s.configured = found == Availability::kConfigured;
    s.answered = s.asked;
  } else if (!s.answered || *s.asked - *s.answered > kHolds) {
    s.configured = false;
  }
  return s.configured;
}

std::unique_ptr<Verification> start(const std::string& message, std::string& why) {
  State& s = state();
  std::function<void*()> window;
  {
    std::lock_guard<std::mutex> guard(s.lock);
    const Options& o = options(s);
    if (o.mode == Mode::kNone) {
      why = "Windows Hello n'est pas configuré";
      return nullptr;
    }
    if (o.mode == Mode::kSimulated) {
      std::string line = message;
      std::replace(line.begin(), line.end(), '\n', '|');
      aa::log::print_error("[AnyAndroid] Windows Hello simulé : « %s »\n", line.c_str());
      if (s.next < o.answers.size()) return std::make_unique<Simulated>(o.answers[s.next++]);
      why = "plus de réponse simulée";
      return nullptr;
    }
    window = s.window;
  }
  void* owner = window ? window() : nullptr;
  if (!owner) {
    why = "aucune fenêtre devant laquelle demander";
    return nullptr;
  }
  return windows_start(owner, message, why);
}

}  // namespace aa::bridge::hello
