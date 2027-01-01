// The clipboard of Windows as the one of the device (windows/windowing/windows_clipboard.h). The test has a window
// station of its own, whose clipboard is not the user's.
#include "test.h"
#ifdef _WIN32
#include <cstdio>
#include <string>
#include <thread>

#include "windows/windowing/windows_clipboard.h"

using namespace aa;

TEST(clipboard_html_format) {
  const std::string data = backend::html_clipboard_data("<b>é</b>");
  CHECK_EQ(data.substr(0, 23), std::string("Version:0.9\r\nStartHTML:"));
  CHECK(backend::html_clipboard_fragment(data) == std::optional<std::string>("<b>é</b>"));
  // Offsets written by another program: out of the data, or without order.
  CHECK(!backend::html_clipboard_fragment("StartFragment:0\r\nEndFragment:900\r\n").has_value());
  CHECK(!backend::html_clipboard_fragment("StartFragment:20\r\nEndFragment:10\r\n").has_value());
  CHECK(!backend::html_clipboard_fragment("StartFragment:-5\r\nEndFragment:10\r\n").has_value());
  CHECK(!backend::html_clipboard_fragment("<b>é</b>").has_value());
}

namespace {

void put_text(UINT format, const std::string& bytes) {
  const HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes.size() + 2);
  char* p = static_cast<char*>(GlobalLock(h));
  bytes.copy(p, bytes.size());
  p[bytes.size()] = p[bytes.size() + 1] = 0;
  GlobalUnlock(h);
  CHECK(SetClipboardData(format, h) != nullptr);
}

void check_clipboard() {
  const HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
  CHECK(owner != nullptr);
  const uint32_t first = backend::windows_clipboard_sequence();
  CHECK(first != 0);
  bridge::HostClip clip{u"une\ndeux\r\n« trois »", u"<i>une</i>", false};
  const uint32_t written = backend::write_windows_clipboard(owner, clip);
  CHECK(written != 0 && written != first);
  CHECK_EQ(backend::windows_clipboard_sequence(), written);
  auto read = backend::read_windows_clipboard(owner);
  CHECK(read.has_value() && read->text == u"une\ndeux\n« trois »" && read->html == u"<i>une</i>" && !read->sensitive);
  CHECK(!IsClipboardFormatAvailable(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing")));
  // As other programs see it: lines of Windows.
  CHECK(OpenClipboard(owner));
  const HANDLE h = GetClipboardData(CF_UNICODETEXT);
  CHECK(std::wstring(static_cast<const wchar_t*>(GlobalLock(h))) == L"une\r\ndeux\r\n« trois »");
  GlobalUnlock(h);
  CloseClipboard();
  // A password, with the marks that keep it out of the history and of the cloud.
  clip = {u"secret", {}, true};
  CHECK(backend::write_windows_clipboard(owner, clip) != written);
  for (const wchar_t* mark : {L"ExcludeClipboardContentFromMonitorProcessing", L"CanIncludeInClipboardHistory", L"CanUploadToCloudClipboard"}) {
    CHECK(IsClipboardFormatAvailable(RegisterClipboardFormatW(mark)));
  }
  read = backend::read_windows_clipboard(owner);
  CHECK(read.has_value() && read->text == u"secret" && read->html.empty() && read->sensitive);
  // Another program's ANSI text; then something that is no text.
  CHECK(OpenClipboard(owner) && EmptyClipboard());
  put_text(CF_TEXT, "ancien programme");
  CloseClipboard();
  read = backend::read_windows_clipboard(owner);
  CHECK(read.has_value() && read->text == u"ancien programme" && !read->sensitive);
  CHECK(OpenClipboard(owner) && EmptyClipboard());
  put_text(RegisterClipboardFormatW(L"AnyAndroidTest"), "données");
  CloseClipboard();
  read = backend::read_windows_clipboard(owner);
  CHECK(read.has_value() && read->text.empty());
  // Emptied by an application.
  backend::write_windows_clipboard(owner, clip);
  CHECK(backend::write_windows_clipboard(owner, {}) != 0);
  CHECK_EQ(CountClipboardFormats(), 0);
  // Another program keeps it: neither read nor written.
  CHECK(OpenClipboard(nullptr));
  bool busy = false;
  std::thread([&] { busy = backend::write_windows_clipboard(owner, clip) == 0; }).join();
  CloseClipboard();
  CHECK(busy);
  DestroyWindow(owner);
}

}  // namespace

TEST(clipboard_of_windows_is_that_of_the_device) {
  const HWINSTA mine = GetProcessWindowStation();
  const HWINSTA station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
  wchar_t name[2][128] = {};
  GetUserObjectInformationW(mine, UOI_NAME, name[0], sizeof name[0], nullptr);
  if (station) GetUserObjectInformationW(station, UOI_NAME, name[1], sizeof name[1], nullptr);
  if (!station || name[1][0] == 0 || std::wstring(name[0]) == name[1] || !SetProcessWindowStation(station)) {
    std::printf("[SKIP] no window station of its own (%lu)\n", GetLastError());
    return;
  }
  std::string failure;
  std::thread([&] {
    const HDESK desktop = CreateDesktopW(L"AnyAndroidTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    try {
      CHECK(desktop != nullptr && SetThreadDesktop(desktop));
      check_clipboard();
    } catch (const std::exception& e) {
      failure = e.what();
    }
  }).join();
  CHECK(SetProcessWindowStation(mine));
  CloseWindowStation(station);
  CHECK_EQ(failure, std::string());
}
#endif
