// WebView host on WebView2 (ADR-010); see webview_host.h.
//
// One thread (the "WebView2" thread) owns the environment and every view: a hidden, off-screen
// top-level window per view hosts its controller. Work reaches the thread as tasks posted to a
// message-only window; WebView2's events run there too and become Events for the Java side.
// Images: CapturePreview (PNG) decoded by WIC, at most one capture at a time per view, often
// after activity (navigation, input, scripts), then once a second.
#include "webview_host.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <future>
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <atomic>
#include <cstdio>
#include <locale>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>

#include "aa_webview2_uuids.h"
#include "common/log.h"
#endif

namespace aa::webview {

namespace {

// --- Events (any thread) ----------------------------------------------------------------------

std::mutex g_events_lock;
std::condition_variable g_events_cv;
std::deque<Event> g_events;

void push_event(int32_t view, EventKind kind, int64_t id = 0, std::string a = {}, std::string b = {},
                std::string c = {}) {
  {
    std::lock_guard<std::mutex> guard(g_events_lock);
    g_events.push_back(Event{view, kind, id, std::move(a), std::move(b), std::move(c)});
  }
  g_events_cv.notify_all();
}

// --- Frames (the WebView2 thread writes, Java threads read) -------------------------------------

struct Frame {
  std::vector<uint32_t> pixels;
  int32_t width = 0, height = 0;
  uint64_t hash = 0;
};
std::mutex g_frames_lock;
std::map<int32_t, Frame> g_frames;

std::string json_quote(const std::string& s) {
  std::string out = "\"";
  for (unsigned char ch : s) {
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (ch < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", ch);
          out += buf;
        } else {
          out += char(ch);
        }
    }
  }
  return out + "\"";
}

}  // namespace

#ifndef _WIN32

std::string browser_version() { return {}; }
void set_user_data_dir(const std::string&) {}
int32_t create(int32_t, int32_t, double) {
  push_event(0, EventKind::kFailed, 0, "WebView2 n'existe que sous Windows");
  return 0;
}
void destroy(int32_t) {}
void resize(int32_t, int32_t, int32_t) {}
void navigate(int32_t, const std::string&, const std::vector<std::string>&) {}
void load_html(int32_t, const std::string&, const std::string&) {}
void post_url(int32_t, const std::string&, const std::vector<uint8_t>&) {}
void reload(int32_t) {}
void stop(int32_t) {}
void go_back(int32_t) {}
void go_forward(int32_t) {}
void apply_settings(int32_t, const Settings&) {}
void evaluate(int32_t, const std::string&, int64_t) {}
void add_interface(int32_t, const std::string&, const std::vector<std::string>&) {}
void remove_interface(int32_t, const std::string&) {}
void add_start_script(int32_t, int64_t, const std::string&) {}
void remove_start_script(int32_t, int64_t) {}
void post_message(int32_t, int64_t, const std::string&) {}
void reply_call(int64_t, bool, const std::string&) {}
void decide_navigation(int64_t, bool) {}
void touch(int32_t, int32_t, const std::vector<Finger>&) {}
void mouse(int32_t, const MouseEvent&) {}
void insert_text(int32_t, const std::string&) {}
void compose_text(int32_t, const std::string&, int32_t) {}
void press_key(int32_t, const std::string&) {}
void print_pdf(int32_t, int64_t, const Paper&, const std::string&) {}
bool copy_frame(int32_t, std::vector<uint32_t>&, int32_t&, int32_t&) { return false; }
std::string get_cookies(const std::string&, int32_t) { return {}; }
void set_cookie(const std::string&, const std::string&) {}
void remove_all_cookies() {}
void clear_storage(const std::string&) {}
std::string storage_usage(const std::string&, int32_t) { return {}; }

#else

