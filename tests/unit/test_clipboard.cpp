// The clipboard of Windows as the one of the device (windows/windowing/windows_clipboard.h). The test has a window
// station of its own, whose clipboard is not the user's.
#include "test.h"
#ifdef _WIN32
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "windows/windowing/drop_target.h"
#include "windows/windowing/windows_clipboard.h"

#include <shlobj.h>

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

// The pixels of the picture that the device gets, one file named image.png; empty when it gets none.
std::vector<uint32_t> picture_read(HWND owner) {
  const auto read = backend::read_windows_clipboard(owner);
  CHECK(read.has_value() && read->text.empty());
  if (read->files.size() != 1) return {};
  const bridge::HostClipFile& f = read->files[0];
  CHECK(f.name == u"image.png" && f.type == "image/png" && f.path.empty());
  bridge::DecodedPng png;
  CHECK(bridge::decode_png_pixels(f.bytes.data(), f.bytes.size(), png));
  CHECK(png.width == 2 && png.height == 2);
  return png.pixels;
}

void check_pictures(HWND owner) {
  // Copied by an application: PNG, and a bitmap for the programs that know nothing else.
  const std::vector<uint32_t> pixels = {0xFFFF0000, 0x8000FF00, 0xFF0000FF, 0xFF102030};
  const auto encoded = bridge::encode_with_platform_codec(bridge::EncodedFormat::kPng, 100, 2, 2, pixels.data());
  CHECK(!encoded.empty());
  bridge::HostClip clip;
  clip.files.push_back({u"image", {}, {}, encoded});
  CHECK(backend::write_windows_clipboard(owner, clip) != 0);
  CHECK(IsClipboardFormatAvailable(RegisterClipboardFormatW(L"PNG")) && IsClipboardFormatAvailable(CF_BITMAP));
  CHECK(picture_read(owner) == pixels);
  CHECK(OpenClipboard(owner));
  const HANDLE h = GetClipboardData(CF_DIBV5);
  CHECK(h != nullptr);
  BITMAPV5HEADER header;
  uint32_t below[2];  // the last line comes first
  const auto* dib = static_cast<const uint8_t*>(GlobalLock(h));
  std::memcpy(&header, dib, sizeof header);
  std::memcpy(below, dib + sizeof header, sizeof below);
  GlobalUnlock(h);
  CloseClipboard();
  CHECK(header.bV5Width == 2 && header.bV5Height == 2 && below[0] == pixels[2] && below[1] == pixels[3]);
  // What is no picture leaves the clipboard as it is.
  clip.files[0].bytes = {1, 2, 3};
  CHECK_EQ(backend::write_windows_clipboard(owner, clip), 0u);
  CHECK(picture_read(owner) == pixels);

  // Another program's bitmap, without PNG: 24 bits, then 32 bits whose fourth byte means nothing, then with colours of
  // a palette, then masks after its header.
  const auto bitmap = [&](WORD bits, DWORD compression, std::vector<uint32_t> words) {
    BITMAPINFOHEADER info{};
    info.biSize = sizeof info;
    info.biWidth = info.biHeight = 2;
    info.biPlanes = 1;
    info.biBitCount = bits;
    info.biCompression = compression;
    if (bits == 8) info.biClrUsed = 2;
    std::string bytes(sizeof info + words.size() * 4, '\0');
    std::memcpy(bytes.data(), &info, sizeof info);
    std::memcpy(bytes.data() + sizeof info, words.data(), words.size() * 4);
    CHECK(OpenClipboard(owner) && EmptyClipboard());
    put_text(CF_DIB, bytes);
    CloseClipboard();
  };
  const std::vector<uint32_t> opaque = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFF102030};
  bitmap(24, BI_RGB, {0x300000FF, 0x00001020, 0x00FF0000, 0x000000FF});
  CHECK(picture_read(owner) == opaque);
  bitmap(32, BI_RGB, {0x0000FF, 0x102030, 0xFF0000, 0x00FF00});
  CHECK(picture_read(owner) == opaque);
  bitmap(8, BI_RGB, {0x00FF0000, 0x000000FF, 0x00000100, 0x00000001});
  CHECK(picture_read(owner) == (std::vector<uint32_t>{0xFF0000FF, 0xFFFF0000, 0xFFFF0000, 0xFF0000FF}));
  bitmap(32, BI_BITFIELDS, {0x0000FF, 0x00FF00, 0xFF0000, 0xFF0000, 0x302010, 0x0000FF, 0x00FF00});
  CHECK(picture_read(owner) == opaque);
  // A bitmap cut short, and a palette longer than it.
  bitmap(32, BI_RGB, {});
  CHECK(picture_read(owner).empty());
  bitmap(8, BI_RGB, {0x00FF0000});
  CHECK(picture_read(owner).empty());
}

