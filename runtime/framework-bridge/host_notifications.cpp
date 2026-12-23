// Android notifications shown by Windows (RESTE-A-FAIRE priority 9): NotificationService posts a
// notification's title and text here, and the host shows them as the balloon of a notification
// area icon, which Windows 10 and 11 present as a notification (and keep in the notification
// centre). A click on it comes back to NotificationService (nativeNextClick), which sends the
// notification's contentIntent as the status bar does. Off unless the host enables it (an
// interactive window, or --host-notifications): headless runs show nothing.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>

#include "common/log.h"
#include "common/text.h"
#include "dex-engine/runtime.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/internal.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace aa::bridge {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

namespace {

std::atomic<bool> enabled{false};

struct Clicks {
  std::mutex lock;
  std::condition_variable changed;
  std::deque<std::string> keys;
};

Clicks& clicks() {
  static auto* c = new Clicks;  // never destroyed: the tray thread may outlive main
  return *c;
}

#ifdef _WIN32
constexpr UINT kTrayMessage = WM_APP + 1, kShow = WM_APP + 2, kCancel = WM_APP + 3;

// The notification area icon, owned by its own thread and window.
struct Tray {
  std::mutex lock;
  std::condition_variable ready_cv;
  bool ready = false, ok = false;
  HWND window = nullptr;
  std::string shown_key;  // the notification whose balloon is shown
  // Requests from other threads: key, title, text (kShow) or key (kCancel).
  std::deque<std::tuple<UINT, std::string, std::u16string, std::u16string>> requests;
};

Tray& tray() {
  static auto* t = new Tray;
  return *t;
}

void copy_text(wchar_t* dst, size_t cap, const std::u16string& s) {
  size_t n = std::min(s.size(), cap - 1);
  for (size_t i = 0; i < n; ++i) dst[i] = wchar_t(s[i]);
  dst[n] = 0;
}

NOTIFYICONDATAW icon_data(HWND window) {
  NOTIFYICONDATAW d{};
  d.cbSize = sizeof d;
  d.hWnd = window;
  d.uID = 1;
  return d;
}

LRESULT CALLBACK tray_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
  Tray& t = tray();
  if (message == kTrayMessage) {
    UINT event = LOWORD(l);
    if (event == NIN_BALLOONUSERCLICK) {
      std::string key;
      {
        std::lock_guard<std::mutex> guard(t.lock);
        key = t.shown_key;
      }
      if (!key.empty()) {
        Clicks& c = clicks();
        std::lock_guard<std::mutex> guard(c.lock);
        c.keys.push_back(key);
        c.changed.notify_all();
      }
    }
    return 0;
  }
  if (message == kShow || message == kCancel) {
    std::deque<std::tuple<UINT, std::string, std::u16string, std::u16string>> pending;
    {
      std::lock_guard<std::mutex> guard(t.lock);
      pending.swap(t.requests);
    }
    for (auto& [kind, key, title, body] : pending) {
      NOTIFYICONDATAW d = icon_data(window);
      d.uFlags = NIF_INFO;
      if (kind == kShow) {
        copy_text(d.szInfoTitle, ARRAYSIZE(d.szInfoTitle), title);
        copy_text(d.szInfo, ARRAYSIZE(d.szInfo), body.empty() ? u" " : body);
        d.dwInfoFlags = NIIF_NONE;
        bool shown = Shell_NotifyIconW(NIM_MODIFY, &d) != FALSE;
        std::lock_guard<std::mutex> guard(t.lock);
        if (shown) t.shown_key = key;
      } else {
        std::string shown;
        {
          std::lock_guard<std::mutex> guard(t.lock);
          shown = t.shown_key;
        }
        if (shown == key) {
          d.szInfo[0] = 0;  // an empty text takes the balloon away
          Shell_NotifyIconW(NIM_MODIFY, &d);
          std::lock_guard<std::mutex> guard(t.lock);
          t.shown_key.clear();
        }
      }
    }
    return 0;
  }
  if (message == WM_DESTROY) {
    NOTIFYICONDATAW d = icon_data(window);
    Shell_NotifyIconW(NIM_DELETE, &d);
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(window, message, w, l);
}

void tray_thread() {
  Tray& t = tray();
  WNDCLASSW wc{};
  wc.lpfnWndProc = tray_proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"AnyAndroidNotifications";
  RegisterClassW(&wc);
  HWND window = CreateWindowExW(0, wc.lpszClassName, L"AnyAndroid", 0, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance,
                                nullptr);
  bool ok = false;
  if (window) {
    NOTIFYICONDATAW d = icon_data(window);
    d.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    d.uCallbackMessage = kTrayMessage;
    d.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    if (!d.hIcon) d.hIcon = LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
    copy_text(d.szTip, ARRAYSIZE(d.szTip), u"AnyAndroid");
    ok = Shell_NotifyIconW(NIM_ADD, &d) != FALSE;
    if (ok) {
      d.uVersion = NOTIFYICON_VERSION_4;
      Shell_NotifyIconW(NIM_SETVERSION, &d);
    }
  }
  {
    std::lock_guard<std::mutex> guard(t.lock);
    t.window = window, t.ok = ok, t.ready = true;
  }
  t.ready_cv.notify_all();
  if (!ok) return;
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

// The tray, started on first use; false when the shell refuses the icon (no desktop).
bool tray_ready() {
  static std::once_flag once;
  std::call_once(once, [] { std::thread(tray_thread).detach(); });
  Tray& t = tray();
  std::unique_lock<std::mutex> guard(t.lock);
  t.ready_cv.wait(guard, [&] { return t.ready; });
  return t.ok;
}

bool post_request(UINT kind, std::string key, std::u16string title, std::u16string text) {
  if (!tray_ready()) return false;
  Tray& t = tray();
  HWND window;
  {
    std::lock_guard<std::mutex> guard(t.lock);
    t.requests.emplace_back(kind, std::move(key), std::move(title), std::move(text));
    window = t.window;
  }
  return PostMessageW(window, kind, 0, 0) != FALSE;
}
#else
bool post_request(unsigned, std::string, std::u16string, std::u16string) { return false; }
#endif

}  // namespace

void enable_host_notifications(bool on) { enabled = on; }

void register_host_notifications(rt::NativeRegistry& r) {
  const char* ns = "Laa/host/services/NotificationService;";
  // nativeShow(key, title, text): true when the host shows it.
  r.bind(ns, "nativeShow", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (!enabled || a.h(0) == kNull) return rt::ret_bool(false);
           std::string key = rt.string_utf8(a.h(0));
           std::string title = a.h(1) != kNull ? rt.string_utf8(a.h(1)) : std::string();
           std::string body = a.h(2) != kNull ? rt.string_utf8(a.h(2)) : std::string();
           bool shown = false;
           rt.run_blocking([&] {
             shown = post_request(kShow, key, text::utf8_to_utf16(title), text::utf8_to_utf16(body));
           });
           if (shown) log::info("notifications", "notification Windows affichée : « " + title + " »");
           return rt::ret_bool(shown);
         });
  r.bind(ns, "nativeCancel", "(Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!enabled || a.h(0) == kNull) return 0;
    std::string key = rt.string_utf8(a.h(0));
    rt.run_blocking([&] { post_request(kCancel, key, {}, {}); });
    return 0;
  });
  // nativeNextClick(): the key of the next notification the user clicks; null at shutdown.
  r.bind(ns, "nativeNextClick", "()Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    std::string key;
    bool got = false;
    rt.run_blocking([&] {
      Clicks& c = clicks();
      std::unique_lock<std::mutex> guard(c.lock);
      while (c.keys.empty() && !rt.shutting_down()) c.changed.wait_for(guard, std::chrono::milliseconds(200));
      if (!c.keys.empty()) {
        key = c.keys.front();
        c.keys.pop_front();
        got = true;
      }
    });
    return rt::ret_obj(got ? rt.new_string_utf8(key) : kNull);
  });
}

// For tests: a click on the notification of that key, as NIN_BALLOONUSERCLICK reports it.
void simulate_notification_click(const std::string& key) {
  Clicks& c = clicks();
  std::lock_guard<std::mutex> guard(c.lock);
  c.keys.push_back(key);
  c.changed.notify_all();
}

}  // namespace aa::bridge