namespace {

std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

std::string narrow(const wchar_t* w) {
  if (!w || !*w) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}

// A string WebView2 allocated (CoTaskMemAlloc), as UTF-8.
std::string take(LPWSTR w) {
  std::string s = narrow(w);
  CoTaskMemFree(w);
  return s;
}

// A COM handler of WebView2 (completion or event) around a function.
template <class I, class... A>
struct Handler final : I {
  std::atomic<ULONG> refs{1};
  std::function<HRESULT(A...)> fn;
  explicit Handler(std::function<HRESULT(A...)> f) : fn(std::move(f)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** p) override {
    if (riid == IID_IUnknown || riid == __uuidof(I)) {
      *p = static_cast<I*>(this);
      AddRef();
      return S_OK;
    }
    *p = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    ULONG r = --refs;
    if (!r) delete this;
    return r;
  }
  HRESULT STDMETHODCALLTYPE Invoke(A... a) override { return fn(a...); }
};

// Handlers passed to WebView2, which takes its own reference: ours is released at once.
template <class I, class... A, class F>
I* handler(F&& f) {
  return new Handler<I, A...>(std::function<HRESULT(A...)>(std::forward<F>(f)));
}
template <class T>
void release(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

// --- Loader ------------------------------------------------------------------------------------

using CreateEnvFn = HRESULT(STDAPICALLTYPE*)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                             ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
using VersionFn = HRESULT(STDAPICALLTYPE*)(PCWSTR, LPWSTR*);

struct Loader {
  CreateEnvFn create = nullptr;
  VersionFn version = nullptr;
  std::string browser;
};

const Loader& loader() {
  static Loader* l = [] {
    auto* r = new Loader();
    std::wstring path;
    if (const wchar_t* env = _wgetenv(L"AA_WEBVIEW2_LOADER"); env && *env) {
      path = env;
    } else {
      wchar_t exe[MAX_PATH];
      DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
      path.assign(exe, n);
      size_t slash = path.find_last_of(L"\\/");
      path = (slash == std::wstring::npos ? L"" : path.substr(0, slash + 1)) + L"WebView2Loader.dll";
    }
    HMODULE m = LoadLibraryW(path.c_str());
    if (!m) return r;
    r->create = reinterpret_cast<CreateEnvFn>(
        reinterpret_cast<void*>(GetProcAddress(m, "CreateCoreWebView2EnvironmentWithOptions")));
    r->version = reinterpret_cast<VersionFn>(
        reinterpret_cast<void*>(GetProcAddress(m, "GetAvailableCoreWebView2BrowserVersionString")));
    LPWSTR v = nullptr;
    if (r->create && r->version && SUCCEEDED(r->version(nullptr, &v)) && v) r->browser = take(v);
    return r;
  }();
  return *l;
}

// --- The WebView2 thread -------------------------------------------------------------------------

constexpr UINT kTaskMessage = WM_APP + 1;
constexpr UINT_PTR kCaptureTimer = 1;

std::mutex g_tasks_lock;
std::deque<std::function<void()>> g_tasks;
HWND g_msg_window = nullptr;
std::once_flag g_thread_once;
std::wstring g_user_data_dir;

ICoreWebView2Environment* g_env = nullptr;
bool g_env_failed = false;
std::vector<std::function<void()>> g_env_waiters;

struct View;
std::map<int32_t, std::unique_ptr<View>> g_views;  // WebView2 thread only
std::atomic<int32_t> g_next_view{1};

void run_tasks() {
  while (true) {
    std::function<void()> fn;
    {
      std::lock_guard<std::mutex> guard(g_tasks_lock);
      if (g_tasks.empty()) return;
      fn = std::move(g_tasks.front());
      g_tasks.pop_front();
    }
    fn();
  }
}

void capture_tick();

LRESULT CALLBACK msg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == kTaskMessage) {
    run_tasks();
    return 0;
  }
  if (msg == WM_TIMER && wp == kCaptureTimer) {
    capture_tick();
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

void thread_main(std::promise<void>* started);

void start_thread() {
  std::call_once(g_thread_once, [] {
    std::promise<void> started;
    std::future<void> f = started.get_future();
    std::thread(thread_main, &started).detach();
    f.wait();
  });
}

void post_task(std::function<void()> fn) {
  start_thread();
  {
    std::lock_guard<std::mutex> guard(g_tasks_lock);
    g_tasks.push_back(std::move(fn));
  }
  PostMessageW(g_msg_window, kTaskMessage, 0, 0);
}

// Pumps the thread's messages until done() (a synchronous call of the page waiting for Java).
// A wait past 5 s is reported once: the page is frozen meanwhile.
void pump_until(const char* what, const std::function<bool()>& done) {
  ULONGLONG start = GetTickCount64();
  bool reported = false;
  while (!done()) {
    if (!reported && GetTickCount64() - start > 5000) {
      reported = true;
      aa::log::print_error("[AnyAndroid] WebView2 : %s synchrone de la page en attente de Java depuis 5 s\n", what);
    }
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
    run_tasks();
  }
}

void with_env(std::function<void()> fn) {
  if (g_env || g_env_failed) {
    fn();
    return;
  }
  g_env_waiters.push_back(std::move(fn));
  if (g_env_waiters.size() > 1) return;
  const Loader& l = loader();
  auto fail = [] {
    g_env_failed = true;
    auto waiters = std::move(g_env_waiters);
    for (auto& w : waiters) w();
  };
  if (!l.create) {
    fail();
    return;
  }
  HRESULT hr = l.create(nullptr, g_user_data_dir.empty() ? nullptr : g_user_data_dir.c_str(), nullptr,
      handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*>(
          [fail](HRESULT r, ICoreWebView2Environment* env) -> HRESULT {
            if (FAILED(r) || !env) {
              aa::log::print_error("[AnyAndroid] WebView2 : environnement refusé (0x%08lx)\n", r);
              fail();
              return S_OK;
            }
            g_env = env;
            g_env->AddRef();
            auto waiters = std::move(g_env_waiters);
            for (auto& w : waiters) w();
            return S_OK;
          }));
  if (FAILED(hr)) fail();
}

// --- Views -------------------------------------------------------------------------------------

class Bridge;

struct View {
  int32_t id = 0;
  int32_t width = 1, height = 1;
  double scale = 1;
  HWND hwnd = nullptr;
  ICoreWebView2Controller* controller = nullptr;
  ICoreWebView2* web = nullptr;
  bool ready = false;
  std::vector<std::function<void(View&)>> pending;
  Settings settings;
  int app_navigations = 0;  // navigations started by the application (no shouldOverrideUrlLoading)
  std::map<std::string, std::vector<std::string>> interfaces;
  int64_t interface_script = 0;  // the start script of the interfaces
  std::map<int64_t, std::wstring> start_scripts;  // number -> WebView2's id, empty until it answers
  // The documents shown now, by number, and their frame (null: the main one).
  std::map<int64_t, ICoreWebView2Frame2*> documents;
  int64_t main_document = 0;
  Bridge* bridge = nullptr;
  // loadDataWithBaseURL with an http(s) base: the document served for that URL, once.
  std::string source;  // the main frame's URL at the last SourceChanged
  std::wstring html_url;
  std::string html;
  // Captures.
  bool capturing = false, capture_again = false;
  ULONGLONG active_until = 0, next_capture = 0;
};

View* find_view(int32_t id) {
  auto it = g_views.find(id);
  return it == g_views.end() ? nullptr : it->second.get();
}

// Runs fn on the view once it is ready (on the WebView2 thread).
void on_view(int32_t id, std::function<void(View&)> fn) {
  post_task([id, fn = std::move(fn)]() mutable {
    View* v = find_view(id);
    if (!v) return;
    if (v->ready) {
      fn(*v);
    } else {
      v->pending.push_back(std::move(fn));
    }
  });
}

void activity(View& v) {
  ULONGLONG now = GetTickCount64();
  v.active_until = now + 5000;
  v.next_capture = 0;
}

// --- Images ----------------------------------------------------------------------------------

IWICImagingFactory* wic() {
  static IWICImagingFactory* f = [] {
    IWICImagingFactory* p = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                     reinterpret_cast<void**>(&p));
    return p;
  }();
  return f;
}

bool decode_png(IStream* stream, Frame& out) {
  IWICImagingFactory* f = wic();
  if (!f) return false;
  IWICBitmapDecoder* dec = nullptr;
  IWICBitmapFrameDecode* frame = nullptr;
  IWICFormatConverter* conv = nullptr;
  bool ok = false;
  LARGE_INTEGER zero{};
  stream->Seek(zero, STREAM_SEEK_SET, nullptr);
  if (SUCCEEDED(f->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) &&
      SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(f->CreateFormatConverter(&conv)) &&
      SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                 WICBitmapPaletteTypeCustom))) {
    UINT w = 0, h = 0;
    conv->GetSize(&w, &h);
    out.width = int32_t(w);
    out.height = int32_t(h);
    out.pixels.assign(size_t(w) * h, 0);
    ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, UINT(out.pixels.size() * 4),
                                    reinterpret_cast<BYTE*>(out.pixels.data())));
  }
  release(conv);
  release(frame);
  release(dec);
  return ok;
}

void capture(View& v);

void request_capture(View& v) {
  if (v.capturing) {
    v.capture_again = true;
    return;
  }
  capture(v);
}

void capture(View& v) {
  if (!v.ready) return;
  IStream* stream = SHCreateMemStream(nullptr, 0);
  if (!stream) return;
  v.capturing = true;
  v.capture_again = false;
  int32_t id = v.id;
  HRESULT hr = v.web->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream,
      handler<ICoreWebView2CapturePreviewCompletedHandler, HRESULT>([id, stream](HRESULT r) -> HRESULT {
        Frame frame;
        bool ok = SUCCEEDED(r) && decode_png(stream, frame);
        stream->Release();
        View* view = find_view(id);
        if (!view) return S_OK;
        view->capturing = false;
        if (ok) {
          uint64_t h = 1469598103934665603ull;
          for (size_t i = 0; i < frame.pixels.size(); i += 7) h = (h ^ frame.pixels[i]) * 1099511628211ull;
          h ^= uint64_t(frame.width) << 32 | uint32_t(frame.height);
          frame.hash = h;
          bool changed = false;
          {
            std::lock_guard<std::mutex> guard(g_frames_lock);
            Frame& f = g_frames[id];
            changed = f.hash != h || f.pixels.empty();
            if (changed) f = std::move(frame);
          }
          if (changed) push_event(id, EventKind::kFrame);
        }
        if (view->capture_again) capture(*view);
        return S_OK;
      }));
  if (FAILED(hr)) {
    stream->Release();
    v.capturing = false;
  }
}

void capture_tick() {
  ULONGLONG now = GetTickCount64();
  for (auto& [id, v] : g_views) {
    if (!v->ready || v->capturing || now < v->next_capture) continue;
    v->next_capture = now + (now < v->active_until ? 150 : 1000);
    capture(*v);
  }
}

// --- DevTools protocol (input, console) ----------------------------------------------------

void devtools(View& v, const char* method, const std::string& params) {
  v.web->CallDevToolsProtocolMethod(widen(method).c_str(), widen(params).c_str(),
      handler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>(
          [](HRESULT, LPCWSTR) -> HRESULT { return S_OK; }));
}

// --- JavaScript interfaces -----------------------------------------------------------------

std::mutex g_calls_lock;
std::map<int64_t, std::pair<bool, std::string>> g_replies;
std::atomic<int64_t> g_next_call{1};