void check_files(HWND owner) {
  const std::filesystem::path folder =
      std::filesystem::temp_directory_path() / ("aa-clipboard-" + std::to_string(GetCurrentProcessId()));
  std::filesystem::create_directories(folder / "dossier");
  const std::filesystem::path file = folder / u8"été.txt";
  std::ofstream(file, std::ios::binary) << "pain";
  DROPFILES drop{};
  drop.pFiles = sizeof drop;
  drop.fWide = TRUE;
  std::wstring names = (folder / "dossier").wstring() + L'\0' + file.wstring() + L'\0' + (folder / "absent").wstring() + L'\0';
  std::string bytes(reinterpret_cast<const char*>(&drop), sizeof drop);
  bytes.append(reinterpret_cast<const char*>(names.c_str()), (names.size() + 1) * sizeof(wchar_t));
  CHECK(OpenClipboard(owner) && EmptyClipboard());
  put_text(CF_HDROP, bytes);
  CloseClipboard();
  const auto read = backend::read_windows_clipboard(owner);
  std::error_code ec;
  std::filesystem::remove_all(folder, ec);
  // Neither the folder nor what is not there.
  CHECK(read.has_value() && read->text.empty() && read->files.size() == 1);
  CHECK(read->files[0].name == u"été.txt" && read->files[0].type.empty() && read->files[0].path == file);
}

// What is on the clipboard, dragged over the window as OLE does for a source that lets its data be copied or moved: the
// steps the device hears of, and the effect that the source is told.
struct Dragged {
  std::vector<bridge::HostDrag> steps;
  bridge::HostClip clip;
  DWORD effect = 0;
};
Dragged drag_over(bool taken, bool gives_up) {
  constexpr DWORD kAllowed = DROPEFFECT_COPY | DROPEFFECT_MOVE;
  Dragged out;
  IDropTarget* target = backend::make_drop_target([&](bridge::HostDrag step, POINT at, bridge::HostClip clip) {
    CHECK(step == bridge::HostDrag::kLeave || (at.x == 30 && at.y == 40));
    if (step == bridge::HostDrag::kEnter) out.clip = std::move(clip);
    out.steps.push_back(step);
    return taken;
  });
  IDataObject* data = nullptr;
  CHECK(SUCCEEDED(OleGetClipboard(&data)));
  out.effect = kAllowed;
  CHECK(target->DragEnter(data, MK_LBUTTON, {30, 40}, &out.effect) == S_OK);
  out.effect = kAllowed;
  CHECK(target->DragOver(MK_LBUTTON, {30, 40}, &out.effect) == S_OK);
  if (gives_up || out.effect == DROPEFFECT_NONE) {  // OLE drops nothing where nothing is taken
    target->DragLeave();
  } else {
    out.effect = kAllowed;
    CHECK(target->Drop(data, 0, {30, 40}, &out.effect) == S_OK);
  }
  data->Release();
  CHECK_EQ(target->Release(), 0u);
  return out;
}

void check_drags(HWND owner) {
  using Step = bridge::HostDrag;
  CHECK(SUCCEEDED(OleInitialize(nullptr)));
  CHECK(backend::accept_drops(owner, [](bridge::HostDrag, POINT, bridge::HostClip) { return false; }));
  backend::stop_drops(owner);
  CHECK(backend::write_windows_clipboard(owner, {u"glissé\nlà", u"<i>glissé</i>", false}) != 0);
  Dragged d = drag_over(true, false);
  CHECK_EQ(d.effect, DWORD(DROPEFFECT_COPY));  // never moved: the source keeps it
  CHECK(d.steps == (std::vector<Step>{Step::kEnter, Step::kMove, Step::kDrop}));
  CHECK(d.clip.text == u"glissé\nlà" && d.clip.html == u"<i>glissé</i>" && d.clip.files.empty());
  // Over the bands around the image, and when the user gives up.
  d = drag_over(false, false);
  CHECK(d.effect == DROPEFFECT_NONE && d.steps == (std::vector<Step>{Step::kEnter, Step::kMove, Step::kLeave}));
  d = drag_over(true, true);
  CHECK(d.steps == (std::vector<Step>{Step::kEnter, Step::kMove, Step::kLeave}));
  // What the device cannot read is not told to it.
  CHECK(OpenClipboard(owner) && EmptyClipboard());
  put_text(RegisterClipboardFormatW(L"AnyAndroidTest"), "données");
  CloseClipboard();
  d = drag_over(true, false);
  CHECK(d.effect == DROPEFFECT_NONE && d.steps.empty());
  OleUninitialize();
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
  CHECK(read.has_value() && read->text.empty() && read->files.empty());
  check_pictures(owner);
  check_files(owner);
  check_drags(owner);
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
