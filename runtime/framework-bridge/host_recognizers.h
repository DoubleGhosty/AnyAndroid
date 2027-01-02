#pragma once
// What turns speech into text, for the recognition service of the device (apps/recognition, by aa.host.HostRecognizers and
// framework_recognizers.cpp): the recognizers of Windows, SAPI 5 (host_recognizers_windows.cpp). Nothing is listened to here:
// the service captures the sound with AudioRecord and hands it over, 16-bit mono.
//
// AA_HOST_RECOGNIZERS replaces Windows:
//   none                                  a PC without recognizers (what makes no sense is "none" too)
//   LANGUAGE:SENTENCE[|OTHER...],...      these ones; the first is the default. Whatever is said, each understands its sentence
//                                         (and, less surely, the others), a word at a time, once the sound is above a level. An
//                                         empty sentence: it hears, and understands nothing. "!": it cannot be started.
// For instance "fr-FR:bonjour le monde|bonjour tout le monde,en-US:hello". The tests never use the recognizers of the PC.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace aa::bridge::recognizers {

struct Language {
  std::string tag;  // BCP 47: "fr-FR", or "en" for a recognizer of any English
  bool is_default = false;  // of the PC's default recognizer
};

// As aa.host.HostRecognizers has them.
enum class Kind : int {
  kNothing = 0,     // nothing happened in the time given
  kSoundStart = 1,  // someone speaks
  kSoundEnd = 2,
  kHypothesis = 3,  // texts[0]: what is understood so far
  kResult = 4,      // texts, the surest first
  kNoMatch = 5,     // a sound that is no speech
  kStreamEnd = 6,   // all the sound was heard, and there is nothing more to say
  kFailed = 7,
};

struct Event {
  Kind kind = Kind::kNothing;
  std::vector<std::string> texts;
  std::vector<float> confidences;  // as many, 0 to 1; -1 when the recognizer does not say
  std::string why;                 // of a failure, for the log; never what was said
};

// More is never useful, and SAPI reserves memory for each.
constexpr int kMaxResults = 64;

struct Request {
  std::string language;  // one of languages()
  int sample_rate = 16'000;
  bool hypotheses = false;
  int max_results = 1;
};

// One sentence being listened to. Any thread may call any of these, and cancel() ends the next() of another.
class Session {
 public:
  virtual ~Session() = default;
  virtual void write(const int16_t* samples, size_t count) = 0;
  virtual void end() = 0;  // no more sound: what was heard is still recognized
  virtual void cancel() = 0;
  virtual Event next(int timeout_ms) = 0;
};

// As aa.host.HostRecognizers has them.
enum class Start : int { kStarted = 0, kNoSuchLanguage = -1, kUnavailable = -2, kFailed = -3 };
struct Started {
  Start status = Start::kFailed;
  std::unique_ptr<Session> session;  // null unless kStarted
  std::string why;
};

struct Options {
  enum class Mode { kWindows, kNone, kSimulated };
  struct Simulated {
    std::string language;
    std::vector<std::string> sentences;
    bool broken = false;
  };
  Mode mode = Mode::kWindows;
  std::vector<Simulated> recognizers;
};
Options parse_options(const char* text);
// Replaces what the environment says, as at the start of a process (unit tests).
void configure(const Options& options);

// Those of now, asked again each time, without duplicates, the default recognizer's first.
std::vector<Language> languages();
// May take a second: the recognizer loads its models.
Started start(const Request& request);

// host_recognizers_windows.cpp.
std::vector<Language> windows_languages();
Started windows_start(const Request& request);

}  // namespace aa::bridge::recognizers
