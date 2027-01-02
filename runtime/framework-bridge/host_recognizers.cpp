// The recognizers of the device and the simulated ones: see host_recognizers.h.
#include "framework-bridge/host_recognizers.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>

namespace aa::bridge::recognizers {

namespace {

// --- The simulated recognizers ----------------------------------------------------------------------------

// Above it, a sample is speech: -30 dB of full scale.
constexpr int kLevel = 1'036;
// Each word takes so long, and so long a silence ends the sentence, whatever is left of it.
constexpr int kWordMs = 200, kPauseMs = 500;
constexpr float kFirstConfidence = 0.9f, kConfidenceStep = 0.2f, kLeastConfidence = 0.1f;

std::vector<std::string> words_of(const std::string& sentence) {
  std::vector<std::string> out;
  for (size_t at = 0; at < sentence.size();) {
    const size_t end = std::min(sentence.find(' ', at), sentence.size());
    if (end > at) out.push_back(sentence.substr(at, end - at));
    at = end + 1;
  }
  return out;
}

// Counts the samples, never the time: the same sound always gives the same events.
class SimulatedSession final : public Session {
 public:
  SimulatedSession(Options::Simulated recognizer, const Request& request)
      : recognizer_(std::move(recognizer)), request_(request), words_(words_of(recognizer_.sentences.front())) {}

  void write(const int16_t* samples, size_t count) override {
    std::lock_guard<std::mutex> guard(lock_);
    if (over_) return;
    for (size_t i = 0; i < count && !over_; i++) hear(samples[i] > kLevel || samples[i] < -kLevel);
    changed_.notify_all();
  }

  void end() override {
    std::lock_guard<std::mutex> guard(lock_);
    if (over_) return;
    if (speaking_) {
      understand();
    } else {
      over_ = true;
      events_.push_back({Kind::kStreamEnd, {}, {}, {}});
    }
    changed_.notify_all();
  }

  void cancel() override {
    std::lock_guard<std::mutex> guard(lock_);
    over_ = cancelled_ = true;
    events_.clear();
    changed_.notify_all();
  }

  Event next(int timeout_ms) override {
    std::unique_lock<std::mutex> guard(lock_);
    changed_.wait_for(guard, std::chrono::milliseconds(timeout_ms), [&] { return cancelled_ || !events_.empty(); });
    if (events_.empty()) return {};
    Event event = std::move(events_.front());
    events_.pop_front();
    return event;
  }

 private:
  int64_t samples_in(int ms) const { return int64_t(request_.sample_rate) * ms / 1000; }

  void hear(bool loud) {
    if (!speaking_ && !loud) return;
    if (!speaking_) {
      speaking_ = true;
      events_.push_back({Kind::kSoundStart, {}, {}, {}});
    }
    quiet_ = loud ? 0 : quiet_ + 1;
    if (quiet_ >= samples_in(kPauseMs)) {
      understand();
      return;
    }
    if (++heard_ % samples_in(kWordMs) != 0) return;
    const size_t said = size_t(heard_ / samples_in(kWordMs));
    if (said > words_.size()) {  // a sentence without words also takes its time
      understand();
    } else if (request_.hypotheses) {
      std::string text;
      for (size_t i = 0; i < said; i++) text += (i ? " " : "") + words_[i];
      events_.push_back({Kind::kHypothesis, {text}, {-1}, {}});
    }
  }

  void understand() {
    over_ = true;
    events_.push_back({Kind::kSoundEnd, {}, {}, {}});
    Event event;
    event.kind = words_.empty() ? Kind::kNoMatch : Kind::kResult;
    if (!words_.empty()) {
      float confidence = kFirstConfidence;
      for (const std::string& s : recognizer_.sentences) {
        if (event.texts.size() >= size_t(request_.max_results)) break;
        event.texts.push_back(s);
        event.confidences.push_back(confidence);
        confidence = std::max(confidence - kConfidenceStep, kLeastConfidence);
      }
    }
    events_.push_back(std::move(event));
  }