// The host object of a view: aaInvoke(interface, method, argumentsJson) answers synchronously with
// (not "call", which the proxy takes for Function.prototype.call)
// {"v": value}, {} (void) or {"e": message}, once the Java thread replied.
class Bridge final : public IDispatch {
 public:
  explicit Bridge(int32_t view) : view_(view) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** p) override {
    if (riid == IID_IUnknown || riid == IID_IDispatch) {
      *p = static_cast<IDispatch*>(this);
      AddRef();
      return S_OK;
    }
    *p = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
  ULONG STDMETHODCALLTYPE Release() override {
    ULONG r = --refs_;
    if (!r) delete this;
    return r;
  }
  HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* n) override {
    *n = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR* names, UINT count, LCID, DISPID* ids) override {
    HRESULT hr = S_OK;
    for (UINT i = 0; i < count; ++i) {
      if (i == 0 && names[i] && wcscmp(names[i], L"aaInvoke") == 0) {
        ids[i] = 1;
      } else {
        ids[i] = DISPID_UNKNOWN;
        hr = DISP_E_UNKNOWNNAME;
      }
    }
    return hr;
  }
  HRESULT STDMETHODCALLTYPE Invoke(DISPID id, REFIID, LCID, WORD, DISPPARAMS* params, VARIANT* result,
                                   EXCEPINFO*, UINT*) override {
    if (id != 1) return DISP_E_MEMBERNOTFOUND;
    if (!params || params->cArgs != 3) return DISP_E_BADPARAMCOUNT;
    std::string args[3];
    for (UINT i = 0; i < 3; ++i) {  // rgvarg is in reverse order
      VARIANT& var = params->rgvarg[2 - i];
      if (var.vt != VT_BSTR) return DISP_E_TYPEMISMATCH;
      args[i] = narrow(var.bstrVal);
    }
    int64_t call = g_next_call++;
    push_event(view_, EventKind::kJsCall, call, args[0], args[1], args[2]);
    std::pair<bool, std::string> reply;
    pump_until("appel JavaScript", [&] {
      std::lock_guard<std::mutex> guard(g_calls_lock);
      auto it = g_replies.find(call);
      if (it == g_replies.end()) return false;
      reply = std::move(it->second);
      g_replies.erase(it);
      return true;
    });
    std::string out = !reply.first ? "{\"e\":" + reply.second + "}"
                      : reply.second.empty() ? std::string("{}")
                                             : "{\"v\":" + reply.second + "}";
    if (result) {
      VariantInit(result);
      result->vt = VT_BSTR;
      result->bstrVal = SysAllocString(widen(out).c_str());
    }
    return S_OK;
  }

 private:
  std::atomic<ULONG> refs_{1};
  int32_t view_;
};

// Scripts run at the start of the documents (AddScriptToExecuteOnDocumentCreated).
void add_script(View& v, int64_t number, const std::string& code) {
  v.start_scripts[number].clear();
  int32_t id = v.id;
  v.web->AddScriptToExecuteOnDocumentCreated(widen(code).c_str(),
      handler<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler, HRESULT, LPCWSTR>(
          [id, number](HRESULT r, LPCWSTR script_id) -> HRESULT {
            View* view = find_view(id);
            if (!view || FAILED(r) || !script_id) return S_OK;
            auto it = view->start_scripts.find(number);
            if (it != view->start_scripts.end()) {
              it->second = script_id;
            } else {  // removed before this answer
              view->web->RemoveScriptToExecuteOnDocumentCreated(script_id);
            }
            return S_OK;
          }));
}

void remove_script(View& v, int64_t number) {
  auto it = v.start_scripts.find(number);
  if (it == v.start_scripts.end()) return;
  if (!it->second.empty()) v.web->RemoveScriptToExecuteOnDocumentCreated(it->second.c_str());
  v.start_scripts.erase(it);
}

int64_t g_next_interface_script = -1;  // the caller's numbers are positive

void update_interfaces(View& v) {
  remove_script(v, v.interface_script);
  if (v.interfaces.empty()) return;
  std::string defs = "{";
  for (const auto& [name, methods] : v.interfaces) {
    if (defs.size() > 1) defs += ",";
    defs += json_quote(name) + ":[";
    for (size_t i = 0; i < methods.size(); ++i) defs += (i ? "," : "") + json_quote(methods[i]);
    defs += "]";
  }
  defs += "}";
  // Runs in every new document, frames made by the page's own script included, synchronously
  // inside that script: it must never throw. The host object is looked up at each call (a frame
  // gets it from FrameCreated, after its first document may exist).
  std::string script =
      "(function(){try{var defs=" + defs + ";"
      "function mk(n,m){return function(){var w=window.chrome&&chrome.webview&&chrome.webview.hostObjects;"
      "if(!w)throw new Error('Java bridge unavailable');"
      "var r=JSON.parse(w.sync.aaBridge.aaInvoke(n,m,JSON.stringify(Array.prototype.slice.call(arguments))));"
      "if(r.e!==undefined)throw new Error(r.e);return r.v;};}"
      "for(var n in defs){var o={};defs[n].forEach(function(m){o[m]=mk(n,m);});"
      "Object.defineProperty(window,n,{value:o,configurable:true,writable:true});}}catch(e){}})();";
  v.interface_script = g_next_interface_script--;
  add_script(v, v.interface_script, script);
}

// --- Messages of the documents -----------------------------------------------------------------

// A message names the document it comes from, so that an answer never reaches the one that replaced
// it in the same frame, maybe of another origin.
int64_t g_next_document = 1;

void drop_document(View& v, int64_t document) {
  auto it = v.documents.find(document);
  if (it == v.documents.end()) return;
  if (it->second) it->second->Release();
  v.documents.erase(it);
  push_event(v.id, EventKind::kDocumentGone, document);
}

void new_document(View& v, int64_t& current, ICoreWebView2Frame2* frame) {
  drop_document(v, current);
  current = g_next_document++;
  if (frame) frame->AddRef();
  v.documents[current] = frame;
}

void push_message(int32_t view, int64_t document, bool main, ICoreWebView2WebMessageReceivedEventArgs* args) {
  LPWSTR source = nullptr, json = nullptr;
  args->get_Source(&source);
  args->get_WebMessageAsJson(&json);
  std::string url = take(source);
  push_event(view, EventKind::kWebMessage, document, url, main ? "main" : "", take(json));
}

// --- Navigation decisions ----------------------------------------------------------------------

// NavigationStarting has no deferral: the thread waits for shouldOverrideUrlLoading's answer.
std::mutex g_decisions_lock;
std::map<int64_t, bool> g_decisions;  // navigation -> cancel
int64_t g_next_navigation = 1;

// The documents of a frame and their messages.
void watch_documents(View& v, ICoreWebView2Frame* frame) {
  ICoreWebView2Frame2* frame2 = nullptr;
  if (FAILED(frame->QueryInterface(__uuidof(ICoreWebView2Frame2), reinterpret_cast<void**>(&frame2)))) return;
  int32_t id = v.id;
  auto current = std::make_shared<int64_t>(0);
  new_document(v, *current, frame2);
  EventRegistrationToken token;
  frame2->add_ContentLoading(
      handler<ICoreWebView2FrameContentLoadingEventHandler, ICoreWebView2Frame*, ICoreWebView2ContentLoadingEventArgs*>(
          [id, current](ICoreWebView2Frame* sender, ICoreWebView2ContentLoadingEventArgs*) -> HRESULT {
            View* view = find_view(id);
            ICoreWebView2Frame2* same = nullptr;
            if (view && SUCCEEDED(sender->QueryInterface(__uuidof(ICoreWebView2Frame2), reinterpret_cast<void**>(&same)))) {
              new_document(*view, *current, same);
              release(same);
            }
            return S_OK;
          }),
      &token);
  frame2->add_WebMessageReceived(
      handler<ICoreWebView2FrameWebMessageReceivedEventHandler, ICoreWebView2Frame*,
              ICoreWebView2WebMessageReceivedEventArgs*>(
          [id, current](ICoreWebView2Frame*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            push_message(id, *current, false, args);
            return S_OK;
          }),
      &token);
  frame2->add_Destroyed(handler<ICoreWebView2FrameDestroyedEventHandler, ICoreWebView2Frame*, IUnknown*>(
                            [id, current](ICoreWebView2Frame*, IUnknown*) -> HRESULT {
                              if (View* view = find_view(id)) drop_document(*view, *current);
                              return S_OK;
                            }),
                        &token);
  release(frame2);
}

