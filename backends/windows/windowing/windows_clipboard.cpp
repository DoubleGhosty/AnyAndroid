#include "windows/windowing/windows_clipboard.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <system_error>
#include <utility>
#include <vector>

#include <shlobj.h>

#include "common/text.h"

namespace aa::backend {

namespace {

constexpr size_t kMaxBytes = size_t(128) << 20;  // EmulatorClipboardMonitor.MAX_CLIPBOARD_BYTES

UINT html_format() {
  static const UINT f = RegisterClipboardFormatW(L"HTML Format");
  return f;
}
// What programs that copy passwords add to them (Microsoft, "Clipboard Formats": cloud clipboard and history).
UINT excluded_format() {
  static const UINT f = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
  return f;
}
UINT history_format() {
  static const UINT f = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
  return f;
}
UINT cloud_format() {
  static const UINT f = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
  return f;
}

// What Chrome, Office and the image editors add to a bitmap, whose transparency it keeps.
UINT png_format() {
  static const UINT f = RegisterClipboardFormatW(L"PNG");
  return f;
}

// The clipboard, one program at a time: another one keeps it for an instant.
class OpenedClipboard {
 public:
  explicit OpenedClipboard(HWND owner) {
    for (int i = 0; i < 20 && !open_; ++i) {
      if (i) Sleep(10);
      open_ = OpenClipboard(owner) != FALSE;
    }
  }
  ~OpenedClipboard() {
    if (open_) CloseClipboard();
  }
  OpenedClipboard(const OpenedClipboard&) = delete;
  OpenedClipboard& operator=(const OpenedClipboard&) = delete;
  explicit operator bool() const { return open_; }

