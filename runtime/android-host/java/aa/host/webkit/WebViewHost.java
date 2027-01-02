package aa.host.webkit;

import aa.host.Launcher;
import aa.host.Reflect;
import java.util.HashMap;
import java.util.Map;

/**
 * The WebView of the application over WebView2 (ADR-010): natives of the host
 * (android_webkit.cpp), the thread that receives what WebView2 reports, and the installation of
 * the provider.
 *
 * <p>WebView2 lives on a thread of its own, which never runs Java: what it reports comes back
 * here as events. A call of the page's JavaScript to an interface runs on this thread, as the
 * "JavaBridge" thread of Chromium runs it; the rest goes to the thread of the WebView (its
 * Looper), as WebViewClient and WebChromeClient expect.
 */
public final class WebViewHost {
  static final int READY = 1;
  static final int PAGE_STARTED = 2;
  static final int PAGE_FINISHED = 3;
  static final int ERROR = 4;
  static final int TITLE = 5;
  static final int URL_CHANGED = 6;
  static final int SHOULD_OVERRIDE = 7;
  static final int EVAL_RESULT = 8;
  static final int JS_CALL = 9;
  static final int FRAME = 10;
  static final int CONSOLE = 11;
  static final int PROGRESS = 12;
  static final int FAILED = 13;
  static final int DOWNLOAD = 14;
  static final int WEB_MESSAGE = 15;
  static final int DOCUMENT_GONE = 16;
  static final int PDF = 17;

  private static final Map<Integer, HostWebView> views = new HashMap<>();
  private static boolean checked;
  private static String version;
  private static Thread dispatcher;

  private WebViewHost() {}

  /** The version of the WebView2 browser, null without WebView2 (no WebView on this device). */
  public static synchronized String browserVersion() {
    if (!checked) {
      checked = true;
      version = nativeBrowserVersion();
    }
    return version;
  }

  public static boolean available() {
    return browserVersion() != null;
  }

  /**
   * Before ActivityThread.main: WebViewFactory.getProvider, on the first WebView, will create this
   * provider ({@link #providerClass}). It refuses the privileged processes itself.
   */
  public static void install() {
    if (!available()) return;
    int appId = ((Integer) Reflect.callStatic(Reflect.type("android.os.Process"), "myUid")) % 100000;
    if (appId == 0 || appId == 1000 || appId == 1001 || appId == 1002 || appId == 1027) return;
    nativeInstall();
    Launcher.log("WebView : WebView2 " + version);
  }

  /** What WebViewFactory.getProviderClass answers: a class with a static create(WebViewDelegate). */
  static Class<?> providerClass() {
    return HostFactoryProvider.class;
  }

  /** The user agent of Android's WebView, with the Chromium version of WebView2. */
  static String defaultUserAgent() {
    Class<?> build = Reflect.type("android.os.Build");
    Class<?> v = Reflect.type("android.os.Build$VERSION");
    return "Mozilla/5.0 (Linux; Android " + Reflect.getStatic(v, "RELEASE") + "; " + Reflect.getStatic(build, "MODEL")
        + " Build/" + Reflect.getStatic(build, "ID") + "; wv) AppleWebKit/537.36 (KHTML, like Gecko) Version/4.0 Chrome/"
        + browserVersion() + " Mobile Safari/537.36";
  }

  /** Where Chromium answers what no WebView of its own asked. */
  static void onMain(Runnable r) {
    new android.os.Handler(android.os.Looper.getMainLooper()).post(r);
  }

  static synchronized void register(HostWebView view) {
    views.put(view.id, view);
    if (dispatcher == null) {
      dispatcher = new Thread(WebViewHost::dispatch, "WebView2");
      dispatcher.setDaemon(true);
      dispatcher.start();
    }
  }

  static synchronized void unregister(int id) {
    views.remove(id);
  }

  private static synchronized HostWebView view(int id) {
    return views.get(id);
  }