// The host object in a frame (and, through FrameCreated of ICoreWebView2Frame7, its children).
void add_bridge_to_frame(View& v, ICoreWebView2Frame* frame) {
  VARIANT var;
  VariantInit(&var);
  var.vt = VT_DISPATCH;
  var.pdispVal = v.bridge;
  LPCWSTR origins[] = {L"*"};
  frame->AddHostObjectToScriptWithOrigins(L"aaBridge", &var, 1, origins);
  watch_documents(v, frame);
  ICoreWebView2Frame7* frame7 = nullptr;
  if (SUCCEEDED(frame->QueryInterface(__uuidof(ICoreWebView2Frame7), reinterpret_cast<void**>(&frame7)))) {
    int32_t id = v.id;
    EventRegistrationToken token;
    frame7->add_FrameCreated(
        handler<ICoreWebView2FrameChildFrameCreatedEventHandler, ICoreWebView2Frame*, ICoreWebView2FrameCreatedEventArgs*>(
            [id](ICoreWebView2Frame*, ICoreWebView2FrameCreatedEventArgs* args) -> HRESULT {
              View* view = find_view(id);
              ICoreWebView2Frame* child = nullptr;
              if (!view || FAILED(args->get_Frame(&child)) || !child) return S_OK;
              add_bridge_to_frame(*view, child);
              child->Release();
              return S_OK;
            }),
        &token);
    release(frame7);
  }
}

void apply_settings_now(View& v) {
  ICoreWebView2Settings* s = nullptr;
  if (FAILED(v.web->get_Settings(&s)) || !s) return;
  s->put_IsScriptEnabled(v.settings.javascript);
  ICoreWebView2Settings2* s2 = nullptr;
  if (!v.settings.user_agent.empty() &&
      SUCCEEDED(s->QueryInterface(__uuidof(ICoreWebView2Settings2), reinterpret_cast<void**>(&s2)))) {
    s2->put_UserAgent(widen(v.settings.user_agent).c_str());
    release(s2);
  }
  release(s);
}

