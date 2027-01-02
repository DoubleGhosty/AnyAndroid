#pragma once
// The printers of the device, for its print service (apps/print, by aa.host.HostPrinters and framework_printers.cpp): those of
// Windows (host_printers_windows.cpp), to which a document goes as pictures, page after page, by bands.
//
// AA_HOST_PRINTERS says which ones:
//   windows:NAME[|FILE]      that one of Windows alone: no other is listed, asked or sent anything. What it is given goes into
//                            FILE if its driver writes one ("windows:Microsoft Print to PDF|C:/essai.pdf")
//   none                     a PC without printers (what makes no sense is "none" too)
//   NAME[:gray] ...          these ones, separated by spaces; the first is the default. They take A4 and Letter at 100 dots per
//                            inch, keep nothing, and say on the standard output what they were given.
// For instance "Bureau Couloir:gray". The tests never use the printers of the PC.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace aa::bridge::printers {

struct Printer {
  std::string name;  // what describe and open take
  bool is_default = false;
};

struct Paper {
  int id = 0;  // DMPAPER_*, or the driver's own
  std::string name;
  int width = 0, height = 0;  // in thousandths of an inch, upright
};

struct Resolution {
  int x = 0, y = 0;  // dots per inch
};

// PrinterInfo.STATUS_*.
enum class State : int { kIdle = 1, kBusy = 2, kUnavailable = 3 };
// PrintAttributes.DUPLEX_MODE_*.
constexpr int kOneSide = 1, kLongEdge = 2, kShortEdge = 4;

struct Details {
  State state = State::kIdle;
  std::string description;  // where it is, or its model
  std::vector<Paper> papers;
  size_t paper = 0;  // the usual one
  std::vector<Resolution> resolutions;
  size_t resolution = 0;
  bool color = false, usually_color = false;
  int duplex = kOneSide, usual_duplex = kOneSide;  // those it has, and the usual one
  int max_copies = 1;
  int left = 0, top = 0, right = 0, bottom = 0;  // where it cannot print, in thousandths of an inch, upright
};

struct Ticket {
  std::string printer;
  std::string title;  // for people, in the queue of the printer
  int paper = 0;      // Paper::id
  bool landscape = false;
  Resolution resolution;
  bool color = true;
  int duplex = kOneSide;
  int copies = 1;
  std::string file;  // where a driver that writes one puts it (tools/dev/try-printers.sh), empty for the printer
};

// A document on its way, by one thread at a time. What is not finished is given up.
class Document {
 public:
  virtual ~Document() = default;

  // The part of a page that can be printed, in dots, and where it starts on the paper.
  int width = 0, height = 0, left = 0, top = 0;
  Resolution resolution;
  int copies = 1;  // how many times to send it: 1 when the printer makes the copies itself

  virtual bool start_page() = 0;
  // `rows` lines of `width` pixels (0xAARRGGBB, opaque), from the line `y` on.
  virtual bool band(int y, int rows, const uint32_t* pixels) = 0;
  virtual bool end_page() = 0;
  virtual bool finish() = 0;
};

struct Options {
  enum class Kind { kWindows, kNone, kSimulated };
  struct Simulated {
    std::string name;
    bool color = true;
  };
  Kind kind = Kind::kWindows;
  std::vector<Simulated> printers;
  std::string only, file;  // of Windows: the one there is, empty for all, and where what it writes goes
};
Options parse_options(const char* text);
// Replaces what the environment says, as at the start of a process (unit tests).
void configure(const Options& options);

// Those of now, without a word to any of them; describe asks the driver, which may take its time.
std::vector<Printer> list();
std::optional<Details> describe(const std::string& name);
// Null with the reason.
std::unique_ptr<Document> open(const Ticket& ticket, std::string& why);

// host_printers_windows.cpp.
std::vector<Printer> windows_printers();
std::optional<Details> windows_describe(const std::string& name);
std::unique_ptr<Document> windows_open(const Ticket& ticket, std::string& why);

}  // namespace aa::bridge::printers
