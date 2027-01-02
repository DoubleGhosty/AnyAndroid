// WebView host on WebView2 (ADR-010): the WebViews of the application's WebViewFactoryProvider
// (DEX of the host, aa.host.webkit) are WebView2 instances that live, hidden, on a thread of
// their own (WebView2 needs a single-threaded apartment with its message loop). That thread
// never touches the Java runtime: every call here only queues work for it and returns, except
// get_cookies, which waits for its answer; what WebView2 reports comes back as events, which a
// Java thread takes with next_event (outside the GIL, Runtime::run_blocking).
//
// Coordinates are physical pixels of the view; WebView2 draws at the device's density, so a CSS
// pixel is a dp, as in Android's WebView.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace aa::webview {

enum class EventKind : int32_t {
  kReady = 1,             // a: browser version
  kPageStarted = 2,       // a: url (main frame committed, ContentLoading)
  kPageFinished = 3,      // a: url; id: 1 on success, 0 on failure
  kError = 4,             // a: url, b: description; id: WebView2 error status
  kTitle = 5,             // a: title
  kUrlChanged = 6,        // a: url (SourceChanged), id: history flags (1 back, 2 forward)
  kShouldOverride = 7,    // id: navigation to answer with decide_navigation; a: url; b: "redirect,gesture"
  kEvalResult = 8,        // id: callback; a: JSON value of the script
  kJsCall = 9,            // id: call to answer with reply_call; a: interface; b: method; c: JSON arguments
  kFrame = 10,            // a new image of the view (copy_frame)
  kConsole = 11,          // a: level; b: message
  kProgress = 12,         // id: 0 to 100
  kFailed = 13,           // the instance could not be created; a: reason
  kDownload = 14,         // a download the page asked for, refused here; id: its size or -1; a: url; b: Content-Disposition; c: MIME type
  kWebMessage = 15,       // chrome.webview.postMessage; id: the document (post_message); a: its URL; b: "main" or ""; c: JSON
  kDocumentGone = 16,     // id: a document that was replaced or removed
  kPdf = 17,              // id: what print_pdf was given; a: the document in base64, empty when it failed
};

struct Event {
  int32_t view = 0;
  EventKind kind = EventKind::kReady;
  int64_t id = 0;
  std::string a, b, c;
};

// The browser version of WebView2 ("158.0.4370.61") when the loader and a runtime are present,
// empty otherwise (no WebView on this device). The loader is AA_WEBVIEW2_LOADER of the host's
// environment, or WebView2Loader.dll beside anyandroid.exe.
std::string browser_version();

// The host folder of the browser's data (cookies, cache) of this process; before the first view.
void set_user_data_dir(const std::string& host_dir_utf8);

// A view of width x height pixels at `scale` (the density: 2.625 at 420 dpi). Returns its id.
int32_t create(int32_t width, int32_t height, double scale);
void destroy(int32_t view);
void resize(int32_t view, int32_t width, int32_t height);

void navigate(int32_t view, const std::string& url, const std::vector<std::string>& headers);
// loadDataWithBaseURL: `html` shown as if it came from base_url (empty: about:blank).
void load_html(int32_t view, const std::string& html, const std::string& base_url);
void post_url(int32_t view, const std::string& url, const std::vector<uint8_t>& body);
void reload(int32_t view);
void stop(int32_t view);
void go_back(int32_t view);
void go_forward(int32_t view);

struct Settings {
  bool javascript = false;
  std::string user_agent;
};
void apply_settings(int32_t view, const Settings& settings);

void evaluate(int32_t view, const std::string& script, int64_t callback);
// An object of the page's window named `name`, whose `methods` call kJsCall synchronously.
void add_interface(int32_t view, const std::string& name, const std::vector<std::string>& methods);
void remove_interface(int32_t view, const std::string& name);
// A script run at the start of every document of the view made from now on, frames included, before
// the page's own; `script` is the caller's number for it.
void add_start_script(int32_t view, int64_t script, const std::string& code);
void remove_start_script(int32_t view, int64_t script);
// Posts a message to the document a kWebMessage came from, if it is still the one shown.
void post_message(int32_t view, int64_t document, const std::string& json);
// Answer of a kJsCall: the JSON value returned, or the message of an exception when !ok.
void reply_call(int64_t call, bool ok, const std::string& value);
void decide_navigation(int64_t navigation, bool cancel);

// The fingers on the page after a change, in pixels of the view: action 0 down, 1 up (none is left), 2 move, or one was
// lifted, 3 cancel.
struct Finger {
  int32_t id = 0;
  float x = 0, y = 0;
};
void touch(int32_t view, int32_t action, const std::vector<Finger>& fingers);
// The mouse at (x, y) pixels of the view, with MotionEvent.BUTTON_* held, the one pressed or released, and the notches
// of the wheel (+ right, + up).
struct MouseEvent {
  enum class Action { kMove, kPress, kRelease, kWheel } action = Action::kMove;
  float x = 0, y = 0, horizontal = 0, vertical = 0;
  int32_t buttons = 0, button = 0, meta_state = 0;
};
void mouse(int32_t view, const MouseEvent& event);
void insert_text(int32_t view, const std::string& text);
// The text being composed there, in the place of the one before; insert_text ends it. `caret` in UTF-16 units.
void compose_text(int32_t view, const std::string& text, int32_t caret);
// A key by its DOM name ("Backspace", "Enter", "Tab", "ArrowLeft"...), down then up.
void press_key(int32_t view, const std::string& key);

// The page made into a PDF, on a paper in inches; `pages`: "1-3,5", or empty for all. kPdf brings it.
struct Paper {
  double width = 0, height = 0, left = 0, top = 0, right = 0, bottom = 0;
};
void print_pdf(int32_t view, int64_t request, const Paper& paper, const std::string& pages);

// The last image of the view, ARGB (Java's int layout), row by row. False before the first one.
bool copy_frame(int32_t view, std::vector<uint32_t>& pixels, int32_t& width, int32_t& height);

// Cookies (CookieManager): "name=value; name2=value2" for url, waiting at most timeout_ms.
std::string get_cookies(const std::string& url, int32_t timeout_ms);
void set_cookie(const std::string& url, const std::string& cookie);
void remove_all_cookies();

// The storage of the pages (WebStorage): IndexedDB, localStorage and Web SQL, of an origin
// ("https://example.com") or, when it is empty, of all. Cookies and the cache stay.
void clear_storage(const std::string& origin);
// What an origin uses and may use, the JSON of DevTools' Storage.getUsageAndQuota; empty without an
// answer in timeout_ms.
std::string storage_usage(const std::string& origin, int32_t timeout_ms);

// Waits at most timeout_ms for the next event; false on timeout or when `stop` becomes true.
bool next_event(Event& out, int32_t timeout_ms, const bool* stop);

}  // namespace aa::webview