void setup_view(View& v) {
  ICoreWebView2Settings* s = nullptr;
  if (SUCCEEDED(v.web->get_Settings(&s)) && s) {
    s->put_AreDefaultContextMenusEnabled(FALSE);
    s->put_AreDefaultScriptDialogsEnabled(FALSE);
    s->put_IsStatusBarEnabled(FALSE);
    s->put_IsZoomControlEnabled(FALSE);
    s->put_AreHostObjectsAllowed(TRUE);
    s->put_IsWebMessageEnabled(TRUE);
    s->put_AreDevToolsEnabled(FALSE);
    ICoreWebView2Settings3* s3 = nullptr;
    if (SUCCEEDED(s->QueryInterface(__uuidof(ICoreWebView2Settings3), reinterpret_cast<void**>(&s3)))) {
      s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
      release(s3);
    }
    ICoreWebView2Settings4* s4 = nullptr;
    if (SUCCEEDED(s->QueryInterface(__uuidof(ICoreWebView2Settings4), reinterpret_cast<void**>(&s4)))) {
      s4->put_IsPasswordAutosaveEnabled(FALSE);
      s4->put_IsGeneralAutofillEnabled(FALSE);
      release(s4);
    }
    release(s);
  }
  apply_settings_now(v);
  int32_t id = v.id;
  EventRegistrationToken token;
  v.web->add_NavigationStarting(
      handler<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*>(
          [id](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            View* view = find_view(id);
            if (!view) return S_OK;
            activity(*view);
            LPWSTR uri = nullptr;
            args->get_Uri(&uri);
            std::string url = take(uri);
            BOOL redirect = FALSE, gesture = FALSE;
            args->get_IsRedirected(&redirect);
            args->get_IsUserInitiated(&gesture);
            push_event(id, EventKind::kProgress, 10);
            if (!redirect && view->app_navigations > 0) {
              --view->app_navigations;
              return S_OK;
            }
            int64_t nav = g_next_navigation++;
            push_event(id, EventKind::kShouldOverride, nav, url,
                       std::string(redirect ? "redirect" : "") + "," + (gesture ? "gesture" : ""));
            bool cancel = false;
            pump_until("décision de navigation", [&] {
              std::lock_guard<std::mutex> guard(g_decisions_lock);
              auto it = g_decisions.find(nav);
              if (it == g_decisions.end()) return false;
              cancel = it->second;
              g_decisions.erase(it);
              return true;
            });
            if (cancel) args->put_Cancel(TRUE);
            return S_OK;
          }),
      &token);
  v.web->add_ContentLoading(
      handler<ICoreWebView2ContentLoadingEventHandler, ICoreWebView2*, ICoreWebView2ContentLoadingEventArgs*>(
          [id](ICoreWebView2* web, ICoreWebView2ContentLoadingEventArgs*) -> HRESULT {
            LPWSTR src = nullptr;
            web->get_Source(&src);
            if (View* view = find_view(id)) new_document(*view, view->main_document, nullptr);
            push_event(id, EventKind::kPageStarted, 0, take(src));
            return S_OK;
          }),
      &token);
  v.web->add_WebMessageReceived(
      handler<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>(
          [id](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            if (View* view = find_view(id)) push_message(id, view->main_document, true, args);
            return S_OK;
          }),
      &token);
  // The position is the application's to ask for (WebGeolocation replaces the page's Geolocation): WebView2, which would
  // read the one of the PC with its own prompt, never gives it, in any frame.
  v.web->add_PermissionRequested(
      handler<ICoreWebView2PermissionRequestedEventHandler, ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs*>(
          [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
            COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
            args->get_PermissionKind(&kind);
            if (kind == COREWEBVIEW2_PERMISSION_KIND_GEOLOCATION) args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
            return S_OK;
          }),
      &token);
  v.web->add_NavigationCompleted(
      handler<ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*>(
          [id](ICoreWebView2* web, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
            View* view = find_view(id);
            BOOL ok = FALSE;
            args->get_IsSuccess(&ok);
            COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
            args->get_WebErrorStatus(&status);
            LPWSTR src = nullptr;
            web->get_Source(&src);
            std::string url = take(src);
            if (!ok && status != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
              push_event(id, EventKind::kError, int64_t(status), url, "net::ERR (WebView2 " + std::to_string(int(status)) + ")");
            }
            if (ok || status != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
              push_event(id, EventKind::kProgress, 100);
              push_event(id, EventKind::kPageFinished, ok ? 1 : 0, url);
            }
            if (view) {
              activity(*view);
              request_capture(*view);
            }
            return S_OK;
          }),
      &token);
  auto history = [id](ICoreWebView2* web) {
    BOOL back = FALSE, forward = FALSE;
    web->get_CanGoBack(&back);
    web->get_CanGoForward(&forward);
    LPWSTR src = nullptr;
    web->get_Source(&src);
    push_event(id, EventKind::kUrlChanged, (back ? 1 : 0) | (forward ? 2 : 0), take(src));
  };
  v.web->add_SourceChanged(
      handler<ICoreWebView2SourceChangedEventHandler, ICoreWebView2*, ICoreWebView2SourceChangedEventArgs*>(
          [history, id](ICoreWebView2* web, ICoreWebView2SourceChangedEventArgs* args) -> HRESULT {
            history(web);
            // AwWebContentsObserver: a main-frame anchor navigation (same document, only the
            // fragment differs) fires onPageFinished, as the classic WebView did; WebView2 sends
            // no NavigationCompleted for it.
            View* view = find_view(id);
            LPWSTR src = nullptr;
            web->get_Source(&src);
            std::string url = take(src);
            BOOL new_document = TRUE;
            args->get_IsNewDocument(&new_document);
            if (view) {
              auto base = [](const std::string& u) { return u.substr(0, u.find('#')); };
              bool fragment = !new_document && url != view->source && url.find('#') != std::string::npos &&
                              base(url) == base(view->source);
              view->source = url;
              if (fragment) push_event(id, EventKind::kPageFinished, 1, url);
            }
            return S_OK;
          }),
      &token);
  v.web->add_HistoryChanged(handler<ICoreWebView2HistoryChangedEventHandler, ICoreWebView2*, IUnknown*>(
                                [history](ICoreWebView2* web, IUnknown*) -> HRESULT {
                                  history(web);
                                  return S_OK;
                                }),
                            &token);
  v.web->add_DocumentTitleChanged(handler<ICoreWebView2DocumentTitleChangedEventHandler, ICoreWebView2*, IUnknown*>(
                                      [id](ICoreWebView2* web, IUnknown*) -> HRESULT {
                                        LPWSTR title = nullptr;
                                        web->get_DocumentTitle(&title);
                                        push_event(id, EventKind::kTitle, 0, take(title));
                                        return S_OK;
                                      }),
                                  &token);
  // Without multiple windows (WebSettings.setSupportMultipleWindows(false), the default), a
  // new window opens in the same view.
  v.web->add_NewWindowRequested(
      handler<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>(
          [](ICoreWebView2* web, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
            LPWSTR uri = nullptr;
            args->get_Uri(&uri);
            args->put_Handled(TRUE);
            if (uri) web->Navigate(uri);
            CoTaskMemFree(uri);
            return S_OK;
          }),
      &token);
  v.web->add_ScriptDialogOpening(
      handler<ICoreWebView2ScriptDialogOpeningEventHandler, ICoreWebView2*, ICoreWebView2ScriptDialogOpeningEventArgs*>(
          [id](ICoreWebView2*, ICoreWebView2ScriptDialogOpeningEventArgs* args) -> HRESULT {
            LPWSTR message = nullptr;
            args->get_Message(&message);
            push_event(id, EventKind::kConsole, 0, "dialog", take(message));
            return S_OK;
          }),
      &token);
  v.web->add_WebResourceRequested(
      handler<ICoreWebView2WebResourceRequestedEventHandler, ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs*>(
          [id](ICoreWebView2* web, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
            View* view = find_view(id);
            if (!view || view->html_url.empty() || !g_env) return S_OK;
            ICoreWebView2WebResourceRequest* request = nullptr;
            args->get_Request(&request);
            LPWSTR uri = nullptr;
            if (request) request->get_Uri(&uri);
            release(request);
            std::wstring url = uri ? uri : L"";
            CoTaskMemFree(uri);
            if (url != view->html_url) return S_OK;
            IStream* body = SHCreateMemStream(reinterpret_cast<const BYTE*>(view->html.data()), UINT(view->html.size()));
            ICoreWebView2WebResourceResponse* response = nullptr;
            g_env->CreateWebResourceResponse(body, 200, L"OK", L"Content-Type: text/html; charset=utf-8", &response);
            if (response) args->put_Response(response);
            release(response);
            release(body);
            web->RemoveWebResourceRequestedFilter(view->html_url.c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT);
            view->html_url.clear();
            view->html.clear();
            return S_OK;
          }),
      &token);
  ICoreWebView2_4* web4 = nullptr;
  if (SUCCEEDED(v.web->QueryInterface(__uuidof(ICoreWebView2_4), reinterpret_cast<void**>(&web4)))) {
    web4->add_DownloadStarting(
        handler<ICoreWebView2DownloadStartingEventHandler, ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs*>(
            [id](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
              args->put_Cancel(TRUE);  // a download goes through DownloadListener, not to the host
              args->put_Handled(TRUE);  // nor through the browser's own window
              ICoreWebView2DownloadOperation* download = nullptr;
              if (FAILED(args->get_DownloadOperation(&download)) || !download) return S_OK;
              LPWSTR url = nullptr, disposition = nullptr, mime = nullptr;
              INT64 size = -1;
              download->get_Uri(&url);
              download->get_ContentDisposition(&disposition);
              download->get_MimeType(&mime);
              download->get_TotalBytesToReceive(&size);
              push_event(id, EventKind::kDownload, size, take(url), take(disposition), take(mime));
              release(download);
              return S_OK;
            }),
        &token);
    release(web4);
  }
  // The console of the page (logcat's "chromium" lines) and touch input.
  ICoreWebView2DevToolsProtocolEventReceiver* receiver = nullptr;
  if (SUCCEEDED(v.web->GetDevToolsProtocolEventReceiver(L"Runtime.consoleAPICalled", &receiver)) && receiver) {
    receiver->add_DevToolsProtocolEventReceived(
        handler<ICoreWebView2DevToolsProtocolEventReceivedEventHandler, ICoreWebView2*,
                ICoreWebView2DevToolsProtocolEventReceivedEventArgs*>(
            [id](ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) -> HRESULT {
              LPWSTR json = nullptr;
              args->get_ParameterObjectAsJson(&json);
              push_event(id, EventKind::kConsole, 0, "console", take(json));
              return S_OK;
            }),
        &token);
    release(receiver);
  }
  // Uncaught exceptions of the page (logcat's "Uncaught ..." console lines of Chromium).
  ICoreWebView2DevToolsProtocolEventReceiver* thrown = nullptr;
  if (SUCCEEDED(v.web->GetDevToolsProtocolEventReceiver(L"Runtime.exceptionThrown", &thrown)) && thrown) {
    thrown->add_DevToolsProtocolEventReceived(
        handler<ICoreWebView2DevToolsProtocolEventReceivedEventHandler, ICoreWebView2*,
                ICoreWebView2DevToolsProtocolEventReceivedEventArgs*>(
            [id](ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) -> HRESULT {
              LPWSTR json = nullptr;
              args->get_ParameterObjectAsJson(&json);
              push_event(id, EventKind::kConsole, 0, "exception", take(json));
              return S_OK;
            }),
        &token);
    release(thrown);
  }
  devtools(v, "Runtime.enable", "{}");
  devtools(v, "Emulation.setTouchEmulationEnabled", "{\"enabled\":true,\"maxTouchPoints\":5}");
  // Android's pages have no scrollbar of their own beside them: the View draws one over the page.
  devtools(v, "Emulation.setScrollbarsHidden", "{\"hidden\":true}");
  v.bridge = new Bridge(v.id);
  VARIANT var;
  VariantInit(&var);
  var.vt = VT_DISPATCH;
  var.pdispVal = v.bridge;
  v.web->AddHostObjectToScript(L"aaBridge", &var);
  // AddHostObjectToScript reaches the main frame only; Android's interfaces are in every frame
  // (Chromium's JavaBridge injects them into all of them): each iframe gets the object too.
  ICoreWebView2_4* frames = nullptr;
  if (SUCCEEDED(v.web->QueryInterface(__uuidof(ICoreWebView2_4), reinterpret_cast<void**>(&frames)))) {
    frames->add_FrameCreated(
        handler<ICoreWebView2FrameCreatedEventHandler, ICoreWebView2*, ICoreWebView2FrameCreatedEventArgs*>(
            [id](ICoreWebView2*, ICoreWebView2FrameCreatedEventArgs* args) -> HRESULT {
              View* view = find_view(id);
              ICoreWebView2Frame* frame = nullptr;
              if (!view || FAILED(args->get_Frame(&frame)) || !frame) return S_OK;
              add_bridge_to_frame(*view, frame);
              frame->Release();
              return S_OK;
            }),
        &token);
    release(frames);
  }
}

void create_view(View& v) {
  static ATOM cls = [] {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"AnyAndroidWebView";
    return RegisterClassW(&wc);
  }();
  (void)cls;
  // A top-level window out of every screen: WebView2 draws only in a visible window.
  v.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"AnyAndroidWebView", L"", WS_POPUP, -32000, -32000,
                           v.width, v.height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  ShowWindow(v.hwnd, SW_SHOWNOACTIVATE);
  int32_t id = v.id;
  with_env([id] {
    View* view = find_view(id);
    if (!view) return;
    if (!g_env) {
      push_event(id, EventKind::kFailed, 0, "WebView2 indisponible");
      return;
    }
    g_env->CreateCoreWebView2Controller(view->hwnd,
        handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>(
            [id](HRESULT r, ICoreWebView2Controller* c) -> HRESULT {
              View* v2 = find_view(id);
              if (!v2) return S_OK;
              if (FAILED(r) || !c) {
                push_event(id, EventKind::kFailed, 0, "contrôleur WebView2 refusé");
                return S_OK;
              }
              v2->controller = c;
              c->AddRef();
              c->get_CoreWebView2(&v2->web);
              ICoreWebView2Controller3* c3 = nullptr;
              if (SUCCEEDED(c->QueryInterface(__uuidof(ICoreWebView2Controller3), reinterpret_cast<void**>(&c3)))) {
                c3->put_ShouldDetectMonitorScaleChanges(FALSE);
                c3->put_RasterizationScale(v2->scale);
                release(c3);
              }
              RECT rc{0, 0, v2->width, v2->height};
              c->put_Bounds(rc);
              c->put_IsVisible(TRUE);
              setup_view(*v2);
              v2->ready = true;
              push_event(id, EventKind::kReady, 0, loader().browser);
              auto pending = std::move(v2->pending);
              for (auto& fn : pending) fn(*v2);
              activity(*v2);
              return S_OK;
            }));
  });
}