  const Options::Simulated recognizer_;
  const Request request_;
  const std::vector<std::string> words_;
  std::mutex lock_;
  std::condition_variable changed_;
  std::deque<Event> events_;
  int64_t heard_ = 0, quiet_ = 0;  // samples since the sound started, and since it was last loud
  bool speaking_ = false, over_ = false, cancelled_ = false;
};

// --- The options ------------------------------------------------------------------------------------------

bool is_language(std::string_view text) {
  return text.size() >= 2 && text.size() <= 35 && text.front() != '-' && text.back() != '-' &&
         std::all_of(text.begin(), text.end(), [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
         });
}

std::vector<std::string> split(const std::string& text, char separator) {
  std::vector<std::string> out;
  for (size_t at = 0;;) {
    const size_t end = text.find(separator, at);
    out.push_back(text.substr(at, end == text.npos ? end : end - at));
    if (end == text.npos) return out;
    at = end + 1;
  }
}

bool parse_recognizer(const std::string& text, Options::Simulated& out) {
  const size_t colon = text.find(':');
  if (colon == text.npos) return false;
  out.language = text.substr(0, colon);
  if (!is_language(out.language)) return false;
  out.sentences = split(text.substr(colon + 1), '|');
  out.broken = out.sentences.size() == 1 && out.sentences[0] == "!";
  // Only the whole can be empty.
  return out.sentences.size() == 1 ||
         std::none_of(out.sentences.begin(), out.sentences.end(), [](const std::string& s) { return words_of(s).empty(); });
}

struct Configured {
  std::mutex lock;
  std::optional<Options> options;
};
Configured& configured() {
  static auto* c = new Configured();  // never destroyed: a thread may ask at the very end
  return *c;
}

Options options() {
  Configured& c = configured();
  std::lock_guard<std::mutex> guard(c.lock);
  if (!c.options) c.options = parse_options(std::getenv("AA_HOST_RECOGNIZERS"));
  return *c.options;
}

}  // namespace

Options parse_options(const char* text) {
  Options out;
  if (!text || !*text) return out;
  out.mode = Options::Mode::kNone;
  if (std::strcmp(text, "none") == 0) return out;
  for (const std::string& part : split(text, ',')) {
    Options::Simulated r;
    const bool known = parse_recognizer(part, r) && std::none_of(out.recognizers.begin(), out.recognizers.end(),
                                                                [&](const auto& other) { return other.language == r.language; });
    if (!known) {
      out.recognizers.clear();
      return out;
    }
    out.recognizers.push_back(std::move(r));
  }
  out.mode = Options::Mode::kSimulated;
  return out;
}

void configure(const Options& options) {
  Configured& c = configured();
  std::lock_guard<std::mutex> guard(c.lock);
  c.options = options;
}

std::vector<Language> languages() {
  const Options o = options();
  if (o.mode == Options::Mode::kWindows) return windows_languages();
  std::vector<Language> out;
  for (const auto& r : o.recognizers) out.push_back({r.language, out.empty()});
  return out;
}

Started start(const Request& asked) {
  Request request = asked;
  request.max_results = std::clamp(request.max_results, 1, kMaxResults);
  Started out;
  if (request.sample_rate < 8'000 || request.sample_rate > 48'000) {
    out.why = "fréquence " + std::to_string(request.sample_rate);
    return out;
  }
  const Options o = options();
  if (o.mode == Options::Mode::kWindows) return windows_start(request);
  out.status = Start::kNoSuchLanguage;
  for (const auto& r : o.recognizers) {
    if (r.language != request.language) continue;
    out.status = r.broken ? Start::kUnavailable : Start::kStarted;
    if (r.broken) {
      out.why = "simulé en panne";
    } else {
      out.session = std::make_unique<SimulatedSession>(r, request);
    }
  }
  return out;
}

}  // namespace aa::bridge::recognizers
