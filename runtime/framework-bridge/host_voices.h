#pragma once
// The voices that read a text aloud, for the speech engine of the device (apps/speech, by aa.host.HostVoices and
// framework_voices.cpp): those of Windows, Windows.Media.SpeechSynthesis (host_voices_windows.cpp). Nothing is played
// here: an utterance comes back as a WAV file in memory, with the moment of each word, and Android plays it or writes it.
//
// AA_HOST_VOICES replaces Windows:
//   none                       a PC without voices (what makes no sense is "none" too)
//   LANGUAGE:NAME[@MS] ...     these ones, separated by spaces; the first is the default. They say each word as a tone, always
//                              the same for the same request, after so many milliseconds of work.
// For instance "fr-FR:Essai en-US:Test". The tests never use the voices of the PC.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace aa::bridge::voices {

struct Voice {
  std::string id;        // what synthesize takes
  std::string name;      // for people
  std::string language;  // BCP 47: "fr-FR"
  bool female = false;
  bool is_default = false;
};

// A word of the text, in UTF-16 units, the end excluded.
struct Word {
  int64_t start = 0;  // in the sound, in units of 100 ns
  int32_t first = 0, end = 0;
};

// What Windows takes: 1 is the voice's own.
constexpr double kMinRate = 0.5, kMaxRate = 6, kMinPitch = 0, kMaxPitch = 2;

struct Request {
  std::u16string text;  // plain, not SSML
  std::string voice;
  double rate = 1, pitch = 1;  // brought within these limits
};

// As aa.host.HostVoices has them.
enum class Status : int { kDone = 0, kCancelled = 1, kFailed = 2, kNoSuchVoice = 3, kUnsupported = 4 };

struct Speech {
  Status status = Status::kFailed;
  std::vector<uint8_t> wav;  // a whole RIFF file
  std::vector<Word> words;
  std::string why;  // of a failure, for the log; never the text
};

struct Options {
  enum class Kind { kWindows, kNone, kSimulated };
  struct Simulated {
    std::string language, name;
    int work_ms = 0;
  };
  Kind kind = Kind::kWindows;
  std::vector<Simulated> voices;
};
Options parse_options(const char* text);
// Replaces what the environment says, as at the start of a process (unit tests).
void configure(const Options& options);

// Those of now, asked again each time: a voice can be installed in Windows or removed.
std::vector<Voice> list();

// Returns when the whole text is said, or soon after `cancelled` says true; it is asked from the calling thread.
Speech synthesize(const Request& request, const std::function<bool()>& cancelled);

// host_voices_windows.cpp.
std::vector<Voice> windows_voices();
Speech windows_synthesize(const Request& request, const std::function<bool()>& cancelled);

}  // namespace aa::bridge::voices
