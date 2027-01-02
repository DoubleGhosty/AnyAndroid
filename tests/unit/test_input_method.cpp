// The input methods of Windows over the device's screen (frame_window.cpp, input_method.h): a real window on a desktop that
// nobody sees, in a process of its own, with the composition that an input method would have written in its context.
#ifdef _WIN32
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "child_program.h"
#include "common/text.h"
#include "test.h"
#include "windows/windowing/frame_window.h"

using namespace aa;

// What an input method sees of a context (the DDK's immdev.h).
struct InputContext {
  HWND window;
  BOOL open;
  POINT status, soft_keyboard;
  DWORD conversion, sentence;
  LOGFONTW font;
  COMPOSITIONFORM composition;
  CANDIDATEFORM candidates[4];
  HANDLE strings;
};
struct CompositionStrings {
  DWORD size, reading[6];
  DWORD attributes_length, attributes_offset, clauses_length, clauses_offset, text_length, text_offset;
  DWORD caret, delta, result_reading[4], result_clauses[2], result_length, result_offset, unused[2];
};
extern "C" {
InputContext* WINAPI ImmLockIMC(HIMC);
BOOL WINAPI ImmUnlockIMC(HIMC);
HANDLE WINAPI ImmCreateIMCC(DWORD);
HANDLE WINAPI ImmReSizeIMCC(HANDLE, DWORD);
void* WINAPI ImmLockIMCC(HANDLE);
BOOL WINAPI ImmUnlockIMCC(HANDLE);
}

namespace {

constexpr int kSkipped = 77;

bool write_composition(HIMC context, const std::u16string& text, const std::string& attributes, int caret,
                       const std::u16string& result) {
  InputContext* c = ImmLockIMC(context);
  if (!c) return false;
  constexpr DWORD kSize = 512;
  c->strings = c->strings ? ImmReSizeIMCC(c->strings, kSize) : ImmCreateIMCC(kSize);
  auto* bytes = static_cast<char*>(ImmLockIMCC(c->strings));
  if (bytes) {
    std::memset(bytes, 0, kSize);
    CompositionStrings s{};
    s.size = kSize;
    s.attributes_length = DWORD(attributes.size());
    s.attributes_offset = 128;
    s.text_length = DWORD(text.size());
    s.text_offset = 192;
    s.caret = DWORD(caret);
    s.result_length = DWORD(result.size());
    s.result_offset = 320;
    std::memcpy(bytes, &s, sizeof s);
    std::memcpy(bytes + s.attributes_offset, attributes.data(), attributes.size());
    std::memcpy(bytes + s.text_offset, text.data(), text.size() * 2);
    std::memcpy(bytes + s.result_offset, result.data(), result.size() * 2);
    ImmUnlockIMCC(c->strings);
  }
  ImmUnlockIMC(context);
  return bytes != nullptr;
}

struct Seen {
  std::mutex lock;
  std::string told;
  void add(const std::string& what) {
    std::lock_guard<std::mutex> guard(lock);
    told += (told.empty() ? "" : " | ") + what;
  }
  std::string take() {
    std::lock_guard<std::mutex> guard(lock);
    return std::exchange(told, {});
  }
};

void check_window() {
  constexpr LPARAM kComposed = GCS_COMPSTR | GCS_COMPATTR | GCS_CURSORPOS;
  Seen seen;
  backend::FrameWindow screen(u"essai", 100, 200);
  CHECK(screen.ok());
  backend::FrameWindow::FrameInput in;
  in.text = [&](std::u16string t) { seen.add("texte " + text::utf16_to_utf8(t)); };
  in.compose = [&](backend::Composition c) {
    seen.add("compose " + text::utf16_to_utf8(c.text) + " " + std::to_string(c.caret) + " " + std::to_string(c.target_start) +
             "-" + std::to_string(c.target_end));
  };
  in.touch = [&](int32_t action, float, float) { seen.add("doigt " + std::to_string(action)); };
  screen.set_input(std::move(in));
  const HWND window = FindWindowW(L"AnyAndroidScreen", nullptr);
  CHECK(window != nullptr);
  const auto editor = [&](bridge::HostEditor e) {
    screen.set_editor(std::move(e));
    SendMessageW(window, WM_APP + 4, 0, 0);  // kEditorMsg, which set_editor posts: now, and again later to no effect
  };
  const auto has_context = [&] {
    const HIMC c = ImmGetContext(window);
    if (c) ImmReleaseContext(window, c);
    return c != nullptr;
  };

  // No editor, or one that takes no composed text: the keys are the application's.
  editor({});
  CHECK(!has_context());
  editor({true, false, 1, {}, {}});
  CHECK(!has_context());
  editor({true, true, 2, bridge::HostEditor::Area{50, 100, 50, 110}, {}});
  const HIMC context = ImmGetContext(window);
  CHECK(context != nullptr);

  // The caret of the editor is that of the window, and the candidates go below it.
  RECT client;
  GetClientRect(window, &client);
  const LONG middle = client.bottom / 2, left = client.right / 2;
  CANDIDATEFORM candidates{};
  CHECK(ImmGetCandidateWindow(context, 0, &candidates));
  CHECK_EQ(candidates.dwStyle, DWORD(CFS_EXCLUDE));
  CHECK(std::abs(candidates.rcArea.top - middle) <= 1 && std::abs(candidates.rcArea.left - left) <= 1);
  CHECK(candidates.ptCurrentPos.y == candidates.rcArea.bottom && candidates.rcArea.bottom > candidates.rcArea.top);
  GUITHREADINFO info{};
  info.cbSize = sizeof info;
  CHECK(GetGUIThreadInfo(GetWindowThreadProcessId(window, nullptr), &info));
  if (info.hwndFocus == window) CHECK(info.hwndCaret == window && info.rcCaret.top == candidates.rcArea.top);

  // A text composed, converted, then given for good.
  SendMessageW(window, WM_IME_STARTCOMPOSITION, 0, 0);
  CHECK(write_composition(context, u"に", std::string("\0", 1), 1, u""));
  SendMessageW(window, WM_IME_COMPOSITION, 0, kComposed);
  CHECK(write_composition(context, u"日本語", "\2\1\1", 0, u""));
  SendMessageW(window, WM_IME_COMPOSITION, 0, kComposed);
  CHECK_EQ(seen.take(), std::string("compose に 1 0-0 | compose 日本語 0 1-3"));
  CHECK(write_composition(context, u"", "", 0, u"日本語"));
  SendMessageW(window, WM_IME_COMPOSITION, 0, GCS_RESULTSTR);
  SendMessageW(window, WM_IME_ENDCOMPOSITION, 0, 0);
  CHECK_EQ(seen.take(), std::string("texte 日本語"));
  // A Korean syllable is given with the next one that begins.
  CHECK(write_composition(context, u"그", std::string("\0", 1), 1, u"한"));
  SendMessageW(window, WM_IME_COMPOSITION, 0, GCS_RESULTSTR | kComposed);
  CHECK_EQ(seen.take(), std::string("texte 한 | compose 그 1 0-0"));
  // Given up, by either message.
  SendMessageW(window, WM_IME_COMPOSITION, 0, 0);
  SendMessageW(window, WM_IME_ENDCOMPOSITION, 0, 0);
  CHECK_EQ(seen.take(), std::string("compose  0 0-0"));
  SendMessageW(window, WM_IME_COMPOSITION, 0, kComposed);
  SendMessageW(window, WM_IME_ENDCOMPOSITION, 0, 0);
  CHECK_EQ(seen.take(), std::string("compose 그 1 0-0 | compose  0 0-0"));

  // Where a composed character is; past them, the caret.
  editor({true, true, 2, bridge::HostEditor::Area{50, 100, 50, 110}, {{0, 50, 10, 60}, {10, 50, 20, 60}}});
  IMECHARPOSITION asked{};
  asked.dwSize = sizeof asked;
  asked.dwCharPos = 1;
  CHECK(SendMessageW(window, WM_IME_REQUEST, IMR_QUERYCHARPOSITION, reinterpret_cast<LPARAM>(&asked)) != 0);
  ScreenToClient(window, &asked.pt);
  CHECK(std::abs(asked.pt.x - client.right / 10) <= 1 && std::abs(asked.pt.y - client.bottom / 4) <= 1);
  CHECK(std::abs(int(asked.cLineHeight) - int(client.bottom / 20)) <= 1);
  asked.dwCharPos = 2;
  CHECK(SendMessageW(window, WM_IME_REQUEST, IMR_QUERYCHARPOSITION, reinterpret_cast<LPARAM>(&asked)) != 0);
  ScreenToClient(window, &asked.pt);
  CHECK(std::abs(asked.pt.y - middle) <= 1);

  // Another editor: what was being composed is not for it.
  SendMessageW(window, WM_IME_COMPOSITION, 0, kComposed);
  seen.take();
  editor({true, true, 3, {}, {}});
  SendMessageW(window, WM_IME_ENDCOMPOSITION, 0, 0);
  CHECK_EQ(seen.take(), std::string());
  // The emoji panel, or another program.
  SendMessageW(window, WM_CHAR, 0xD83D, 0);
  SendMessageW(window, WM_CHAR, 0xDE00, 0);
  CHECK_EQ(seen.take(), std::string("texte 😀"));
  ImmReleaseContext(window, context);
  editor({});
  CHECK(!has_context());
}

}  // namespace

