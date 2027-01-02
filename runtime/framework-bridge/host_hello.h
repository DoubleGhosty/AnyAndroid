#pragma once
// Whether the PC's owner is there: Windows Hello, asked by the device's "auth" service (aa.host.services.AuthService, by
// aa.host.HostHello and framework_hello.cpp). Windows takes a face, a finger or the PIN and does not tell which: for the
// device it is its screen lock credential, never a biometric sensor.
//
// AA_HOST_HELLO replaces Windows:
//   none                       Windows Hello is not set up (what makes no sense is "none" too)
//   ANSWER[@MS],ANSWER[@MS]... set up; each request takes the next answer, after that many milliseconds (0): ok, refus
//                              (Windows gives up without having recognized anyone), annule, epuise (too many attempts),
//                              occupe. Once they are used up every request fails.
// For instance "refus,ok@200". The tests never ask Windows anything.
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace aa::bridge::hello {

// As aa.host.HostHello has them. Only kVerified lets anyone in; zero, which a forgotten value would be, is a failure.
enum class Result : int {
  kFailed = 0,
  kVerified = 1,
  kCanceled = 2,
  kRetriesExhausted = 3,
  kNotConfigured = 4,
  kBusy = 5,
};

// One request. wait() is called once; cancel() from any thread, and a request it was called on never ends kVerified.
class Verification {
 public:
  virtual ~Verification() = default;
  virtual Result wait() = 0;
  virtual void cancel() = 0;
};

struct Options {
  enum class Mode { kWindows, kNone, kSimulated };
  struct Answer {
    Result result = Result::kFailed;
    std::chrono::milliseconds delay{0};
  };
  Mode mode = Mode::kWindows;
  std::vector<Answer> answers;
};
Options parse_options(const char* text);
// Replaces what the environment says, as at the start of a process (unit tests).
void configure(const Options& options);

// The window Windows asks in front of (an HWND). Without one Windows is never asked, and Hello counts as not set up.
void set_owner_window(std::function<void*()> window);

// Whether this process may ever ask: unlike configured(), does not change and costs nothing.
bool exists();
// Whether the person has set up Windows Hello. Asked again after a few seconds: it can be set up meanwhile.
bool configured();
// `message`: UTF-8, lines separated by \n. Null, and `why`, when nothing could be asked.
std::unique_ptr<Verification> start(const std::string& message, std::string& why);

// host_hello_windows.cpp. Of UserConsentVerifierAvailability; kUnknown when Windows is busy or does not answer.
enum class Availability { kUnknown, kConfigured, kNotConfigured };
Availability windows_availability();
std::unique_ptr<Verification> windows_start(void* window, const std::string& message, std::string& why);

}  // namespace aa::bridge::hello