 private:
  bool open_ = false;
};

std::optional<std::string> bytes_in(HGLOBAL h) {
  const void* p = h ? GlobalLock(h) : nullptr;
  if (!p) return std::nullopt;
  std::optional<std::string> bytes;
  if (const size_t size = GlobalSize(h); size <= kMaxBytes) bytes.emplace(static_cast<const char*>(p), size);
  GlobalUnlock(h);
  return bytes;
}

std::optional<std::string> bytes_of(UINT format) { return bytes_in(GetClipboardData(format)); }

bool put(UINT format, const void* data, size_t size) {
  if (format == 0) return false;
  const HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, size);
  void* p = h ? GlobalLock(h) : nullptr;
  if (!p) {
    if (h) GlobalFree(h);
    return false;
  }
  std::memcpy(p, data, size);
  GlobalUnlock(h);
  if (SetClipboardData(format, h)) return true;  // the clipboard owns the memory
  GlobalFree(h);
  return false;
}

// The PNG file at the start of the memory, which Windows may have made longer; empty when it is none.
std::vector<uint8_t> png_at_start(std::string_view data) {
  constexpr std::string_view kSignature = "\x89PNG\r\n\x1a\n";
  if (!data.starts_with(kSignature)) return {};
  for (size_t at = kSignature.size(); data.size() - at >= 12;) {
    const auto byte = [&](size_t i) { return size_t(uint8_t(data[at + i])); };
    const size_t length = byte(0) << 24 | byte(1) << 16 | byte(2) << 8 | byte(3);
    if (length > data.size() - at - 12) return {};
    const bool end = data.substr(at + 4, 4) == "IEND";
    at += length + 12;
    if (end) return {data.begin(), data.begin() + ptrdiff_t(at)};
  }
  return {};
}

// CF_DIB or CF_DIBV5, a bitmap file without its first header, as a PNG.
std::vector<uint8_t> png_of_bitmap(std::string_view dib) {
  BITMAPINFOHEADER h;
  if (dib.size() < sizeof h) return {};
  std::memcpy(&h, dib.data(), sizeof h);
  if (h.biSize < sizeof h || h.biSize > dib.size() || h.biBitCount > 32) return {};
  size_t pixels = h.biSize;
  if (h.biSize == sizeof h && h.biCompression == BI_BITFIELDS) pixels += 3 * sizeof(DWORD);
  const size_t palette = h.biClrUsed ? h.biClrUsed : h.biBitCount && h.biBitCount <= 8 ? size_t(1) << h.biBitCount : 0;
  pixels += palette * sizeof(RGBQUAD);
  if (palette > 256 || pixels > dib.size()) return {};
  BITMAPFILEHEADER file{};
  file.bfType = 0x4D42;  // "BM"
  file.bfSize = DWORD(sizeof file + dib.size());
  file.bfOffBits = DWORD(sizeof file + pixels);
  std::vector<uint8_t> bmp(sizeof file + dib.size());
  std::memcpy(bmp.data(), &file, sizeof file);
  std::memcpy(bmp.data() + sizeof file, dib.data(), dib.size());
  bridge::DecodedImage image;
  if (!bridge::decode_with_platform_codec(bmp.data(), bmp.size(), image)) return {};
  // A program that leaves the fourth byte at 0 has no transparency in mind.
  bool opaque = true;
  for (const uint32_t p : image.pixels) opaque = opaque && p >> 24 == 0;
  if (opaque) {
    for (uint32_t& p : image.pixels) p |= 0xFF000000u;
  }
  return bridge::encode_with_platform_codec(bridge::EncodedFormat::kPng, 100, image.width, image.height, image.pixels.data());
}

// The paths of CF_HDROP (DROPFILES), folders included.
std::vector<std::filesystem::path> dropped_paths(const std::string& bytes) {
  DROPFILES head;
  if (bytes.size() < sizeof head) return {};
  std::memcpy(&head, bytes.data(), sizeof head);
  std::vector<std::filesystem::path> paths;
  const size_t width = head.fWide ? sizeof(wchar_t) : 1;
  std::wstring name;
  for (size_t at = head.pFiles; at <= bytes.size() && bytes.size() - at >= width; at += width) {
    wchar_t c = 0;
    std::memcpy(&c, bytes.data() + at, width);
    if (c != 0) {
      name.push_back(c);
      continue;
    }
    if (name.empty()) break;  // an empty name ends the list
    if (!head.fWide) {
      const std::string ansi(name.begin(), name.end());
      name.assign(size_t(MultiByteToWideChar(CP_ACP, 0, ansi.data(), int(ansi.size()), nullptr, 0)), L'\0');
      MultiByteToWideChar(CP_ACP, 0, ansi.data(), int(ansi.size()), name.data(), int(name.size()));
    }
    paths.emplace_back(std::exchange(name, {}));
  }
  return paths;
}

std::vector<bridge::HostClipFile> files_of(const std::vector<std::filesystem::path>& paths) {
  constexpr size_t kMost = 100;
  std::vector<bridge::HostClipFile> files;
  for (const std::filesystem::path& path : paths) {
    std::error_code ec;
    if (files.size() < kMost && std::filesystem::is_regular_file(path, ec)) {
      files.push_back({path.filename().u16string(), {}, path, {}});
    }
  }
  return files;
}

// What another program offers, on the clipboard or in a drag: its formats, the first one the best, and their bytes.
struct Offer {
  std::vector<UINT> formats;
  std::function<std::optional<std::string>(UINT format)> bytes;
  std::string get(UINT format) const {
    const bool has = std::find(formats.begin(), formats.end(), format) != formats.end();
    return has ? bytes(format).value_or(std::string()) : std::string();
  }
};
// What is taken of it while that program waits; clip_of does the rest.
struct Taken {
  bridge::HostClip clip;
  std::vector<std::filesystem::path> paths;
  std::string png, bitmap;
};

Taken take(const Offer& offer) {
  Taken out;
  const auto refused = [&](UINT format) { return offer.get(format).starts_with(std::string_view("\0\0\0\0", 4)); };
  out.clip.sensitive = std::find(offer.formats.begin(), offer.formats.end(), excluded_format()) != offer.formats.end() ||
                       refused(history_format());
  const std::string text = offer.get(CF_UNICODETEXT);
  for (size_t i = 0; i + 1 < text.size(); i += 2) {
    char16_t c;
    std::memcpy(&c, text.data() + i, 2);
    if (c == 0) break;
    if (c == u'\n' && !out.clip.text.empty() && out.clip.text.back() == u'\r') out.clip.text.pop_back();
    out.clip.text.push_back(c);
  }
  if (!out.clip.text.empty()) {
    const std::string html = offer.get(html_format());
    if (const auto fragment = html_clipboard_fragment(std::string_view(html).substr(0, html.find('\0')))) {
      out.clip.html = text::utf8_to_utf16(*fragment);
    }
    return out;
  }
  out.paths = dropped_paths(offer.get(CF_HDROP));
  if (out.paths.empty()) out.png = offer.get(png_format());
  if (!out.paths.empty() || !out.png.empty()) return out;
  for (const UINT format : offer.formats) {
    if (format != CF_DIB && format != CF_DIBV5) continue;
    out.bitmap = offer.get(format);  // that of its program, not the one that Windows makes of it
    break;
  }
  return out;
}

bridge::HostClip clip_of(Taken taken) {
  taken.clip.files = files_of(taken.paths);
  std::vector<uint8_t> picture = png_at_start(taken.png);
  if (picture.empty() && !taken.bitmap.empty()) picture = png_of_bitmap(taken.bitmap);
  if (!picture.empty()) taken.clip.files.push_back({u"image.png", "image/png", {}, std::move(picture)});
  return std::move(taken.clip);
}

// A picture as the programs of Windows take it: PNG, and a bitmap with its transparency (CF_DIBV5).
struct WindowsPicture {
  std::vector<uint8_t> png, dib;
};
std::optional<WindowsPicture> windows_picture(const std::vector<uint8_t>& bytes) {
  WindowsPicture out;
  bridge::DecodedPng png;
  if (bridge::decode_png_pixels(bytes.data(), bytes.size(), png)) {
    out.png = bytes;
  } else {
    bridge::DecodedImage image;
    if (!bridge::decode_with_platform_codec(bytes.data(), bytes.size(), image)) return std::nullopt;
    png = {image.width, image.height, std::move(image.pixels)};
    out.png = bridge::encode_with_platform_codec(bridge::EncodedFormat::kPng, 100, png.width, png.height, png.pixels.data());
  }
  BITMAPV5HEADER h{};
  h.bV5Size = sizeof h;
  h.bV5Width = LONG(png.width);
  h.bV5Height = LONG(png.height);  // from the bottom up
  h.bV5Planes = 1;
  h.bV5BitCount = 32;
  h.bV5Compression = BI_BITFIELDS;
  h.bV5RedMask = 0xFF0000, h.bV5GreenMask = 0xFF00, h.bV5BlueMask = 0xFF, h.bV5AlphaMask = 0xFF000000;
  h.bV5CSType = 0x73524742;  // LCS_sRGB
  h.bV5Intent = LCS_GM_IMAGES;
  const size_t row = size_t(png.width) * 4;
  out.dib.resize(sizeof h + row * png.height);
  std::memcpy(out.dib.data(), &h, sizeof h);
  for (uint32_t y = 0; y < png.height; ++y) {
    std::memcpy(out.dib.data() + sizeof h + row * (png.height - 1 - y), png.pixels.data() + size_t(png.width) * y, row);
  }
  return out;
}

// The offset after `name` in the header of "HTML Format".
std::optional<size_t> header_offset(std::string_view data, std::string_view name) {
  size_t at = data.find(name);
  if (at == std::string_view::npos) return std::nullopt;
  size_t value = 0;
  const char* begin = data.data() + at + name.size();
  const auto r = std::from_chars(begin, data.data() + data.size(), value);
  return r.ec == std::errc() ? std::optional(value) : std::nullopt;
}

}  // namespace

