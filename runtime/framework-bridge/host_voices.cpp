// The voices of the device and the simulated ones: see host_voices.h.
#include "framework-bridge/host_voices.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <sstream>
#include <string_view>
#include <thread>

namespace aa::bridge::voices {

namespace {

// --- The simulated voices ---------------------------------------------------------------------------------

constexpr int kSampleRate = 16'000;
// A word lasts so long for each of its characters, then comes a silence.
constexpr int kUnitFrames = kSampleRate * 60 / 1000, kGapFrames = kSampleRate * 40 / 1000;
constexpr int kLevel = 8'000;
constexpr double kHertz = 200, kHertzStep = 50;
constexpr int kMaxWorkMs = 60'000;

bool is_space(char16_t c) { return c == u' ' || c == u'\t' || c == u'\n' || c == u'\r'; }

void put(std::vector<uint8_t>& out, uint32_t value, int bytes) {
  for (int i = 0; i < bytes; i++) out.push_back(uint8_t(value >> (8 * i)));
}

std::vector<uint8_t> wav_of(const std::vector<int16_t>& samples) {
  const auto tag = [](std::vector<uint8_t>& out, const char* text) { out.insert(out.end(), text, text + 4); };
  const uint32_t size = uint32_t(samples.size() * 2);
  std::vector<uint8_t> out;
  out.reserve(44 + size);
  tag(out, "RIFF");
  put(out, 36 + size, 4);
  tag(out, "WAVE");
  tag(out, "fmt ");
  put(out, 16, 4);
  put(out, 1, 2);  // WAVE_FORMAT_PCM
  put(out, 1, 2);
  put(out, kSampleRate, 4);
  put(out, kSampleRate * 2, 4);
  put(out, 2, 2);
  put(out, 16, 2);
  tag(out, "data");
  put(out, size, 4);
  for (const int16_t s : samples) put(out, uint16_t(s), 2);
  return out;
}

// A triangle wave, in integers: the same everywhere.
int16_t triangle(int64_t frame, int64_t hertz) {
  const int64_t phase = frame * hertz % kSampleRate * 4;  // of 4 * kSampleRate
  const int64_t rise = phase < kSampleRate ? phase : phase < 3 * kSampleRate ? 2 * kSampleRate - phase : phase - 4 * kSampleRate;
  return int16_t(rise * kLevel / kSampleRate);
}

Speech simulate(const Options::Simulated& voice, size_t index, const Request& request, const std::function<bool()>& cancelled) {
  Speech speech;
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(voice.work_ms);
  do {
    if (cancelled()) {
      speech.status = Status::kCancelled;
      return speech;
    }
    if (voice.work_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  } while (std::chrono::steady_clock::now() < end);

  const int64_t hertz = std::llround((kHertz + kHertzStep * double(index)) * (0.5 + request.pitch / 2));
  std::vector<int16_t> samples;
  const std::u16string& text = request.text;
  for (size_t at = 0; at < text.size();) {
    if (is_space(text[at])) {
      ++at;
      continue;
    }
    size_t last = at;
    while (last < text.size() && !is_space(text[last])) ++last;
    speech.words.push_back({int64_t(samples.size()) * 10'000'000 / kSampleRate, int32_t(at), int32_t(last)});
    const int64_t said = std::llround(double(last - at) * kUnitFrames / request.rate);
    for (int64_t i = 0; i < said; i++) samples.push_back(triangle(i, hertz));
    samples.insert(samples.end(), size_t(std::llround(kGapFrames / request.rate)), 0);
    at = last;
  }
  speech.wav = wav_of(samples);
  speech.status = Status::kDone;
  return speech;
}

std::string id_of(const Options::Simulated& voice) { return "simulated:" + voice.language + ":" + voice.name; }

bool is_language(std::string_view text) {
  return text.size() >= 2 && text.size() <= 35 && text.front() != '-' && text.back() != '-' &&
         std::all_of(text.begin(), text.end(), [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
         });
}

bool parse_voice(const std::string& text, Options::Simulated& out) {
  const size_t colon = text.find(':');
  if (colon == text.npos) return false;
  const size_t at = text.find('@', colon);
  out.language = text.substr(0, colon);
  out.name = text.substr(colon + 1, at == text.npos ? at : at - colon - 1);
  if (!is_language(out.language) || out.name.empty()) return false;
  if (at == text.npos) return true;
  const std::string work = text.substr(at + 1);
  if (work.empty() || work.size() > 5 || work.find_first_not_of("0123456789") != work.npos) return false;
  out.work_ms = std::atoi(work.c_str());
  return out.work_ms <= kMaxWorkMs;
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
  if (!c.options) c.options = parse_options(std::getenv("AA_HOST_VOICES"));
  return *c.options;
}

}  // namespace

Options parse_options(const char* text) {
  Options out;
  if (!text || !*text) return out;
  out.kind = Options::Kind::kNone;
  if (std::strcmp(text, "none") == 0) return out;
  std::istringstream words(text);
  for (std::string word; words >> word;) {
    Options::Simulated voice;
    const bool known = parse_voice(word, voice) && std::none_of(out.voices.begin(), out.voices.end(), [&](const auto& v) { return id_of(v) == id_of(voice); });
    if (!known) {
      out.voices.clear();
      return out;
    }
    out.voices.push_back(std::move(voice));
  }
  if (!out.voices.empty()) out.kind = Options::Kind::kSimulated;
  return out;
}

void configure(const Options& options) {
  Configured& c = configured();
  std::lock_guard<std::mutex> guard(c.lock);
  c.options = options;
}

std::vector<Voice> list() {
  const Options o = options();
  if (o.kind == Options::Kind::kWindows) return windows_voices();
  std::vector<Voice> out;
  for (const auto& v : o.voices) out.push_back({id_of(v), v.name, v.language, false, out.empty()});
  return out;
}

Speech synthesize(const Request& asked, const std::function<bool()>& cancelled) {
  Request request = asked;
  // Not a number: the voice's own.
  request.rate = std::isnan(request.rate) ? 1 : std::clamp(request.rate, kMinRate, kMaxRate);
  request.pitch = std::isnan(request.pitch) ? 1 : std::clamp(request.pitch, kMinPitch, kMaxPitch);
  const Options o = options();
  if (o.kind == Options::Kind::kWindows) return windows_synthesize(request, cancelled);
  for (size_t i = 0; i < o.voices.size(); i++) {
    if (id_of(o.voices[i]) == request.voice) return simulate(o.voices[i], i, request, cancelled);
  }
  Speech speech;
  speech.status = Status::kNoSuchVoice;
  return speech;
}

}  // namespace aa::bridge::voices
