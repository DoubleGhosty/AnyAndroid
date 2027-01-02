// The printers of Windows: see host_printers.h. The spooler lists them (EnumPrinters), the driver says what each can do
// (DeviceCapabilities, its DEVMODE), and GDI takes the pages.
#include "framework-bridge/host_printers.h"

#ifdef _WIN32
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winspool.h>

namespace aa::bridge::printers {

namespace {

// Dots per inch of what is sent: a page of more would take gigabytes, and the driver enlarges what it is given.
constexpr int kMostDots = 600;

std::wstring wide(const std::string& text) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
  std::wstring out(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n);
  return out;
}

std::string utf8(const wchar_t* text, size_t limit = size_t(-1)) {
  if (!text) return {};
  const size_t size = limit == size_t(-1) ? std::wcslen(text) : wcsnlen(text, limit);
  const int n = WideCharToMultiByte(CP_UTF8, 0, text, int(size), nullptr, 0, nullptr, nullptr);
  std::string out(size_t(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, int(size), out.data(), n, nullptr, nullptr);
  return out;
}

std::string error_text(const char* what) { return std::string(what) + ", erreur " + std::to_string(GetLastError()); }

// A printer open in the spooler, with what it says of itself (PRINTER_INFO_2).
class Opened {
 public:
  explicit Opened(const std::string& name) : name_(wide(name)) {
    if (!OpenPrinterW(name_.data(), &handle_, nullptr)) {
      handle_ = nullptr;
      return;
    }
    DWORD needed = 0;
    GetPrinterW(handle_, 2, nullptr, 0, &needed);
    info_.resize(needed);
    if (needed < sizeof(PRINTER_INFO_2W) || !GetPrinterW(handle_, 2, info_.data(), needed, &needed)) info_.clear();
  }
  ~Opened() {
    if (handle_) ClosePrinter(handle_);
  }
  Opened(const Opened&) = delete;
  Opened& operator=(const Opened&) = delete;

  explicit operator bool() const { return !info_.empty(); }
  const PRINTER_INFO_2W& info() const { return *reinterpret_cast<const PRINTER_INFO_2W*>(info_.data()); }
  const wchar_t* name() const { return name_.c_str(); }

  // DocumentProperties: what the user has set for this printer, then that changed by `edit` and checked by the driver. Empty if
  // the driver does not answer.
  template <typename Edit>
  std::vector<uint8_t> settings(Edit edit) {
    const LONG size = DocumentPropertiesW(nullptr, handle_, name_.data(), nullptr, nullptr, 0);
    if (size < LONG(sizeof(DEVMODEW))) return {};
    std::vector<uint8_t> mode(size_t(size), 0);
    auto* dm = reinterpret_cast<DEVMODEW*>(mode.data());
    if (DocumentPropertiesW(nullptr, handle_, name_.data(), dm, nullptr, DM_OUT_BUFFER) != IDOK) return {};
    edit(*dm);
    if (DocumentPropertiesW(nullptr, handle_, name_.data(), dm, dm, DM_IN_BUFFER | DM_OUT_BUFFER) != IDOK) return {};
    return mode;
  }

  int capability(WORD what) const { return int(DeviceCapabilitiesW(name_.c_str(), info().pPortName, what, nullptr, nullptr)); }

  template <typename T>
  std::vector<T> capabilities(WORD what, size_t per_item = 1) const {
    const int n = capability(what);
    if (n <= 0) return {};
    std::vector<T> out(size_t(n) * per_item);
    const int got = int(DeviceCapabilitiesW(name_.c_str(), info().pPortName, what, reinterpret_cast<wchar_t*>(out.data()), nullptr));
    return got == n ? out : std::vector<T>();
  }

 private:
  std::wstring name_;
  HANDLE handle_ = nullptr;
  std::vector<uint8_t> info_;
};

State state_of(const PRINTER_INFO_2W& info) {
  constexpr DWORD kGone = PRINTER_STATUS_ERROR | PRINTER_STATUS_NOT_AVAILABLE | PRINTER_STATUS_OFFLINE | PRINTER_STATUS_PAUSED |
                          PRINTER_STATUS_PAPER_JAM | PRINTER_STATUS_PAPER_OUT | PRINTER_STATUS_PAPER_PROBLEM | PRINTER_STATUS_NO_TONER |
                          PRINTER_STATUS_DOOR_OPEN | PRINTER_STATUS_USER_INTERVENTION | PRINTER_STATUS_PENDING_DELETION;
  if ((info.Status & kGone) || (info.Attributes & PRINTER_ATTRIBUTE_WORK_OFFLINE)) return State::kUnavailable;
  return info.cJobs > 0 ? State::kBusy : State::kIdle;
}

int thousandths(int dots, int per_inch) { return per_inch > 0 ? int((int64_t(dots) * 1000 + per_inch / 2) / per_inch) : 0; }

class Device final : public Document {
 public:
  Device(HDC dc, int shrink) : dc_(dc), shrink_(shrink) {
    resolution = {GetDeviceCaps(dc, LOGPIXELSX) / shrink, GetDeviceCaps(dc, LOGPIXELSY) / shrink};
    width = GetDeviceCaps(dc, HORZRES) / shrink;
    height = GetDeviceCaps(dc, VERTRES) / shrink;
    left = GetDeviceCaps(dc, PHYSICALOFFSETX) / shrink;
    top = GetDeviceCaps(dc, PHYSICALOFFSETY) / shrink;
  }

  ~Device() override {
    if (started_) AbortDoc(dc_);
    DeleteDC(dc_);
  }

  bool start(const Ticket& ticket) {
    const std::wstring title = wide(ticket.title), named = wide(ticket.file);
    std::wstring file;  // whole: it is another process that writes it
    if (const DWORD size = named.empty() ? 0 : GetFullPathNameW(named.c_str(), 0, nullptr, nullptr)) {
      file.resize(size);
      file.resize(GetFullPathNameW(named.c_str(), size, file.data(), nullptr));
    }
    DOCINFOW doc{};
    doc.cbSize = sizeof doc;
    doc.lpszDocName = title.c_str();
    if (!file.empty()) doc.lpszOutput = file.c_str();
    started_ = StartDocW(dc_, &doc) > 0;
    return started_;
  }

  bool start_page() override {
    if (StartPage(dc_) <= 0) return false;
    SetStretchBltMode(dc_, COLORONCOLOR);
    return true;
  }

  bool band(int y, int rows, const uint32_t* pixels) override {
    if (y < 0 || rows < 1 || y > height - rows) return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -rows;  // from the top
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    const int lines = StretchDIBits(dc_, 0, y * shrink_, width * shrink_, rows * shrink_, 0, 0, width, rows, pixels, &info,
                                    DIB_RGB_COLORS, SRCCOPY);
    return lines != 0 && lines != int(GDI_ERROR);
  }

  bool end_page() override { return EndPage(dc_) > 0; }

  bool finish() override {
    started_ = false;
    return EndDoc(dc_) > 0;
  }

 private:
  const HDC dc_;
  const int shrink_;  // a pixel sent is so many dots
  bool started_ = false;
};

}  // namespace

std::vector<Printer> windows_printers() {
  constexpr DWORD kWhich = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
  // Level 4 reads the registry: no network printer is asked anything.
  std::vector<uint8_t> buffer;
  DWORD needed = 0, count = 0;
  for (int attempt = 0; attempt < 3; attempt++) {
    if (EnumPrintersW(kWhich, nullptr, 4, buffer.data(), DWORD(buffer.size()), &needed, &count)) break;
    count = 0;
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return {};
    buffer.resize(needed);
  }
  wchar_t usual[512] = L"";
  DWORD size = 512;
  if (!GetDefaultPrinterW(usual, &size)) usual[0] = L'\0';
  std::vector<Printer> out;
  const auto* info = reinterpret_cast<const PRINTER_INFO_4W*>(buffer.data());
  for (DWORD i = 0; i < count; i++) out.push_back({utf8(info[i].pPrinterName), std::wcscmp(info[i].pPrinterName, usual) == 0});
  return out;
}

std::optional<Details> windows_describe(const std::string& name) {
  Opened printer(name);
  if (!printer) return std::nullopt;
  // Upright, whichever way the user has it: the edges are those of the paper.
  const std::vector<uint8_t> mode = printer.settings([](DEVMODEW& own) {
    own.dmFields |= DM_ORIENTATION;
    own.dmOrientation = DMORIENT_PORTRAIT;
  });
  if (mode.empty()) return std::nullopt;
  const auto& dm = *reinterpret_cast<const DEVMODEW*>(mode.data());

  Details d;
  d.state = state_of(printer.info());
  d.description = utf8(printer.info().pLocation);
  if (d.description.empty()) d.description = utf8(printer.info().pDriverName);

  constexpr size_t kPaperName = 64;
  const auto ids = printer.capabilities<WORD>(DC_PAPERS);
  const auto sizes = printer.capabilities<POINT>(DC_PAPERSIZE);  // in tenths of a millimetre
  const auto names = printer.capabilities<wchar_t>(DC_PAPERNAMES, kPaperName);
  for (size_t i = 0; i < ids.size() && i < sizes.size() && i * kPaperName < names.size(); i++) {
    Paper paper{ids[i], utf8(&names[i * kPaperName], kPaperName), thousandths(int(sizes[i].x), 254), thousandths(int(sizes[i].y), 254)};
    if (paper.width <= 0 || paper.height <= 0 || paper.name.empty()) continue;  // the size that one types in
    if ((dm.dmFields & DM_PAPERSIZE) && paper.id == dm.dmPaperSize) d.paper = d.papers.size();
    d.papers.push_back(std::move(paper));
  }

  const auto dots = printer.capabilities<LONG>(DC_ENUMRESOLUTIONS, 2);
  for (size_t i = 0; i + 1 < dots.size(); i += 2) {
    if (dots[i] <= 0 || dots[i + 1] <= 0) continue;
    if ((dm.dmFields & DM_YRESOLUTION) && dots[i] == dm.dmPrintQuality && dots[i + 1] == dm.dmYResolution) d.resolution = d.resolutions.size();
    d.resolutions.push_back({int(dots[i]), int(dots[i + 1])});
  }

  d.color = printer.capability(DC_COLORDEVICE) == 1;
  d.usually_color = d.color && !((dm.dmFields & DM_COLOR) && dm.dmColor == DMCOLOR_MONOCHROME);
  if (printer.capability(DC_DUPLEX) == 1) {
    d.duplex = kOneSide | kLongEdge | kShortEdge;
    if (dm.dmFields & DM_DUPLEX) d.usual_duplex = dm.dmDuplex == DMDUP_VERTICAL ? kLongEdge : dm.dmDuplex == DMDUP_HORIZONTAL ? kShortEdge : kOneSide;
  }
  d.max_copies = std::max(1, printer.capability(DC_COPIES));

  if (const HDC dc = CreateICW(L"WINSPOOL", printer.name(), nullptr, &dm)) {
    const int x = GetDeviceCaps(dc, LOGPIXELSX), y = GetDeviceCaps(dc, LOGPIXELSY);
    if (d.resolutions.empty() && x > 0 && y > 0) d.resolutions.push_back({x, y});
    const int left = thousandths(GetDeviceCaps(dc, PHYSICALOFFSETX), x), top = thousandths(GetDeviceCaps(dc, PHYSICALOFFSETY), y);
    const int right = thousandths(GetDeviceCaps(dc, PHYSICALWIDTH) - GetDeviceCaps(dc, HORZRES), x) - left;
    const int bottom = thousandths(GetDeviceCaps(dc, PHYSICALHEIGHT) - GetDeviceCaps(dc, VERTRES), y) - top;
    d.left = std::max(0, left), d.top = std::max(0, top), d.right = std::max(0, right), d.bottom = std::max(0, bottom);
    DeleteDC(dc);
  }
  if (d.papers.empty() || d.resolutions.empty()) return std::nullopt;
  return d;
}

std::unique_ptr<Document> windows_open(const Ticket& ticket, std::string& why) {
  Opened printer(ticket.printer);
  if (!printer) {
    why = error_text("imprimante introuvable");
    return nullptr;
  }
  const bool copies_itself = ticket.copies <= printer.capability(DC_COPIES);
  const std::vector<uint8_t> mode = printer.settings([&](DEVMODEW& dm) {
    dm.dmFields &= ~DWORD(DM_PAPERLENGTH | DM_PAPERWIDTH | DM_FORMNAME);
    dm.dmFields |= DM_PAPERSIZE | DM_ORIENTATION | DM_COPIES | DM_COLLATE | DM_COLOR | DM_DUPLEX;
    dm.dmPaperSize = short(ticket.paper);
    dm.dmOrientation = ticket.landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
    dm.dmCopies = short(copies_itself ? ticket.copies : 1);
    dm.dmCollate = DMCOLLATE_TRUE;
    dm.dmColor = ticket.color ? DMCOLOR_COLOR : DMCOLOR_MONOCHROME;
    dm.dmDuplex = ticket.duplex == kLongEdge ? DMDUP_VERTICAL : ticket.duplex == kShortEdge ? DMDUP_HORIZONTAL : DMDUP_SIMPLEX;
    if (ticket.resolution.x > 0 && ticket.resolution.y > 0) {
      dm.dmFields |= DM_PRINTQUALITY | DM_YRESOLUTION;
      dm.dmPrintQuality = short(ticket.resolution.x);
      dm.dmYResolution = short(ticket.resolution.y);
    }
  });
  if (mode.empty()) {
    why = error_text("pilote muet");
    return nullptr;
  }
  const auto& dm = *reinterpret_cast<const DEVMODEW*>(mode.data());
  const HDC dc = CreateDCW(L"WINSPOOL", printer.name(), nullptr, &dm);
  if (!dc) {
    why = error_text("CreateDC");
    return nullptr;
  }
  const int dots = std::max(GetDeviceCaps(dc, LOGPIXELSX), GetDeviceCaps(dc, LOGPIXELSY));
  auto document = std::make_unique<Device>(dc, std::max(1, (dots + kMostDots - 1) / kMostDots));
  document->copies = copies_itself ? 1 : ticket.copies;
  if (document->width <= 0 || document->height <= 0) {
    why = "aucune zone à imprimer";
    return nullptr;
  }
  if (!document->start(ticket)) {
    why = error_text("StartDoc");
    return nullptr;
  }
  return document;
}

}  // namespace aa::bridge::printers

#else

namespace aa::bridge::printers {

std::vector<Printer> windows_printers() { return {}; }
std::optional<Details> windows_describe(const std::string&) { return std::nullopt; }
std::unique_ptr<Document> windows_open(const Ticket&, std::string&) { return nullptr; }

}  // namespace aa::bridge::printers

#endif
