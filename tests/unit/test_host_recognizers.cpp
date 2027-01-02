// The recognizers of the device (framework-bridge/host_recognizers.h) by the simulated ones: what AA_HOST_RECOGNIZERS takes,
// the languages, the events of a sentence, its alternatives, silence and the cancellation. Windows is never asked anything
// here.
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "framework-bridge/host_recognizers.h"
#include "test.h"

namespace recognizers = aa::bridge::recognizers;
using recognizers::Kind;
using recognizers::Start;
using Mode = recognizers::Options::Mode;

namespace {

constexpr int kRate = 16'000;

void use(const char* text) { recognizers::configure(recognizers::parse_options(text)); }

void hear(recognizers::Session& s, int ms, int16_t level) {
  const std::vector<int16_t> sound(size_t(kRate) * size_t(ms) / 1000, level);
  s.write(sound.data(), sound.size());
}

// Each event as a letter, and the text of the hypotheses and of the results.
std::string events(recognizers::Session& s) {
  std::string out;
  for (;;) {
    const auto e = s.next(0);
    if (e.kind == Kind::kNothing) return out;
    out += " SEHRNXF"[int(e.kind)];
    for (size_t i = 0; i < e.texts.size(); i++) out += (i ? "|" : "(") + e.texts[i];
    if (!e.texts.empty()) out += ")";
  }
}

}  // namespace

TEST(host_recognizers_options) {
  CHECK(recognizers::parse_options(nullptr).mode == Mode::kWindows);
  CHECK(recognizers::parse_options("").mode == Mode::kWindows);
  CHECK(recognizers::parse_options("none").mode == Mode::kNone);
  for (const char* text : {"x", "fr-FR", ":bonjour", "fr_FR:bonjour", "f:bonjour", "-fr:bonjour", "fr-FR:a||b", "fr-FR:a|", "fr-FR:|a",
                           "fr-FR:a,", "fr-FR:a,fr-FR:b", "fr-FR:a,x", "   "}) {
    const auto o = recognizers::parse_options(text);
    CHECK(o.mode == Mode::kNone && o.recognizers.empty());
  }
  const auto o = recognizers::parse_options("fr-FR:bonjour le monde|bonjour,en-US:,de-DE:!");
  CHECK(o.mode == Mode::kSimulated);
  CHECK_EQ(o.recognizers.size(), size_t(3));
  CHECK_EQ(o.recognizers[0].sentences.size(), size_t(2));
  CHECK_EQ(o.recognizers[0].sentences[1], std::string("bonjour"));
  CHECK_EQ(o.recognizers[1].sentences[0], std::string());
  CHECK(!o.recognizers[1].broken && o.recognizers[2].broken);
}

TEST(host_recognizers_languages_and_start) {
  use("none");
  CHECK(recognizers::languages().empty());
  CHECK(recognizers::start({"fr-FR"}).status == Start::kNoSuchLanguage);
  use("fr-FR:bonjour,de-DE:!");
  const auto all = recognizers::languages();
  CHECK_EQ(all.size(), size_t(2));
  CHECK(all[0].tag == "fr-FR" && all[0].is_default && !all[1].is_default);
  const auto absent = recognizers::start({"fr-CA"});
  CHECK(absent.status == Start::kNoSuchLanguage && !absent.session);
  const auto broken = recognizers::start({"de-DE"});
  CHECK(broken.status == Start::kUnavailable && !broken.session && !broken.why.empty());
  CHECK(recognizers::start({"fr-FR", 7'999}).status == Start::kFailed);
  CHECK(recognizers::start({"fr-FR", 48'001}).status == Start::kFailed);
  CHECK(recognizers::start({"fr-FR", 48'000}).status == Start::kStarted);
}

TEST(host_recognizers_sentence) {
  use("fr-FR:bonjour le monde|bonjour tout le monde|bonsoir");
  const auto s = recognizers::start({"fr-FR", kRate, true, 2}).session;
  CHECK(s != nullptr);
  hear(*s, 1000, 300);  // under the level
  CHECK_EQ(events(*s), std::string());
  hear(*s, 199, -3000);
  CHECK_EQ(events(*s), std::string("S"));
  hear(*s, 1, 3000);
  CHECK_EQ(events(*s), std::string("H(bonjour)"));
  hear(*s, 400, 3000);
  CHECK_EQ(events(*s), std::string("H(bonjour le)H(bonjour le monde)"));
  hear(*s, 1000, 3000);
  CHECK_EQ(events(*s), std::string("ER(bonjour le monde|bonjour tout le monde)"));
  hear(*s, 1000, 3000);  // one sentence only
  s->end();
  CHECK_EQ(events(*s), std::string());
}

TEST(host_recognizers_confidences) {
  use("fr-FR:a|b|c|d|e|f");
  const auto s = recognizers::start({"fr-FR", kRate, false, 1000}).session;
  hear(*s, 200, 3000);
  s->end();
  CHECK(s->next(0).kind == Kind::kSoundStart);
  CHECK(s->next(0).kind == Kind::kSoundEnd);
  const auto e = s->next(0);
  CHECK(e.kind == Kind::kResult && e.texts.size() == 6 && e.confidences.size() == 6);
  CHECK(e.confidences[0] == 0.9f && e.confidences[1] < e.confidences[0] && e.confidences[5] == 0.1f);
}

TEST(host_recognizers_pause_and_end) {
  use("fr-FR:un deux trois quatre,en-US:");
  const auto paused = recognizers::start({"fr-FR"}).session;
  hear(*paused, 100, 3000);
  hear(*paused, 499, 0);
  CHECK_EQ(events(*paused), std::string("S"));
  hear(*paused, 1, 0);
  CHECK_EQ(events(*paused), std::string("ER(un deux trois quatre)"));
  const auto ended = recognizers::start({"fr-FR"}).session;
  hear(*ended, 100, 3000);
  ended->end();
  CHECK_EQ(events(*ended), std::string("SER(un deux trois quatre)"));
  const auto silent = recognizers::start({"fr-FR"}).session;
  hear(*silent, 3000, 0);
  silent->end();
  CHECK_EQ(events(*silent), std::string("X"));
  const auto nothing = recognizers::start({"en-US", kRate, true}).session;
  hear(*nothing, 1000, 3000);
  CHECK_EQ(events(*nothing), std::string("SEN"));
}

TEST(host_recognizers_cancel) {
  use("fr-FR:bonjour");
  const auto s = recognizers::start({"fr-FR"}).session;
  hear(*s, 100, 3000);
  s->cancel();
  CHECK_EQ(events(*s), std::string());
  const auto waiting = recognizers::start({"fr-FR"}).session;
  std::thread other([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    waiting->cancel();
  });
  const auto start = std::chrono::steady_clock::now();
  CHECK(waiting->next(20'000).kind == Kind::kNothing);
  other.join();
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
  use("none");
}
