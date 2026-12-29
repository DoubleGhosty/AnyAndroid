#pragma once
// Where the PC is, for aa.host.services.HostLocation: the part of a phone's GNSS chip and network location, under
// LocationManagerService.
//
// One source, Windows.Devices.Geolocation (host_location_windows.cpp), opened with the first request for positions
// and closed with the last: while no application asks, no position is read. It works on a thread of its own, which
// never enters the runtime: what it finds waits here until a Java thread takes it (await). A position is never
// written to a log, a trace or a file.
//
// AA_HOST_LOCATION replaces Windows:
//   none                                no location service (what makes no sense is "none" too)
//   denied                              one that Windows refuses to this program
//   LAT,LON[,ACCURACY[,ALTITUDE]] ...   a place; then, each after a "SECONDS:", those of a journey, in a straight line
//                                       at a steady pace, from the first time the source opens; it ends at the last
//   and, after the places:  fail=N      the first N openings find nothing
//                           unplug=MS   gone for good, that long after the first opening
//                           deny=MS     refused by Windows, that long after the first opening
// For instance "48.8584,2.2945,5,35 10:48.8606,2.3376,5 unplug=60000". The tests never read the PC's position.
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace aa::bridge::location {

// What Windows says of this program and the position; the values are HostLocation's.
enum class Access { kUnavailable = 0, kDenied = 1, kAllowed = 2 };

constexpr double kUnknown = std::numeric_limits<double>::quiet_NaN();

struct Fix {
  double latitude = 0, longitude = 0;  // degrees
  double accuracy = 0;                 // metres
  double altitude = kUnknown, vertical_accuracy = kUnknown;
  double bearing = kUnknown;  // degrees from the true north
  double speed = kUnknown;    // metres per second
  int64_t when = 0;           // clock::monotonic_nanos
};

class Source {
 public:
  enum class Outcome { kFix, kNothing, kDenied, kGone };
  virtual ~Source() = default;
  // A position no older than `max_age_ms`. May wait for it as long as `wanted` is true.
  virtual Outcome read(int64_t max_age_ms, const std::function<bool()>& wanted, Fix& fix) = 0;
  // The least time between two positions.
  virtual int64_t least_interval_ms() const = 0;
};

// Windows' source, and what it answered; null when it gives none (allowed: not this time). The first one lets
// Windows ask the user. `accurate`: PositionAccuracy.High.
std::unique_ptr<Source> open_windows_location(bool accurate, const std::function<bool()>& wanted, Access& access);
// The same answer without a question to the user nor a position read.
Access windows_location_access();

struct Place {
  double seconds = 0, latitude = 0, longitude = 0, accuracy = 10, altitude = kUnknown;
};
struct Options {
  enum class Kind { kWindows, kNone, kDenied, kPlaces };
  Kind kind = Kind::kWindows;
  std::vector<Place> places;
  int fail = 0;
  int64_t unplug_ms = -1, deny_ms = -1;
};
Options parse_options(const char* text);
// Where the journey is after that long.
Fix place_at(const std::vector<Place>& places, double seconds);
// Replaces what the environment says, as at the start of a process; nothing may be requested (unit tests).
void configure(const Options& options);

struct Request {
  bool watch = false;         // tell when the answer of `access` changes
  int64_t interval_ms = -1;   // positions this often; -1: none
  bool accurate = false;
};
// Replaces the last one. A source that failed is tried again at once, then less and less often.
void set_request(const Request& request);
// The last answer known; asked the first time, and again in the background when it is old.
Access access();

struct News {
  std::optional<Access> access;
  std::optional<Fix> fix;  // the last, if none was taken in between
};
// Waits for news, `ms` at most.
News await(int ms);
// Whether a source is open (unit tests).
bool open();

}  // namespace aa::bridge::location
