// Natives of aa.host.webkit.WebViewHost: the application's WebViewFactoryProvider (host DEX)
// over the WebView2 host of runtime/webview (ADR-010). Every call only queues work for the
// WebView2 thread, except nativeGetCookies, nativeStorageUsage and nativeNextEvent, which wait with the GIL released.
#include <algorithm>
#include <atomic>
#include <cstring>
#include <vector>

#include "framework-bridge/internal.h"
#include "webview_host.h"

namespace aa::bridge {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

namespace {

std::vector<std::string> string_array(Runtime& rt, Handle h) {
  std::vector<std::string> out;
  if (h == kNull) return out;
  auto& arr = rt.array(h, "String[]");
  for (uint32_t i = 0; i < arr.length; ++i) {
    Handle s = kNull;
    std::memcpy(&s, arr.data.data() + size_t(i) * 4, 4);
    if (s != kNull) out.push_back(rt.string_utf8(s));
  }
  return out;
}

std::string utf8(Runtime& rt, Handle h) { return h == kNull ? std::string() : rt.string_utf8(h); }

}  // namespace

void register_android_webkit(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  const char* c = "Laa/host/webkit/WebViewHost;";
  r.bind(c, "nativeBrowserVersion", "()Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    std::string v = webview::browser_version();
    return v.empty() ? kNull : rt.new_string_utf8(v);
  });
  // WebViewFactory.getProviderClass: the class of the host's provider instead of that of the
  // WebView package. getProvider keeps its own checks (privileged processes, disableWebView) and
  // creates it when the application first needs it: until then, WebView.setDataDirectorySuffix is
  // accepted, as on a phone.
  static std::atomic<bool> installed{false};
  r.bind(c, "nativeInstall", "()V", [](Runtime&, NativeArgs&) -> uint64_t {
    installed = true;
    return 0;
  });
  r.intrinsic("Landroid/webkit/WebViewFactory;", "getProviderClass", "()Ljava/lang/Class;",
              [](Runtime& rt, NativeArgs&) -> uint64_t {
                if (!installed) {
                  const rt::Frame& f = rt.current_thread()->frames.back();
                  return rt.invoke_bytecode(f.method, f.regs, f.nregs);
                }
                return rt.call_static("Laa/host/webkit/WebViewHost;", "providerClass", "()Ljava/lang/Class;", {});
              }, "WebView de l'hôte, sur WebView2 (ADR-010)");
  // The browser's data: beside the application's data in its host area, which the application
  // does not see (Chromium's own files), or the default folder of WebView2 without a sandbox. A
  // process that sets a suffix has its own, as its app_webview_<suffix> on a phone.
  r.bind(c, "nativeInit", "(Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const std::string suffix = utf8(rt, a.h(0));
    auto& vfs = libcore_config().vfs;
    std::filesystem::path area = vfs ? vfs->host_area() : std::filesystem::path();
    std::string dir;
    if (!area.empty()) {
      const std::string name = suffix.empty() ? "webview2" : "webview2_" + suffix;
      std::u8string u = (area / std::u8string(name.begin(), name.end())).u8string();
      dir.assign(u.begin(), u.end());
    }
    webview::set_user_data_dir(dir);
    return 0;
  });
  r.bind(c, "nativeCreate", "(IIF)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(webview::create(a.i32(0), a.i32(1), double(a.f32(2))));
  });
  r.bind(c, "nativeDestroy", "(I)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    webview::destroy(a.i32(0));
    return 0;
  });
  r.bind(c, "nativeResize", "(III)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    webview::resize(a.i32(0), a.i32(1), a.i32(2));
    return 0;
  });
  r.bind(c, "nativeNavigate", "(ILjava/lang/String;[Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::navigate(a.i32(0), utf8(rt, a.h(1)), string_array(rt, a.h(2)));
    return 0;
  });
  r.bind(c, "nativeLoadHtml", "(ILjava/lang/String;Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::load_html(a.i32(0), utf8(rt, a.h(1)), utf8(rt, a.h(2)));
    return 0;
  });
  r.bind(c, "nativePostUrl", "(ILjava/lang/String;[B)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::vector<uint8_t> body;
    if (a.h(2) != kNull) body = rt.array(a.h(2), "byte[]").data;
    webview::post_url(a.i32(0), utf8(rt, a.h(1)), body);
    return 0;
  });
  // 0 reload, 1 stop, 2 back, 3 forward.
  r.bind(c, "nativeCommand", "(II)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    int32_t v = a.i32(0);
    switch (a.i32(1)) {
      case 0: webview::reload(v); break;
      case 1: webview::stop(v); break;
      case 2: webview::go_back(v); break;
      case 3: webview::go_forward(v); break;
      default: break;
    }
    return 0;
  });
  r.bind(c, "nativeSettings", "(IZLjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::Settings s;
    s.javascript = a.z(1);
    s.user_agent = utf8(rt, a.h(2));
    webview::apply_settings(a.i32(0), s);
    return 0;
  });
  r.bind(c, "nativeEvaluate", "(ILjava/lang/String;J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::evaluate(a.i32(0), utf8(rt, a.h(1)), a.i64(2));
    return 0;
  });
  r.bind(c, "nativeAddInterface", "(ILjava/lang/String;[Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::add_interface(a.i32(0), utf8(rt, a.h(1)), string_array(rt, a.h(2)));
    return 0;
  });
  r.bind(c, "nativeRemoveInterface", "(ILjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::remove_interface(a.i32(0), utf8(rt, a.h(1)));
    return 0;
  });
  r.bind(c, "nativeAddStartScript", "(IJLjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::add_start_script(a.i32(0), a.i64(1), utf8(rt, a.h(3)));
    return 0;
  });
  r.bind(c, "nativeRemoveStartScript", "(IJ)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    webview::remove_start_script(a.i32(0), a.i64(1));
    return 0;
  });
  r.bind(c, "nativePostMessage", "(IJLjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::post_message(a.i32(0), a.i64(1), utf8(rt, a.h(3)));
    return 0;
  });
  r.bind(c, "nativeReplyCall", "(JZLjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::reply_call(a.i64(0), a.z(2), utf8(rt, a.h(3)));
    return 0;
  });
  r.bind(c, "nativeDecideNavigation", "(JZ)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    webview::decide_navigation(a.i64(0), a.z(2));
    return 0;
  });
  r.bind(c, "nativeTouch", "(II[I[F)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(2) == kNull || a.h(3) == kNull) rt.throw_npe("doigts");
    rt::ArrayObject& ids = rt.array(a.h(2), "int[]");
    rt::ArrayObject& points = rt.array(a.h(3), "float[]");
    if (points.length != ids.length * 2) return 0;
    std::vector<webview::Finger> fingers(ids.length);
    for (size_t i = 0; i < fingers.size(); i++) {
      std::memcpy(&fingers[i].id, ids.data.data() + i * 4, 4);
      std::memcpy(&fingers[i].x, points.data.data() + i * 8, 4);
      std::memcpy(&fingers[i].y, points.data.data() + i * 8 + 4, 4);
    }
    webview::touch(a.i32(0), a.i32(1), fingers);
    return 0;
  });
  r.bind(c, "nativeMouse", "(IIFFIIIFF)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    webview::MouseEvent e;
    e.action = webview::MouseEvent::Action(std::clamp(a.i32(1), 0, 3));
    e.x = a.f32(2);
    e.y = a.f32(3);
    e.buttons = a.i32(4);
    e.button = a.i32(5);
    e.meta_state = a.i32(6);
    e.horizontal = a.f32(7);
    e.vertical = a.f32(8);
    webview::mouse(a.i32(0), e);
    return 0;
  });
  r.bind(c, "nativeInsertText", "(ILjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::insert_text(a.i32(0), utf8(rt, a.h(1)));
    return 0;
  });
  r.bind(c, "nativeComposeText", "(ILjava/lang/String;I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::compose_text(a.i32(0), utf8(rt, a.h(1)), a.i32(2));
    return 0;
  });
  r.bind(c, "nativePressKey", "(ILjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::press_key(a.i32(0), utf8(rt, a.h(1)));
    return 0;
  });
  // (view, number of the request, {width, height, left, top, right, bottom} in inches, pages): an event PDF.
  r.bind(c, "nativePrintPdf", "(IJ[FLjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    float n[6] = {};
    std::memcpy(n, rt.array(a.h(3), "float[]").data.data(), sizeof n);
    webview::print_pdf(a.i32(0), a.i64(1), {n[0], n[1], n[2], n[3], n[4], n[5]}, utf8(rt, a.h(4)));
    return 0;
  });
  // The last image: its ARGB pixels, its size in size[0] and size[1]; null before the first.
  r.bind(c, "nativeCopyFrame", "(I[I)[I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::vector<uint32_t> pixels;
    int32_t w = 0, h = 0;
    if (!webview::copy_frame(a.i32(0), pixels, w, h)) return kNull;
    auto& size = rt.array(a.h(1), "int[]");
    if (size.length >= 2) {
      std::memcpy(size.data.data(), &w, 4);
      std::memcpy(size.data.data() + 4, &h, 4);
    }
    Handle out = rt.new_array("[I", int32_t(pixels.size()));
    std::memcpy(rt.array(out, "int[]").data.data(), pixels.data(), pixels.size() * 4);
    return out;
  });
  r.bind(c, "nativeGetCookies", "(Ljava/lang/String;)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string url = utf8(rt, a.h(0)), out;
    rt.run_blocking([&] { out = webview::get_cookies(url, 10000); });
    return out.empty() ? kNull : rt.new_string_utf8(out);
  });
  r.bind(c, "nativeSetCookie", "(Ljava/lang/String;Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::set_cookie(utf8(rt, a.h(0)), utf8(rt, a.h(1)));
    return 0;
  });
  r.bind(c, "nativeRemoveAllCookies", "()V", [](Runtime&, NativeArgs&) -> uint64_t {
    webview::remove_all_cookies();
    return 0;
  });
  // The storage of an origin, or of all for null.
  r.bind(c, "nativeClearStorage", "(Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::clear_storage(a.h(0) ? utf8(rt, a.h(0)) : std::string());
    return 0;
  });
  r.bind(c, "nativeStorageUsage", "(Ljava/lang/String;)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string origin = utf8(rt, a.h(0)), out;
    rt.run_blocking([&] { out = webview::storage_usage(origin, 10000); });
    return out.empty() ? kNull : rt.new_string_utf8(out);
  });
  // The next event, {view, kind, id, a, b, c}, or null after timeoutMs.
  r.bind(c, "nativeNextEvent", "(I)[Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    webview::Event e;
    int32_t timeout = a.i32(0);
    bool got = false;
    rt.run_blocking([&] {
      bool stop = rt.shutting_down();
      got = webview::next_event(e, timeout, &stop);
    });
    if (!got) return kNull;
    std::string fields[6] = {std::to_string(e.view), std::to_string(int32_t(e.kind)), std::to_string(e.id), e.a, e.b, e.c};
    Handle arr = rt.new_array("[Ljava/lang/String;", 6);
    rt::GlobalRef keep(rt, arr);
    for (int i = 0; i < 6; ++i) {
      Handle s = rt.new_string_utf8(fields[i]);
      std::memcpy(rt.array(arr, "String[]").data.data() + size_t(i) * 4, &s, 4);
    }
    return arr;
  }, S::kSupported);
}

}  // namespace aa::bridge