std::string html_clipboard_data(std::string_view fragment) {
  const std::string before = "<html><body>\r\n<!--StartFragment-->", after = "<!--EndFragment-->\r\n</body></html>";
  constexpr char kHeader[] = "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n";
  char header[128];
  const size_t start = size_t(std::snprintf(header, sizeof header, kHeader, size_t(0), size_t(0), size_t(0), size_t(0)));
  const size_t from = start + before.size(), to = from + fragment.size();
  std::snprintf(header, sizeof header, kHeader, start, to + after.size(), from, to);
  return header + before + std::string(fragment) + after;
}

std::optional<std::string> html_clipboard_fragment(std::string_view data) {
  const auto from = header_offset(data, "StartFragment:"), to = header_offset(data, "EndFragment:");
  if (!from || !to || *from > *to || *to > data.size()) return std::nullopt;
  return std::string(data.substr(*from, *to - *from));
}

uint32_t windows_clipboard_sequence() {
  return GetClipboardSequenceNumber() + 1;  // a session starts at 0
}

std::optional<bridge::HostClip> read_windows_clipboard(HWND owner) {
  if (CountClipboardFormats() == 0) return bridge::HostClip{};
  Taken taken;
  {
    const OpenedClipboard clipboard(owner);
    if (!clipboard) return std::nullopt;
    Offer offer{{}, bytes_of};  // the formats that Windows makes of others included
    for (UINT format = 0; (format = EnumClipboardFormats(format)) != 0;) offer.formats.push_back(format);
    taken = take(offer);
  }
  return clip_of(std::move(taken));
}