// --as-child input-method: the checks, told by the exit code (and on stdout).
int aa::test::run_input_method_child() {
  // Windows gives input contexts to the threads that have a window.
  const HWND any = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
  const HIMC context = any ? ImmGetContext(any) : nullptr;
  const bool readable = context && ImmLockIMC(context) != nullptr;
  if (!readable) return kSkipped;
  ImmUnlockIMC(context);
  ImmReleaseContext(any, context);
  DestroyWindow(any);
  try {
    check_window();
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
    return 1;
  }
  return 0;
}

TEST(input_methods_of_windows_compose_in_the_editor) {
  wchar_t station[128] = {}, self[4096] = {};
  GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, station, sizeof station, nullptr);
  const HDESK unseen = CreateDesktopW(L"AnyAndroidInputMethod", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
  if (!unseen || !GetModuleFileNameW(nullptr, self, 4096)) {
    std::printf("[SKIP] no desktop of its own (%lu)\n", GetLastError());
    return;
  }
  std::wstring desktop = std::wstring(station) + L"\\AnyAndroidInputMethod";
  std::wstring line = L"\"" + std::wstring(self) + L"\" --as-child input-method";
  STARTUPINFOW info{};
  info.cb = sizeof info;
  info.lpDesktop = desktop.data();
  PROCESS_INFORMATION child{};
  CHECK(CreateProcessW(self, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &info, &child));
  CloseHandle(child.hThread);
  if (WaitForSingleObject(child.hProcess, 60000) != WAIT_OBJECT_0) TerminateProcess(child.hProcess, 99);
  DWORD code = 98;
  GetExitCodeProcess(child.hProcess, &code);
  CloseHandle(child.hProcess);
  CloseDesktop(unseen);
  if (code == DWORD(kSkipped)) {
    std::printf("[SKIP] no input context on this desktop\n");
    return;
  }
  CHECK_EQ(code, DWORD(0));
}
#endif
