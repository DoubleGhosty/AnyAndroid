// The printers of the device and the simulated ones: see host_printers.h.
#include "framework-bridge/host_printers.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <string_view>
#include <utility>

namespace aa::bridge::printers {

namespace {

// --- The simulated printers --------------------------------------------------------------------------------

constexpr int kDots = 100, kMargin = 250;  // dots per inch, and a quarter of an inch
const std::array<Paper, 2> kPapers = {{{9, "A4", 8268, 11693}, {1, "Letter", 8500, 11000}}};

// Says of each page the colours of the middle of its upper and lower halves, and how many bands it came in.
class Simulated final : public Document {
 public:
  Simulated(const Ticket& ticket, const Paper& paper) : ticket_(ticket), paper_(paper) {
    const int across = ticket.landscape ? paper.height : paper.width, down = ticket.landscape ? paper.width : paper.height;
    resolution = {kDots, kDots};
    left = top = kMargin * kDots / 1000;
    width = across * kDots / 1000 - 2 * left;
    height = down * kDots / 1000 - 2 * top;
    page_.resize(size_t(width) * size_t(height));
  }

  ~Simulated() override {
    if (!finished_) say("abandonné après " + std::to_string(pages_) + " page(s)");
  }

  bool start_page() override {
    std::fill(page_.begin(), page_.end(), 0xFFFFFFFFu);
    return true;
  }

  bool band(int y, int rows, const uint32_t* pixels) override {
    if (y < 0 || rows < 1 || y > height - rows) return false;
    std::copy_n(pixels, size_t(width) * size_t(rows), page_.begin() + std::ptrdiff_t(y) * width);
    return true;
  }

  bool end_page() override {
    ++pages_;
    say("page " + std::to_string(pages_) + " : " + color(0, 0) + " au coin, " + color(width / 2, height / 4) + " en haut, " +
        color(width / 2, height * 3 / 4) + " en bas");
    return true;
  }

  bool finish() override {
    finished_ = true;
    std::ostringstream text;
    text << "« " << ticket_.title << " », " << pages_ << " page(s), " << paper_.name << (ticket_.landscape ? " couché" : "") << ", "
         << width << " x " << height << " points, " << (ticket_.color ? "couleur" : "gris")
         << (ticket_.duplex == kLongEdge ? ", recto verso" : ticket_.duplex == kShortEdge ? ", recto verso par le petit côté" : "")
         << ", " << ticket_.copies << " exemplaire(s)";
    say(text.str());
    return true;
  }

 private:
  void say(const std::string& text) const {
    std::printf("imprimante %s : %s\n", ticket_.printer.c_str(), text.c_str());
    std::fflush(stdout);
  }

  std::string color(int x, int y) const {
    char text[16];
    std::snprintf(text, sizeof text, "#%06X", unsigned(page_[size_t(y) * size_t(width) + size_t(x)] & 0xFFFFFF));
    return text;
  }

  const Ticket ticket_;
  const Paper paper_;
  std::vector<uint32_t> page_;
  int pages_ = 0;
  bool finished_ = false;
};

std::mutex g_mutex;
std::optional<Options> g_options;

Options current() {
  const std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_options) g_options = parse_options(std::getenv("AA_HOST_PRINTERS"));
  return *g_options;
}

bool allowed(const Options& options, const std::string& name) { return options.only.empty() || options.only == name; }

const Options::Simulated* find(const Options& options, const std::string& name) {
  for (const auto& p : options.printers) {
    if (p.name == name) return &p;
  }
  return nullptr;
}

}  // namespace

Options parse_options(const char* text) {
  Options options;
  if (!text || !*text) return options;
  constexpr std::string_view kOne = "windows:";
  if (const std::string_view all(text); all.substr(0, kOne.size()) == kOne) {
    const size_t bar = all.find('|');
    options.only = all.substr(kOne.size(), bar == all.npos ? bar : bar - kOne.size());
    if (bar != all.npos) options.file = all.substr(bar + 1);
    if (options.only.empty()) options = {Options::Kind::kNone, {}, {}, {}};
    return options;
  }
  options.kind = Options::Kind::kSimulated;
  std::istringstream words(text);
  for (std::string word; words >> word;) {
    const size_t colon = word.find(':');
    Options::Simulated printer{word.substr(0, colon), colon == word.npos};
    if (printer.name.empty() || (colon != word.npos && word.substr(colon) != ":gray") || find(options, printer.name)) {
      options.printers.clear();
      break;
    }
    options.printers.push_back(std::move(printer));
  }
  if (options.printers.empty() || (options.printers.size() == 1 && options.printers[0].name == "none")) {
    options.kind = Options::Kind::kNone;
    options.printers.clear();
  }
  return options;
}

void configure(const Options& options) {
  const std::lock_guard<std::mutex> lock(g_mutex);
  g_options = options;
}

std::vector<Printer> list() {
  const Options options = current();
  std::vector<Printer> out;
  if (options.kind == Options::Kind::kWindows) {
    out = windows_printers();
    if (!options.only.empty()) out.erase(std::remove_if(out.begin(), out.end(), [&](const Printer& p) { return p.name != options.only; }), out.end());
    return out;
  }
  for (const auto& p : options.printers) out.push_back({p.name, out.empty()});
  return out;
}

std::optional<Details> describe(const std::string& name) {
  const Options options = current();
  if (options.kind == Options::Kind::kWindows) return allowed(options, name) ? windows_describe(name) : std::nullopt;
  const auto* printer = find(options, name);
  if (!printer) return std::nullopt;
  Details d;
  d.description = "Simulée";
  d.papers.assign(kPapers.begin(), kPapers.end());
  d.resolutions = {{kDots, kDots}};
  d.color = d.usually_color = printer->color;
  d.duplex = kOneSide | kLongEdge | kShortEdge;
  d.max_copies = 99;
  d.left = d.top = d.right = d.bottom = kMargin;
  return d;
}

std::unique_ptr<Document> open(const Ticket& ticket, std::string& why) {
  const Options options = current();
  if (options.kind == Options::Kind::kWindows) {
    if (!allowed(options, ticket.printer)) {
      why = "imprimante écartée par AA_HOST_PRINTERS";
      return nullptr;
    }
    Ticket given = ticket;
    if (given.file.empty()) given.file = options.file;
    return windows_open(given, why);
  }
  const auto paper = std::find_if(kPapers.begin(), kPapers.end(), [&](const Paper& p) { return p.id == ticket.paper; });
  if (!find(options, ticket.printer) || paper == kPapers.end()) {
    why = "imprimante ou papier inconnus";
    return nullptr;
  }
  return std::make_unique<Simulated>(ticket, *paper);
}

}  // namespace aa::bridge::printers