  private static void dispatch() {
    while (true) {
      String[] e = nativeNextEvent(1000);
      if (e == null) continue;
      int id = Integer.parseInt(e[0]);
      int kind = Integer.parseInt(e[1]);
      long arg = Long.parseLong(e[2]);
      HostWebView v = view(id);
      switch (kind) {
        case JS_CALL: {
          String[] reply = v == null ? new String[] {null, "\"WebView détruite\""} : v.callInterface(e[3], e[4], e[5]);
          nativeReplyCall(arg, reply[0] != null, reply[0] != null ? reply[0] : reply[1]);
          break;
        }
        case CONSOLE:
          console(e[3], e[4]);
          break;
        case FAILED:
          Launcher.log("WebView : " + e[3]);
          break;
        default:
          if (v != null) {
            v.post(() -> v.onEvent(kind, arg, e[3], e[4], e[5]));
          } else if (kind == SHOULD_OVERRIDE) {
            nativeDecideNavigation(arg, false);
          }
      }
    }
  }

  /** The page's console, as logcat's "chromium" lines; and alert(). */
  private static void console(String what, String json) {
    if (what.equals("dialog")) {
      Launcher.log("WebView : dialogue « " + json + " »");
      return;
    }
    if (what.equals("exception")) {
      String text = json;
      try {
        org.json.JSONObject details = new org.json.JSONObject(json).optJSONObject("exceptionDetails");
        org.json.JSONObject exception = details == null ? null : details.optJSONObject("exception");
        text = exception != null ? exception.optString("description") : details != null ? details.optString("text") : json;
        if (details != null && !details.optString("url").isEmpty()) text += " (" + details.optString("url") + ")";
      } catch (org.json.JSONException e) {
        // the raw parameters
      }
      Launcher.log("WebView : exception non rattrapée : " + text);
      return;
    }
    StringBuilder text = new StringBuilder();
    String level = "log";
    try {
      org.json.JSONObject o = new org.json.JSONObject(json);
      level = o.optString("type");
      org.json.JSONArray args = o.optJSONArray("args");
      for (int i = 0; args != null && i < args.length(); i++) {
        org.json.JSONObject a = (org.json.JSONObject) args.get(i);
        Object value = a.opt("value");
        if (text.length() > 0) text.append(' ');
        text.append(value != null ? String.valueOf(value) : a.optString("description"));
      }
    } catch (org.json.JSONException | ClassCastException ex) {
      text.append(json);
    }
    Launcher.log("WebView : console " + level + " : " + text);
  }

  static native String nativeBrowserVersion();
  static native void nativeInit(String suffix);

  private static native void nativeInstall();
  static native int nativeCreate(int width, int height, float scale);
  static native void nativeDestroy(int view);
  static native void nativeResize(int view, int width, int height);
  static native void nativeNavigate(int view, String url, String[] headers);
  static native void nativeLoadHtml(int view, String html, String baseUrl);
  static native void nativePostUrl(int view, String url, byte[] body);
  static native void nativeCommand(int view, int command);
  static native void nativeSettings(int view, boolean javascript, String userAgent);
  static native void nativeEvaluate(int view, String script, long callback);
  static native void nativeAddInterface(int view, String name, String[] methods);
  static native void nativeRemoveInterface(int view, String name);
  static native void nativeAddStartScript(int view, long script, String code);
  static native void nativeRemoveStartScript(int view, long script);
  static native void nativePostMessage(int view, long document, String json);
  static native void nativeReplyCall(long call, boolean ok, String value);
  static native void nativeDecideNavigation(long navigation, boolean cancel);
  static native void nativeTouch(int view, int action, int[] ids, float[] points);
  static native void nativeMouse(int view, int action, float x, float y, int buttons, int button, int meta,
      float horizontal, float vertical);
  static native void nativeInsertText(int view, String text);
  static native void nativeComposeText(int view, String text, int caret);
  static native void nativePressKey(int view, String key);
  static native void nativePrintPdf(int view, long request, float[] inches, String pages);
  static native int[] nativeCopyFrame(int view, int[] size);
  static native String nativeGetCookies(String url);
  static native void nativeSetCookie(String url, String cookie);
  static native void nativeRemoveAllCookies();
  static native void nativeClearStorage(String origin);
  static native String nativeStorageUsage(String origin);
  static native String[] nativeNextEvent(int timeoutMs);
}