void destroy_view(View& v) {
  while (!v.documents.empty()) drop_document(v, v.documents.begin()->first);
  if (v.controller) v.controller->Close();
  release(v.web);
  release(v.controller);
  if (v.bridge) v.bridge->Release();
  if (v.hwnd) DestroyWindow(v.hwnd);
}

void thread_main(std::promise<void>* started) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  // Sizes are physical pixels (the view's), whatever the scale of the host's screens.
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  WNDCLASSW wc{};
  wc.lpfnWndProc = msg_proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"AnyAndroidWebViewThread";
  RegisterClassW(&wc);
  g_msg_window = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
  SetTimer(g_msg_window, kCaptureTimer, 50, nullptr);
  started->set_value();
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
}

// Cookies and storage are the profile's, but need a view: the first one, or a hidden one of its own.
int32_t g_profile_view = 0;

void with_profile(std::function<void(View&)> run) {
  post_task([run] {
    for (auto& [id, v] : g_views) {
      if (v->ready) {
        run(*v);
        return;
      }
    }
    if (!g_profile_view) {
      g_profile_view = g_next_view++;
      auto v = std::make_unique<View>();
      v->id = g_profile_view;
      View& ref = *v;
      g_views[g_profile_view] = std::move(v);
      create_view(ref);
    }
    View* v = find_view(g_profile_view);
    if (v && v->ready) {
      run(*v);
    } else if (v) {
      v->pending.push_back(run);
    }
  });
}

void with_cookies(std::function<void(ICoreWebView2CookieManager*)> fn) {
  with_profile([fn](View& v) {
    ICoreWebView2_2* web2 = nullptr;
    ICoreWebView2CookieManager* cm = nullptr;
    if (SUCCEEDED(v.web->QueryInterface(__uuidof(ICoreWebView2_2), reinterpret_cast<void**>(&web2)))) {
      web2->get_CookieManager(&cm);
      release(web2);
    }
    fn(cm);
    release(cm);
  });
}

// A clearing of the storage in progress, until WebView2 calls its completion handler (or drops it uncalled: it keeps the
// called ones a long time). The usage is asked after it, as Android's quota manager does one then the other: read
// meanwhile, the old figure would stay in WebView2's cache.
int32_t g_clearings = 0;
std::vector<std::function<void()>> g_after_clearings;

struct Clearing {
  bool ended = false;
  Clearing() { ++g_clearings; }
  ~Clearing() { end(); }
  void end() {
    if (std::exchange(ended, true) || --g_clearings) return;
    std::vector<std::function<void()>> waiting;
    waiting.swap(g_after_clearings);
    for (auto& run : waiting) run();
  }
  Clearing(const Clearing&) = delete;
  Clearing& operator=(const Clearing&) = delete;
};

// The answer of WebView2 a caller waits for, on another thread than WebView2's.
struct Answer {
  std::mutex lock;
  std::condition_variable changed;
  bool given = false;
  std::string text;

  void give(std::string s) {
    {
      std::lock_guard<std::mutex> guard(lock);
      given = true;
      text = std::move(s);
    }
    changed.notify_all();
  }
  std::string wait(int32_t timeout_ms) {
    std::unique_lock<std::mutex> guard(lock);
    changed.wait_for(guard, std::chrono::milliseconds(timeout_ms), [&] { return given; });
    return text;
  }
};

}  // namespace

std::string browser_version() { return loader().browser; }

void set_user_data_dir(const std::string& host_dir_utf8) {
  g_user_data_dir = widen(host_dir_utf8);
  // Rendering of a window out of every screen: Chromium would take it as hidden (occluded).
  SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS",
                          L"--disable-features=CalculateNativeWinOcclusion --disable-backgrounding-occluded-windows");
}

int32_t create(int32_t width, int32_t height, double scale) {
  int32_t id = g_next_view++;
  post_task([id, width, height, scale] {
    auto v = std::make_unique<View>();
    v->id = id;
    v->width = std::max(1, width);
    v->height = std::max(1, height);
    v->scale = scale > 0 ? scale : 1;
    View& ref = *v;
    g_views[id] = std::move(v);
    create_view(ref);
  });
  return id;
}

void destroy(int32_t view) {
  post_task([view] {
    auto it = g_views.find(view);
    if (it == g_views.end()) return;
    destroy_view(*it->second);
    g_views.erase(it);
    std::lock_guard<std::mutex> guard(g_frames_lock);
    g_frames.erase(view);
  });
}