bridge::HostClip read_data_object(IDataObject* data) {
  Offer offer;
  IEnumFORMATETC* formats = nullptr;
  if (SUCCEEDED(data->EnumFormatEtc(DATADIR_GET, &formats)) && formats) {
    for (FORMATETC f; formats->Next(1, &f, nullptr) == S_OK;) {
      offer.formats.push_back(f.cfFormat);
      if (f.ptd) CoTaskMemFree(f.ptd);
    }
    formats->Release();
  }
  offer.bytes = [data](UINT format) -> std::optional<std::string> {
    FORMATETC f{CLIPFORMAT(format), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium{};
    if (FAILED(data->GetData(&f, &medium))) return std::nullopt;
    std::optional<std::string> bytes;
    if (medium.tymed == TYMED_HGLOBAL) bytes = bytes_in(medium.hGlobal);
    ReleaseStgMedium(&medium);
    return bytes;
  };
  return clip_of(take(offer));
}

uint32_t write_windows_clipboard(HWND owner, const bridge::HostClip& clip) {
  std::optional<WindowsPicture> picture;
  if (!clip.files.empty() && !(picture = windows_picture(clip.files[0].bytes))) return 0;
  uint32_t written = 0;
  {
    const OpenedClipboard clipboard(owner);
    if (!clipboard || !EmptyClipboard()) return 0;
    if (!clip.text.empty() || picture) {
      // The marks first: no program sees the clip without them.
      const DWORD no = 0;
      if (clip.sensitive && !(put(excluded_format(), &no, sizeof no) && put(history_format(), &no, sizeof no) &&
                              put(cloud_format(), &no, sizeof no))) {
        return windows_clipboard_sequence();
      }
    }
    if (picture) {
      if (!picture->png.empty()) put(png_format(), picture->png.data(), picture->png.size());
      put(CF_DIBV5, picture->dib.data(), picture->dib.size());
    }
    if (!clip.text.empty()) {
      std::u16string lines;
      for (size_t i = 0; i < clip.text.size(); ++i) {
        if (clip.text[i] == u'\n' && (i == 0 || clip.text[i - 1] != u'\r')) lines.push_back(u'\r');
        lines.push_back(clip.text[i]);
      }
      put(CF_UNICODETEXT, lines.c_str(), (lines.size() + 1) * sizeof(char16_t));
      if (!clip.html.empty()) {
        const std::string html = html_clipboard_data(text::utf16_to_utf8(clip.html));
        put(html_format(), html.c_str(), html.size() + 1);
      }
    }
    written = windows_clipboard_sequence();
  }
  // Closing it may change the number (the formats Windows adds); another program's change is not ours.
  return GetClipboardOwner() == owner ? windows_clipboard_sequence() : written;
}

}  // namespace aa::backend
