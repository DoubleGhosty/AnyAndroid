#include "windows/windowing/windows_clipboard.h"

#include <charconv>
#include <cstdio>
#include <cstring>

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

std::optional<std::string> bytes_of(UINT format) {
  if (format == 0 || !IsClipboardFormatAvailable(format)) return std::nullopt;
  const HANDLE h = GetClipboardData(format);
  const void* p = h ? GlobalLock(h) : nullptr;
  if (!p) return std::nullopt;
  std::optional<std::string> bytes;
  if (const size_t size = GlobalSize(h); size <= kMaxBytes) bytes.emplace(static_cast<const char*>(p), size);
  GlobalUnlock(h);
  return bytes;
}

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
  bridge::HostClip clip;
  if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return clip;  // ANSI text has it too: Windows converts it
  const OpenedClipboard clipboard(owner);
  if (!clipboard) return std::nullopt;
  const std::optional<std::string> text = bytes_of(CF_UNICODETEXT);
  if (!text) return clip;
  for (size_t i = 0; i + 1 < text->size(); i += 2) {
    char16_t c;
    std::memcpy(&c, text->data() + i, 2);
    if (c == 0) break;
    if (c == u'\n' && !clip.text.empty() && clip.text.back() == u'\r') clip.text.pop_back();
    clip.text.push_back(c);
  }
  if (clip.text.empty()) return clip;
  if (auto html = bytes_of(html_format())) {
    if (const auto fragment = html_clipboard_fragment(std::string_view(*html).substr(0, html->find('\0')))) {
      clip.html = text::utf8_to_utf16(*fragment);
    }
  }
  const auto refused = [](UINT format) {
    const auto value = bytes_of(format);
    return value && value->size() >= 4 && value->compare(0, 4, std::string(4, '\0')) == 0;
  };
  clip.sensitive = IsClipboardFormatAvailable(excluded_format()) || refused(history_format());
  return clip;
}

uint32_t write_windows_clipboard(HWND owner, const bridge::HostClip& clip) {
  uint32_t written = 0;
  {
    const OpenedClipboard clipboard(owner);
    if (!clipboard || !EmptyClipboard()) return 0;
    if (!clip.text.empty()) {
      // The marks first: no program sees the text without them.
      const DWORD no = 0;
      if (clip.sensitive && !(put(excluded_format(), &no, sizeof no) && put(history_format(), &no, sizeof no) &&
                              put(cloud_format(), &no, sizeof no))) {
        return windows_clipboard_sequence();
      }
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