void resize(int32_t view, int32_t width, int32_t height) {
  post_task([view, width, height] {
    View* v = find_view(view);
    if (!v) return;
    v->width = std::max(1, width);
    v->height = std::max(1, height);
    SetWindowPos(v->hwnd, nullptr, 0, 0, v->width, v->height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (v->ready) {
      RECT rc{0, 0, v->width, v->height};
      v->controller->put_Bounds(rc);
      activity(*v);
    }
  });
}

void navigate(int32_t view, const std::string& url, const std::vector<std::string>& headers) {
  on_view(view, [url, headers](View& v) {
    ++v.app_navigations;
    activity(v);
    std::wstring wurl = widen(url);
    if (!headers.empty() && g_env) {
      ICoreWebView2Environment2* env2 = nullptr;
      ICoreWebView2_2* web2 = nullptr;
      if (SUCCEEDED(g_env->QueryInterface(__uuidof(ICoreWebView2Environment2), reinterpret_cast<void**>(&env2))) &&
          SUCCEEDED(v.web->QueryInterface(__uuidof(ICoreWebView2_2), reinterpret_cast<void**>(&web2)))) {
        std::string h;
        for (const auto& line : headers) h += line + "\r\n";
        ICoreWebView2WebResourceRequest* req = nullptr;
        if (SUCCEEDED(env2->CreateWebResourceRequest(wurl.c_str(), L"GET", nullptr, widen(h).c_str(), &req))) {
          web2->NavigateWithWebResourceRequest(req);
          release(req);
          release(env2);
          release(web2);
          return;
        }
      }
      release(env2);
      release(web2);
    }
    if (FAILED(v.web->Navigate(wurl.c_str()))) {
      --v.app_navigations;
      push_event(v.id, EventKind::kError, -2, url, "net::ERR_INVALID_URL");
    }
  });
}

void load_html(int32_t view, const std::string& html, const std::string& base_url) {
  on_view(view, [html, base_url](View& v) {
    ++v.app_navigations;
    activity(v);
    bool web_base = base_url.rfind("http://", 0) == 0 || base_url.rfind("https://", 0) == 0;
    if (!web_base) {
      v.web->NavigateToString(widen(html).c_str());
      return;
    }
    v.html_url = widen(base_url);
    v.html = html;
    v.web->AddWebResourceRequestedFilter(v.html_url.c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT);
    v.web->Navigate(v.html_url.c_str());
  });
}

void post_url(int32_t view, const std::string& url, const std::vector<uint8_t>& body) {
  on_view(view, [url, body](View& v) {
    ++v.app_navigations;
    activity(v);
    ICoreWebView2Environment2* env2 = nullptr;
    ICoreWebView2_2* web2 = nullptr;
    if (g_env && SUCCEEDED(g_env->QueryInterface(__uuidof(ICoreWebView2Environment2), reinterpret_cast<void**>(&env2))) &&
        SUCCEEDED(v.web->QueryInterface(__uuidof(ICoreWebView2_2), reinterpret_cast<void**>(&web2)))) {
      IStream* stream = SHCreateMemStream(body.data(), UINT(body.size()));
      ICoreWebView2WebResourceRequest* req = nullptr;
      if (SUCCEEDED(env2->CreateWebResourceRequest(widen(url).c_str(), L"POST", stream,
                                                   L"Content-Type: application/x-www-form-urlencoded", &req))) {
        web2->NavigateWithWebResourceRequest(req);
      }
      release(req);
      release(stream);
    }
    release(env2);
    release(web2);
  });
}

void reload(int32_t view) {
  on_view(view, [](View& v) {
    ++v.app_navigations;
    v.web->Reload();
  });
}
void stop(int32_t view) {
  on_view(view, [](View& v) { v.web->Stop(); });
}
void go_back(int32_t view) {
  on_view(view, [](View& v) {
    ++v.app_navigations;
    v.web->GoBack();
  });
}
void go_forward(int32_t view) {
  on_view(view, [](View& v) {
    ++v.app_navigations;
    v.web->GoForward();
  });
}

void apply_settings(int32_t view, const Settings& settings) {
  post_task([view, settings] {
    View* v = find_view(view);
    if (!v) return;
    v->settings = settings;
    if (v->ready) apply_settings_now(*v);
  });
}

void evaluate(int32_t view, const std::string& script, int64_t callback) {
  on_view(view, [script, callback](View& v) {
    activity(v);
    int32_t id = v.id;
    v.web->ExecuteScript(widen(script).c_str(),
        handler<ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR>([id, callback](HRESULT r, LPCWSTR json) -> HRESULT {
          push_event(id, EventKind::kEvalResult, callback, SUCCEEDED(r) && json ? narrow(json) : "null");
          return S_OK;
        }));
  });
}

void add_interface(int32_t view, const std::string& name, const std::vector<std::string>& methods) {
  on_view(view, [name, methods](View& v) {
    v.interfaces[name] = methods;
    update_interfaces(v);
  });
}

void remove_interface(int32_t view, const std::string& name) {
  on_view(view, [name](View& v) {
    v.interfaces.erase(name);
    update_interfaces(v);
  });
}

void add_start_script(int32_t view, int64_t script, const std::string& code) {
  on_view(view, [script, code](View& v) { add_script(v, script, code); });
}

void remove_start_script(int32_t view, int64_t script) {
  on_view(view, [script](View& v) { remove_script(v, script); });
}

void post_message(int32_t view, int64_t document, const std::string& json) {
  on_view(view, [document, json](View& v) {
    auto it = v.documents.find(document);
    if (it == v.documents.end()) return;
    std::wstring message = widen(json);
    if (it->second) {
      it->second->PostWebMessageAsJson(message.c_str());
    } else {
      v.web->PostWebMessageAsJson(message.c_str());
    }
    activity(v);
  });
}

void reply_call(int64_t call, bool ok, const std::string& value) {
  {
    std::lock_guard<std::mutex> guard(g_calls_lock);
    g_replies[call] = {ok, value};
  }
  post_task([] {});  // wakes the thread's wait
}

void decide_navigation(int64_t navigation, bool cancel) {
  {
    std::lock_guard<std::mutex> guard(g_decisions_lock);
    g_decisions[navigation] = cancel;
  }
  post_task([] {});  // wakes the thread's wait
}

void touch(int32_t view, int32_t action, const std::vector<Finger>& fingers) {
  on_view(view, [action, fingers](View& v) {
    activity(v);
    static const char* types[] = {"touchStart", "touchEnd", "touchMove", "touchCancel"};
    if (action < 0 || action > 3) return;
    // Chromium lifts the fingers that are no longer listed.
    std::string points;
    if (action == 0 || action == 2) {
      for (const Finger& f : fingers) {
        char point[112];
        std::snprintf(point, sizeof point, "%s{\"x\":%.2f,\"y\":%.2f,\"id\":%d}", points.empty() ? "" : ",",
                      double(f.x) / v.scale, double(f.y) / v.scale, int(f.id));
        points += point;
      }
    }
    devtools(v, "Input.dispatchTouchEvent",
             std::string("{\"type\":\"") + types[action] + "\",\"touchPoints\":[" + points + "]}");
  });
}

void mouse(int32_t view, const MouseEvent& event) {
  on_view(view, [event](View& v) {
    activity(v);
    static const char* types[] = {"mouseMoved", "mousePressed", "mouseReleased", "mouseWheel"};
    const auto name = [](int32_t button) {
      return button & 1 ? "left" : button & 2 ? "right" : button & 4 ? "middle" : "none";
    };
    const bool click = event.action == MouseEvent::Action::kPress || event.action == MouseEvent::Action::kRelease;
    // The page's modifiers: Alt 1, Ctrl 2, Meta 4, Shift 8; MouseEvent.buttons has the bits of Android's BUTTON_*.
    const int32_t meta = event.meta_state;
    const int modifiers = (meta & 0x2 ? 1 : 0) | (meta & 0x1000 ? 2 : 0) | (meta & 0x10000 ? 4 : 0) | (meta & 0x1 ? 8 : 0);
    constexpr double kScrollFactor = 64;  // config_verticalScrollFactor and config_horizontalScrollFactor, in dp
    char params[352];
    std::snprintf(params, sizeof params,
                  "{\"type\":\"%s\",\"x\":%.2f,\"y\":%.2f,\"modifiers\":%d,\"button\":\"%s\",\"buttons\":%d,"
                  "\"clickCount\":%d,\"deltaX\":%.2f,\"deltaY\":%.2f,\"pointerType\":\"mouse\"}",
                  types[int(event.action)], double(event.x) / v.scale, double(event.y) / v.scale, modifiers,
                  name(click ? event.button : event.buttons), int(event.buttons & 7), click ? 1 : 0,
                  double(event.horizontal) * kScrollFactor, -double(event.vertical) * kScrollFactor);
    devtools(v, "Input.dispatchMouseEvent", params);
  });
}

void insert_text(int32_t view, const std::string& text) {
  on_view(view, [text](View& v) {
    activity(v);
    devtools(v, "Input.insertText", "{\"text\":" + json_quote(text) + "}");
  });
}

void compose_text(int32_t view, const std::string& text, int32_t caret) {
  on_view(view, [text, at = std::to_string(caret)](View& v) {
    activity(v);
    devtools(v, "Input.imeSetComposition",
             "{\"text\":" + json_quote(text) + ",\"selectionStart\":" + at + ",\"selectionEnd\":" + at + "}");
  });
}

void press_key(int32_t view, const std::string& key) {
  on_view(view, [key](View& v) {
    activity(v);
    static const std::map<std::string, int> codes = {
        {"Backspace", 8}, {"Tab", 9}, {"Enter", 13}, {"Escape", 27}, {"ArrowLeft", 37},
        {"ArrowUp", 38}, {"ArrowRight", 39}, {"ArrowDown", 40}, {"Delete", 46}};
    auto it = codes.find(key);
    int code = it == codes.end() ? 0 : it->second;
    std::string common = "\"key\":" + json_quote(key) + ",\"code\":" + json_quote(key) +
                         ",\"windowsVirtualKeyCode\":" + std::to_string(code);
    std::string text = key == "Enter" ? ",\"text\":\"\\r\"" : "";
    devtools(v, "Input.dispatchKeyEvent", "{\"type\":\"keyDown\"," + common + text + "}");
    devtools(v, "Input.dispatchKeyEvent", "{\"type\":\"keyUp\"," + common + "}");
  });
}

void print_pdf(int32_t view, int64_t request, const Paper& paper, const std::string& pages) {
  std::ostringstream params;
  params.imbue(std::locale::classic());
  params << "{\"printBackground\":true,\"paperWidth\":" << paper.width << ",\"paperHeight\":" << paper.height << ",\"marginLeft\":" << paper.left
         << ",\"marginTop\":" << paper.top << ",\"marginRight\":" << paper.right << ",\"marginBottom\":" << paper.bottom
         << ",\"pageRanges\":" << json_quote(pages) << "}";
  on_view(view, [request, text = params.str()](View& v) {
    const int32_t id = v.id;
    const auto done = [id, request](HRESULT r, LPCWSTR json) -> HRESULT {
      std::string data;
      if (SUCCEEDED(r) && json) {
        data = narrow(json);
        constexpr std::string_view kBefore = "\"data\":\"";
        const size_t from = data.find(kBefore);
        const size_t to = from == data.npos ? from : data.find('"', from + kBefore.size());
        data = to == data.npos ? std::string() : data.substr(from + kBefore.size(), to - from - kBefore.size());
      }
      push_event(id, EventKind::kPdf, request, std::move(data));
      return S_OK;
    };
    if (FAILED(v.web->CallDevToolsProtocolMethod(L"Page.printToPDF", widen(text).c_str(),
            handler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>(done)))) {
      done(E_FAIL, nullptr);
    }
  });
}

bool copy_frame(int32_t view, std::vector<uint32_t>& pixels, int32_t& width, int32_t& height) {
  std::lock_guard<std::mutex> guard(g_frames_lock);
  auto it = g_frames.find(view);
  if (it == g_frames.end() || it->second.pixels.empty()) return false;
  pixels = it->second.pixels;
  width = it->second.width;
  height = it->second.height;
  return true;
}

std::string get_cookies(const std::string& url, int32_t timeout_ms) {
  auto answer = std::make_shared<Answer>();
  with_cookies([url, answer](ICoreWebView2CookieManager* cm) {
    if (!cm || FAILED(cm->GetCookies(widen(url).c_str(),
                   handler<ICoreWebView2GetCookiesCompletedHandler, HRESULT, ICoreWebView2CookieList*>(
                       [answer](HRESULT r, ICoreWebView2CookieList* list) -> HRESULT {
                         std::string out;
                         UINT n = 0;
                         if (SUCCEEDED(r) && list) list->get_Count(&n);
                         for (UINT i = 0; i < n; ++i) {
                           ICoreWebView2Cookie* c = nullptr;
                           if (FAILED(list->GetValueAtIndex(i, &c)) || !c) continue;
                           LPWSTR name = nullptr, value = nullptr;
                           c->get_Name(&name);
                           c->get_Value(&value);
                           if (!out.empty()) out += "; ";
                           out += take(name) + "=" + take(value);
                           c->Release();
                         }
                         answer->give(out);
                         return S_OK;
                       })))) {
      answer->give({});
    }
  });
  return answer->wait(timeout_ms);
}

void set_cookie(const std::string& url, const std::string& cookie) {
  // "name=value; Domain=...; Path=...; Max-Age=...; Secure; HttpOnly", as Set-Cookie.
  std::string host;
  size_t sep = url.find("://");
  if (sep != std::string::npos) {
    size_t end = url.find_first_of("/?#", sep + 3);
    host = url.substr(sep + 3, end == std::string::npos ? std::string::npos : end - sep - 3);
    size_t at = host.rfind('@');
    if (at != std::string::npos) host = host.substr(at + 1);
    size_t colon = host.find(':');
    if (colon != std::string::npos) host = host.substr(0, colon);
  }
  auto trim = [](std::string s) {
    size_t b = s.find_first_not_of(" \t"), e = s.find_last_not_of(" \t");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
  };
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= cookie.size()) {
    size_t semi = cookie.find(';', start);
    parts.push_back(trim(cookie.substr(start, semi == std::string::npos ? std::string::npos : semi - start)));
    if (semi == std::string::npos) break;
    start = semi + 1;
  }
  if (parts.empty() || parts[0].find('=') == std::string::npos) return;
  std::string name = trim(parts[0].substr(0, parts[0].find('='))), value = trim(parts[0].substr(parts[0].find('=') + 1));
  std::string domain = host, path = "/";
  bool secure = false, http_only = false;
  double max_age = -1;
  for (size_t i = 1; i < parts.size(); ++i) {
    std::string key = parts[i].substr(0, parts[i].find('=')), val;
    if (parts[i].find('=') != std::string::npos) val = trim(parts[i].substr(parts[i].find('=') + 1));
    for (auto& ch : key) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    key = trim(key);
    if (key == "domain" && !val.empty()) domain = val;
    else if (key == "path" && !val.empty()) path = val;
    else if (key == "secure") secure = true;
    else if (key == "httponly") http_only = true;
    else if (key == "max-age") max_age = std::atof(val.c_str());
  }
  with_cookies([=](ICoreWebView2CookieManager* cm) {
    if (!cm) return;
    ICoreWebView2Cookie* c = nullptr;
    if (FAILED(cm->CreateCookie(widen(name).c_str(), widen(value).c_str(), widen(domain).c_str(), widen(path).c_str(), &c)) || !c) return;
    c->put_IsSecure(secure);
    c->put_IsHttpOnly(http_only);
    if (max_age >= 0) {
      FILETIME ft;
      GetSystemTimeAsFileTime(&ft);
      double now = double((uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime) - 116444736000000000ull) / 1e7;
      c->put_Expires(now + max_age);
    }
    cm->AddOrUpdateCookie(c);
    c->Release();
  });
}

void remove_all_cookies() {
  with_cookies([](ICoreWebView2CookieManager* cm) {
    if (cm) cm->DeleteAllCookies();
  });
}

void clear_storage(const std::string& origin) {
  with_profile([origin](View& v) {
    auto clearing = std::make_shared<Clearing>();
    if (!origin.empty()) {
      const std::string params = "{\"origin\":" + json_quote(origin) + ",\"storageTypes\":\"indexeddb,local_storage,websql\"}";
      v.web->CallDevToolsProtocolMethod(L"Storage.clearDataForOrigin", widen(params).c_str(),
          handler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>(
              [clearing](HRESULT, LPCWSTR) -> HRESULT {
                clearing->end();
                return S_OK;
              }));
      return;
    }
    ICoreWebView2_13* web13 = nullptr;
    ICoreWebView2Profile* profile = nullptr;
    ICoreWebView2Profile2* profile2 = nullptr;
    if (SUCCEEDED(v.web->QueryInterface(__uuidof(ICoreWebView2_13), reinterpret_cast<void**>(&web13)))) web13->get_Profile(&profile);
    if (profile && SUCCEEDED(profile->QueryInterface(__uuidof(ICoreWebView2Profile2), reinterpret_cast<void**>(&profile2)))) {
      profile2->ClearBrowsingData(COREWEBVIEW2_BROWSING_DATA_KINDS_INDEXED_DB | COREWEBVIEW2_BROWSING_DATA_KINDS_LOCAL_STORAGE |
                                      COREWEBVIEW2_BROWSING_DATA_KINDS_WEB_SQL,
                                  handler<ICoreWebView2ClearBrowsingDataCompletedHandler, HRESULT>(
                                      [clearing](HRESULT) -> HRESULT {
                                        clearing->end();
                                        return S_OK;
                                      }));
    }
    release(profile2);
    release(profile);
    release(web13);
  });
}

std::string storage_usage(const std::string& origin, int32_t timeout_ms) {
  auto answer = std::make_shared<Answer>();
  auto ask = [origin, answer] {
    with_profile([origin, answer](View& v) {
      if (FAILED(v.web->CallDevToolsProtocolMethod(L"Storage.getUsageAndQuota", widen("{\"origin\":" + json_quote(origin) + "}").c_str(),
              handler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>(
                  [answer](HRESULT r, LPCWSTR json) -> HRESULT {
                    answer->give(SUCCEEDED(r) && json ? narrow(json) : "");
                    return S_OK;
                  })))) {
        answer->give({});
      }
    });
  };
  with_profile([ask](View&) {
    if (g_clearings) {
      g_after_clearings.push_back(ask);
    } else {
      ask();
    }
  });
  return answer->wait(timeout_ms);
}

#endif  // _WIN32

bool next_event(Event& out, int32_t timeout_ms, const bool* stop) {
  std::unique_lock<std::mutex> lock(g_events_lock);
  g_events_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                       [&] { return !g_events.empty() || (stop && *stop); });
  if (g_events.empty()) return false;
  out = std::move(g_events.front());
  g_events.pop_front();
  return true;
}

}  // namespace aa::webview
