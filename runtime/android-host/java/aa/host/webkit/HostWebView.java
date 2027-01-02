package aa.host.webkit;

import aa.host.Launcher;
import aa.host.Reflect;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.os.Handler;
import android.os.Looper;
import android.print.PrintDocumentAdapter;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.webkit.DownloadListener;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.webkit.WebViewProvider;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * A WebView's provider: a WebView2 instance of the host (ADR-010). The page is drawn from the
 * last image WebView2 made, touches and keys go to it through the DevTools protocol, and what it
 * reports reaches WebViewClient and WebChromeClient on the WebView's thread. The getters (URL,
 * title, history) answer from the last events: no call waits for WebView2.
 *
 * <p>Methods of WebViewProvider left out (find in page, archives, zoom, hit tests)
 * answer a neutral value, logged once.
 */
final class HostWebView implements WebViewProvider, WebViewProvider.ViewDelegate, WebViewProvider.ScrollDelegate {
  // WebViewClient.ERROR_*.
  private static final int ERROR_UNKNOWN = -1;
  private static final int ERROR_HOST_LOOKUP = -2;
  private static final int ERROR_AUTHENTICATION = -4;
  private static final int ERROR_PROXY_AUTHENTICATION = -5;
  private static final int ERROR_CONNECT = -6;
  private static final int ERROR_IO = -7;
  private static final int ERROR_TIMEOUT = -8;
  private static final int ERROR_REDIRECT_LOOP = -9;
  private static final int ERROR_FAILED_SSL_HANDSHAKE = -11;
  private static final int TYPE_WEB_EDIT_TEXT = 0x1 | 0xA0;  // InputType.TYPE_CLASS_TEXT | TYPE_TEXT_VARIATION_WEB_EDIT_TEXT

  final WebView webView;
  private final WebView.PrivateAccess access;
  int id;
  private Handler handler;
  private HostWebSettings settings;
  private WebViewClient client;
  private WebChromeClient chrome;
  private DownloadListener downloads;
  private String url, originalUrl, title;
  private int progress;
  private boolean canGoBack, canGoForward, destroyed;
  private final Map<String, Object> interfaces = new HashMap<>();
  private final Map<Long, ValueCallback<String>> evaluations = new HashMap<>();
  private long nextEvaluation = 1;
  private final Map<Long, ValueCallback<String>> prints = new HashMap<>();
  private long nextPrint = 1;
  private final List<Runnable> awaitingFrame = new ArrayList<>();
  private SupportLibrary.Page supportLibrary;
  private final WebGeolocation geolocation = new WebGeolocation(this);
  private Bitmap bitmap;
  private boolean frameReady;
  private int background = 0xFFFFFFFF;

  HostWebView(WebView webView, WebView.PrivateAccess access) {
    this.webView = webView;
    this.access = access;
  }

  void post(Runnable r) {
    if (handler != null) handler.post(r);
  }

  void applySettings(boolean javascript, String userAgent) {
    if (!destroyed) WebViewHost.nativeSettings(id, javascript, userAgent);
  }

  // --- WebViewProvider ---

  public void init(Map<String, Object> javaScriptInterfaces, boolean privateBrowsing) {
    handler = new Handler(Looper.myLooper());
    Object metrics = Reflect.call(Reflect.call(webView.getContext(), "getResources"), "getDisplayMetrics");
    float density = (Float) Reflect.get(metrics, "density");
    int width = (Integer) Reflect.get(metrics, "widthPixels");
    int height = (Integer) Reflect.get(metrics, "heightPixels");
    id = WebViewHost.nativeCreate(width, height, density);
    WebViewHost.register(this);
    settings = new HostWebSettings(this);
    settings.setJavaScriptEnabled(false);
    geolocation.start();
    webView.setWillNotDraw(false);
    webView.setFocusable(true);
    webView.setFocusableInTouchMode(true);
    if (javaScriptInterfaces != null) {
      for (Map.Entry<String, Object> e : javaScriptInterfaces.entrySet()) addJavascriptInterface(e.getValue(), e.getKey());
    }
  }

  public WebSettings getSettings() {
    return settings;
  }

  public void loadUrl(String url) {
    loadUrl(url, null);
  }

  public void loadUrl(String url, Map<String, String> headers) {
    if (url == null || destroyed) return;
    if (url.startsWith("javascript:")) {
      WebViewHost.nativeEvaluate(id, url.substring("javascript:".length()), 0);
      return;
    }
    List<String> lines = new ArrayList<>();
    if (headers != null) {
      for (Map.Entry<String, String> e : headers.entrySet()) lines.add(e.getKey() + ": " + e.getValue());
    }
    this.url = url;
    if (originalUrl == null) originalUrl = url;
    WebViewHost.nativeNavigate(id, url, lines.toArray(new String[0]));
  }

  public void postUrl(String url, byte[] postData) {
    if (url == null || destroyed) return;
    this.url = url;
    WebViewHost.nativePostUrl(id, url, postData);
  }

  public void loadData(String data, String mimeType, String encoding) {
    String mime = mimeType == null || mimeType.isEmpty() ? "text/html" : mimeType;
    boolean base64 = "base64".equalsIgnoreCase(encoding);
    loadUrl("data:" + mime + (base64 ? ";base64" : "") + "," + data);
  }

  public void loadDataWithBaseURL(String baseUrl, String data, String mimeType, String encoding, String historyUrl) {
    if (destroyed) return;
    String html = data == null ? "" : data;
    if ("base64".equalsIgnoreCase(encoding)) {
      html = new String(java.util.Base64.getDecoder().decode(html), java.nio.charset.StandardCharsets.UTF_8);
    }
    url = baseUrl == null ? "about:blank" : baseUrl;
    WebViewHost.nativeLoadHtml(id, html, baseUrl == null ? "" : baseUrl);
  }

  public void evaluateJavaScript(String script, ValueCallback<String> resultCallback) {
    if (destroyed) return;
    long cb = 0;
    if (resultCallback != null) {
      synchronized (evaluations) {
        cb = nextEvaluation++;
        evaluations.put(cb, resultCallback);
      }
    }
    WebViewHost.nativeEvaluate(id, script, cb);
  }

  public void addJavascriptInterface(Object object, String name) {
    if (object == null || name == null || destroyed) return;
    List<String> methods = new ArrayList<>();
    for (Method m : object.getClass().getMethods()) {
      if (m.isAnnotationPresent(JavascriptInterface.class) && !methods.contains(m.getName())) methods.add(m.getName());
    }
    synchronized (interfaces) {
      interfaces.put(name, object);
    }
    Launcher.log("WebView : interface « " + name + " », " + methods.size() + " méthodes");
    WebViewHost.nativeAddInterface(id, name, methods.toArray(new String[0]));
  }

  public void removeJavascriptInterface(String name) {
    synchronized (interfaces) {
      interfaces.remove(name);
    }
    if (!destroyed) WebViewHost.nativeRemoveInterface(id, name);
  }

  /** What androidx.webkit adds to this view. */
  synchronized SupportLibrary.Page supportLibrary() {
    if (supportLibrary == null) supportLibrary = new SupportLibrary.Page(this);
    return supportLibrary;
  }

  void addStartScript(long script, String code) {
    if (!destroyed) WebViewHost.nativeAddStartScript(id, script, code);
  }

  void removeStartScript(long script) {
    if (!destroyed) WebViewHost.nativeRemoveStartScript(id, script);
  }

  void postMessage(long document, String json) {
    if (!destroyed) WebViewHost.nativePostMessage(id, document, json);
  }

  public void setWebViewClient(WebViewClient client) {
    this.client = client;
  }

  public WebViewClient getWebViewClient() {
    return client;
  }

  public void setWebChromeClient(WebChromeClient client) {
    chrome = client;
  }

  public WebChromeClient getWebChromeClient() {
    return chrome;
  }

  public void setDownloadListener(DownloadListener listener) {
    downloads = listener;
  }

  /**
   * "Once the current state of the page is ready to be drawn": with the first image made after its
   * scripts ran, or a little later when that image is the one already shown.
   */
  public void insertVisualStateCallback(long requestId, WebView.VisualStateCallback callback) {
    evaluateJavaScript("0", ignored -> {
      Runnable complete = () -> callback.onComplete(requestId);
      awaitingFrame.add(complete);
      handler.postDelayed(() -> {
        if (awaitingFrame.remove(complete)) complete.run();
      }, 400);
    });
  }

  public String getUrl() {
    return url;
  }

  public String getOriginalUrl() {
    return originalUrl;
  }

  public String getTitle() {
    return title;
  }

  public int getProgress() {
    return progress;
  }

  public boolean canGoBack() {
    return canGoBack;
  }

  public boolean canGoForward() {
    return canGoForward;
  }

  public boolean canGoBackOrForward(int steps) {
    return steps == 0 || (steps < 0 ? canGoBack : canGoForward);
  }

  public void goBack() {
    if (!destroyed) WebViewHost.nativeCommand(id, 2);
  }

  public void goForward() {
    if (!destroyed) WebViewHost.nativeCommand(id, 3);
  }

  public void goBackOrForward(int steps) {
    for (int i = 0; i < Math.abs(steps); i++) {
      if (steps < 0) goBack(); else goForward();
    }
  }

  public void reload() {
    if (!destroyed) WebViewHost.nativeCommand(id, 0);
  }

  public void stopLoading() {
    if (!destroyed) WebViewHost.nativeCommand(id, 1);
  }

  public void destroy() {
    if (destroyed) return;
    destroyed = true;
    geolocation.destroy();
    WebViewHost.unregister(id);
    WebViewHost.nativeDestroy(id);
    List<ValueCallback<String>> unfinished;
    synchronized (prints) {
      unfinished = new ArrayList<>(prints.values());
      prints.clear();
    }
    for (ValueCallback<String> done : unfinished) done.onReceiveValue("");
  }

  public PrintDocumentAdapter createPrintDocumentAdapter(String documentName) {
    return new PrintedPage(this, documentName);
  }

  /** The page as a PDF, in base64 and on the thread of this view; "" when there is none. */
  void print(float[] inches, String pages, ValueCallback<String> done) {
    long request;
    synchronized (prints) {
      request = nextPrint++;
      if (!destroyed) prints.put(request, done);
    }
    if (destroyed) done.onReceiveValue("");
    else WebViewHost.nativePrintPdf(id, request, inches, pages);
  }

  public void setHttpAuthUsernamePassword(String host, String realm, String username, String password) {
    HostFactoryProvider.database.setHttpAuthUsernamePassword(host, realm, username, password);
  }

  public String[] getHttpAuthUsernamePassword(String host, String realm) {
    return HostFactoryProvider.database.getHttpAuthUsernamePassword(host, realm);
  }

  public void clearHistory() {}

  public void clearCache(boolean includeDiskFiles) {}

  public void clearFormData() {}

  public void clearSslPreferences() {}

  /** "Such as animations and geolocation": the page's drawing goes on here. */
  public void onPause() {
    geolocation.pause(true);
  }

  public void onResume() {
    geolocation.pause(false);
  }

  public boolean isPaused() {
    return false;
  }

  public void pauseTimers() {}

  public void resumeTimers() {}

  public void freeMemory() {}

  public void setNetworkAvailable(boolean networkUp) {}

  public float getScale() {
    return (Float) Reflect.get(Reflect.call(Reflect.call(webView.getContext(), "getResources"), "getDisplayMetrics"), "density");
  }

  public void setInitialScale(int scaleInPercent) {}

  public boolean isPrivateBrowsingEnabled() {
    return false;
  }

  public WebViewProvider.ViewDelegate getViewDelegate() {
    return this;
  }

  public WebViewProvider.ScrollDelegate getScrollDelegate() {
    return this;
  }

  // --- Events of WebView2 (the WebView's thread) ---

  void onEvent(int kind, long arg, String a, String b, String c) {
    if (destroyed) {
      if (kind == WebViewHost.SHOULD_OVERRIDE) WebViewHost.nativeDecideNavigation(arg, false);
      return;
    }
    switch (kind) {
      case WebViewHost.PAGE_STARTED:
        url = a;
        if (client != null) client.onPageStarted(webView, a, null);
        break;
      case WebViewHost.PAGE_FINISHED:
        url = a;
        if (client != null) client.onPageFinished(webView, a);
        break;
      case WebViewHost.ERROR:
        if (client != null) client.onReceivedError(webView, new Request(a, false, false), new Error((int) arg));
        break;
      case WebViewHost.TITLE:
        title = a;
        if (chrome != null) chrome.onReceivedTitle(webView, a);
        break;
      case WebViewHost.URL_CHANGED:
        url = a;
        canGoBack = (arg & 1) != 0;
        canGoForward = (arg & 2) != 0;
        if (client != null) client.doUpdateVisitedHistory(webView, a, false);
        break;
      case WebViewHost.SHOULD_OVERRIDE: {
        boolean cancel = false;
        try {
          if (client != null) {
            cancel = client.shouldOverrideUrlLoading(webView, new Request(a, b.startsWith("redirect"), b.endsWith("gesture")));
          }
        } finally {
          WebViewHost.nativeDecideNavigation(arg, cancel);
        }
        break;
      }
      case WebViewHost.EVAL_RESULT: {
        ValueCallback<String> cb;
        synchronized (evaluations) {
          cb = evaluations.remove(arg);
        }
        if (cb != null) cb.onReceiveValue(a);
        break;
      }
      case WebViewHost.PDF: {
        ValueCallback<String> done;
        synchronized (prints) {
          done = prints.remove(arg);
        }
        if (done != null) done.onReceiveValue(a);
        break;
      }
      case WebViewHost.FRAME:
        frameReady = true;
        webView.invalidate();
        List<Runnable> waiting = new ArrayList<>(awaitingFrame);
        awaitingFrame.clear();
        for (Runnable r : waiting) r.run();
        break;
      case WebViewHost.DOWNLOAD:
        if (downloads != null) downloads.onDownloadStart(a, settings.getUserAgentString(), b, c, arg);
        break;
      case WebViewHost.WEB_MESSAGE:
        if (geolocation.onMessage(arg, a, c)) break;
        if (supportLibrary != null) supportLibrary.onMessage(arg, a, b.equals("main"), c);
        break;
      case WebViewHost.DOCUMENT_GONE:
        geolocation.gone(arg);
        break;
      case WebViewHost.PROGRESS:
        progress = (int) arg;
        if (chrome != null) chrome.onProgressChanged(webView, progress);
        break;
      default:
        break;
    }
  }

  /**
   * A call of the page to an interface (the WebView2 thread waits): {JSON value or "" for void,
   * null} or {null, JSON-quoted message of the exception}.
   */
  String[] callInterface(String name, String methodName, String argsJson) {
    Object target;
    synchronized (interfaces) {
      target = interfaces.get(name);
    }
    try {
      if (target == null) throw new IllegalStateException("interface absente : " + name);
      org.json.JSONArray args = new org.json.JSONArray(argsJson);
      for (Method m : target.getClass().getMethods()) {
        if (!m.getName().equals(methodName) || m.getParameterTypes().length != args.length()
            || !m.isAnnotationPresent(JavascriptInterface.class)) {
          continue;
        }
        Class<?>[] types = m.getParameterTypes();
        Object[] values = new Object[types.length];
        for (int i = 0; i < types.length; i++) values[i] = convert(args.isNull(i) ? null : args.get(i), types[i]);
        m.setAccessible(true);
        Object result = m.invoke(target, values);
        if (m.getReturnType() == void.class) return new String[] {"", null};
        if (result == null) return new String[] {"null", null};
        if (result instanceof Number || result instanceof Boolean) return new String[] {String.valueOf(result), null};
        if (result instanceof String || result instanceof Character) {
          return new String[] {org.json.JSONObject.quote(String.valueOf(result)), null};
        }
        return new String[] {"null", null};
      }
      throw new NoSuchMethodException(name + "." + methodName + " (" + args.length() + " arguments)");
    } catch (java.lang.reflect.InvocationTargetException e) {
      Launcher.log("WebView : exception de " + name + "." + methodName + " : " + e.getCause());
      return new String[] {null, org.json.JSONObject.quote("Java exception was raised during method invocation")};
    } catch (Exception e) {
      Launcher.log("WebView : appel de " + name + "." + methodName + " refusé : " + e);
      return new String[] {null, org.json.JSONObject.quote(String.valueOf(e.getMessage()))};
    }
  }

  private static Object convert(Object v, Class<?> type) {
    if (type == String.class) return v == null ? null : String.valueOf(v);
    if (type == boolean.class || type == Boolean.class) return v instanceof Boolean ? v : Boolean.FALSE;
    Number n = v instanceof Number ? (Number) v : Integer.valueOf(0);
    if (type == int.class || type == Integer.class) return n.intValue();
    if (type == long.class || type == Long.class) return n.longValue();
    if (type == double.class || type == Double.class) return n.doubleValue();
    if (type == float.class || type == Float.class) return n.floatValue();
    if (type == short.class || type == Short.class) return n.shortValue();
    if (type == byte.class || type == Byte.class) return n.byteValue();
    if (type == char.class || type == Character.class) return (char) n.intValue();
    return v;
  }

  // --- ViewDelegate ---

  public void onDraw(Canvas canvas) {
    if (frameReady) {
      frameReady = false;
      int[] size = new int[2];
      int[] pixels = WebViewHost.nativeCopyFrame(id, size);
      if (pixels != null && size[0] > 0 && size[1] > 0) {
        if (bitmap == null || bitmap.getWidth() != size[0] || bitmap.getHeight() != size[1]) {
          bitmap = Bitmap.createBitmap(size[0], size[1], Bitmap.Config.ARGB_8888);
        }
        bitmap.setPixels(pixels, 0, size[0], 0, 0, size[0], size[1]);
      }
    }
    if (bitmap == null) {
      canvas.drawColor(background);
      return;
    }
    canvas.drawBitmap(bitmap, null, new Rect(0, 0, bitmap.getWidth(), bitmap.getHeight()), null);
  }

  public void setBackgroundColor(int color) {
    background = color;
  }

  public void onSizeChanged(int w, int h, int ow, int oh) {
    if (!destroyed && w > 0 && h > 0) WebViewHost.nativeResize(id, w, h);
  }

  public void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
    access.setMeasuredDimension(measure(widthMeasureSpec), measure(heightMeasureSpec));
  }

  // MeasureSpec: EXACTLY and AT_MOST take their size; UNSPECIFIED (the content's size, not
  // known here) takes nothing.
  private static int measure(int spec) {
    int mode = spec & 0xC0000000;
    return mode == 0 ? 0 : spec & 0x3FFFFFFF;
  }

  public boolean setFrame(int left, int top, int right, int bottom) {
    return access.super_setFrame(left, top, right, bottom);
  }

  public void setLayoutParams(ViewGroup.LayoutParams params) {
    access.super_setLayoutParams(params);
  }

  public boolean onTouchEvent(MotionEvent ev) {
    int action = ev.getActionMasked();
    if (action == 0) webView.requestFocus();  // ACTION_DOWN
    if (ev.getToolType(0) == 3) {  // TOOL_TYPE_MOUSE: its buttons come as ACTION_BUTTON_PRESS and RELEASE
      if (action == 2) mouse(ev, MOUSE_MOVE);
      return true;
    }
    if (action == 4 || action > 6 || destroyed) return true;  // ACTION_OUTSIDE, those of a mouse
    // The fingers left on the page: none for ACTION_UP and ACTION_CANCEL, the others for ACTION_POINTER_UP.
    int lifted = action == 6 ? ev.getActionIndex() : -1;
    int count = action == 1 || action == 3 ? 0 : ev.getPointerCount() - (lifted < 0 ? 0 : 1);
    int[] ids = new int[count];
    float[] points = new float[count * 2];
    for (int i = 0, n = 0; n < count; i++) {
      if (i == lifted) continue;
      ids[n] = ev.getPointerId(i);
      points[n * 2] = ev.getX(i);
      points[n * 2 + 1] = ev.getY(i);
      n++;
    }
    WebViewHost.nativeTouch(id, action == 5 ? 0 : action == 6 ? 2 : action, ids, points);
    return true;
  }

  private static final int MOUSE_MOVE = 0;
  private static final int MOUSE_PRESS = 1;
  private static final int MOUSE_RELEASE = 2;
  private static final int MOUSE_WHEEL = 3;

  private void mouse(MotionEvent ev, int action) {
    if (destroyed) return;
    boolean wheel = action == MOUSE_WHEEL;
    WebViewHost.nativeMouse(id, action, ev.getX(), ev.getY(), ev.getButtonState(), ev.getActionButton(), ev.getMetaState(),
        wheel ? ev.getAxisValue(10) : 0, wheel ? ev.getAxisValue(9) : 0);  // AXIS_HSCROLL, AXIS_VSCROLL
  }

  public boolean onHoverEvent(MotionEvent event) {
    if (event.getToolType(0) == 3 && !destroyed) {
      if (event.getActionMasked() == 10) {  // ACTION_HOVER_EXIT
        WebViewHost.nativeMouse(id, MOUSE_MOVE, -1, -1, 0, 0, 0, 0, 0);
      } else {
        mouse(event, MOUSE_MOVE);
      }
    }
    return access.super_onHoverEvent(event);
  }

  public boolean onGenericMotionEvent(MotionEvent event) {
    if (event.getToolType(0) == 3 && !destroyed) {
      switch (event.getActionMasked()) {
        case 8:  // ACTION_SCROLL
          mouse(event, MOUSE_WHEEL);
          return true;
        case 11:  // ACTION_BUTTON_PRESS
          mouse(event, MOUSE_PRESS);
          return true;
        case 12:  // ACTION_BUTTON_RELEASE
          mouse(event, MOUSE_RELEASE);
          return true;
        default:
          break;
      }
    }
    return access.super_onGenericMotionEvent(event);
  }

  public boolean onTrackballEvent(MotionEvent ev) {
    return false;
  }

  /** Keys and text to the focused element of the page; the others (back) to the view. */
  public boolean dispatchKeyEvent(KeyEvent event) {
    if (destroyed) return access.super_dispatchKeyEvent(event);
    int action = event.getAction();
    if (action == 2 && event.getKeyCode() == 0) {  // ACTION_MULTIPLE, KEYCODE_UNKNOWN: text
      String text = event.getCharacters();
      if (text != null && !text.isEmpty()) WebViewHost.nativeInsertText(id, text);
      return true;
    }
    String key = domKey(event.getKeyCode());
    if (key != null) {
      if (action == 0) WebViewHost.nativePressKey(id, key);
      return true;
    }
    int ch = event.getUnicodeChar();
    if (ch > 0 && event.getKeyCode() != 4) {  // not KEYCODE_BACK
      if (action == 0) WebViewHost.nativeInsertText(id, String.valueOf((char) ch));
      return true;
    }
    return access.super_dispatchKeyEvent(event);
  }

  private static String domKey(int keyCode) {
    switch (keyCode) {
      case 67: return "Backspace";  // KEYCODE_DEL
      case 112: return "Delete";  // KEYCODE_FORWARD_DEL
      case 66: return "Enter";
      case 61: return "Tab";
      case 111: return "Escape";
      case 21: return "ArrowLeft";
      case 22: return "ArrowRight";
      case 19: return "ArrowUp";
      case 20: return "ArrowDown";
      default: return null;
    }
  }

  public boolean onKeyDown(int keyCode, KeyEvent event) {
    return false;
  }

  public boolean onKeyUp(int keyCode, KeyEvent event) {
    return false;
  }

  public boolean onKeyMultiple(int keyCode, int repeatCount, KeyEvent event) {
    return false;
  }

  public boolean requestFocus(int direction, Rect previouslyFocusedRect) {
    return access.super_requestFocus(direction, previouslyFocusedRect);
  }

  public WindowInsets onApplyWindowInsets(WindowInsets insets) {
    return access.super_onApplyWindowInsets(insets);
  }

  public boolean performLongClick() {
    return access.super_performLongClick();
  }

  public Handler getHandler(Handler originalHandler) {
    return originalHandler;
  }

  public android.view.View findFocus(android.view.View originalFocusedView) {
    return originalFocusedView;
  }

  public boolean shouldDelayChildPressedState() {
    return true;
  }

  public boolean onCheckIsTextEditor() {
    return false;
  }

  /**
   * What an input method writes goes to the focused element of the page, if it takes text. The page keeps its text and
   * its caret to itself.
   */
  public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
    if (destroyed) return null;
    outAttrs.inputType = TYPE_WEB_EDIT_TEXT;
    outAttrs.initialSelStart = outAttrs.initialSelEnd = -1;
    return new BaseInputConnection(webView, false) {
      private String composed = "";

      @Override
      public boolean commitText(CharSequence text, int newCursorPosition) {
        composed = "";  // in its place
        if (!destroyed) WebViewHost.nativeInsertText(id, text.toString());
        return true;
      }

      @Override
      public boolean setComposingText(CharSequence text, int newCursorPosition) {
        composed = text.toString();
        if (!destroyed) WebViewHost.nativeComposeText(id, composed, newCursorPosition > 0 ? composed.length() : 0);
        return true;
      }

      @Override
      public boolean finishComposingText() {
        if (!composed.isEmpty()) commitText(composed, 1);
        return true;
      }
    };
  }

  public void onAttachedToWindow() {}

  public void onDetachedFromWindow() {}

  public void onVisibilityChanged(android.view.View changedView, int visibility) {}

  public void onWindowFocusChanged(boolean hasWindowFocus) {}

  public void onFocusChanged(boolean focused, int direction, Rect previouslyFocusedRect) {}

  public void onWindowVisibilityChanged(int visibility) {}

  public void onScrollChanged(int l, int t, int oldl, int oldt) {}

  public void onOverScrolled(int scrollX, int scrollY, boolean clampedX, boolean clampedY) {}

  public void setOverScrollMode(int mode) {}

  /** The trackball's moves stay those of the page: WebView2 has no trackball to map. */
  public void setMapTrackballToArrowKeys(boolean setMap) {}

  /** WebView2 draws the page's scroll bars itself, inside its own surface. */
  public void onDrawVerticalScrollBar(Canvas canvas, android.graphics.drawable.Drawable scrollBar, int l, int t, int r, int b) {}

  public void setScrollBarStyle(int style) {}

  public void setLayerType(int layerType, android.graphics.Paint paint) {}

  public void preDispatchDraw(Canvas canvas) {}

  public void onStartTemporaryDetach() {}

  public void onFinishTemporaryDetach() {}

  public boolean requestChildRectangleOnScreen(android.view.View child, Rect rect, boolean immediate) {
    return false;
  }

  // --- ScrollDelegate: the page scrolls inside WebView2 ---

  public void computeScroll() {}

  public int computeHorizontalScrollRange() {
    return webView.getWidth();
  }

  public int computeHorizontalScrollOffset() {
    return 0;
  }

  public int computeVerticalScrollRange() {
    return webView.getHeight();
  }

  public int computeVerticalScrollOffset() {
    return 0;
  }

  public int computeVerticalScrollExtent() {
    return webView.getHeight();
  }

  // --- WebResourceRequest and WebResourceError of the main frame ---

  private static final class Request implements WebResourceRequest {
    private final String url;
    private final boolean redirect, gesture;

    Request(String url, boolean redirect, boolean gesture) {
      this.url = url;
      this.redirect = redirect;
      this.gesture = gesture;
    }

    public android.net.Uri getUrl() {
      return android.net.Uri.parse(url);
    }

    public boolean isForMainFrame() {
      return true;
    }

    public boolean isRedirect() {
      return redirect;
    }

    public boolean hasGesture() {
      return gesture;
    }

    public String getMethod() {
      return "GET";
    }

    public Map<String, String> getRequestHeaders() {
      return new HashMap<>();
    }
  }

  /** A navigation error of WebView2 (COREWEBVIEW2_WEB_ERROR_STATUS) as Chromium's net error. */
  private static final class Error extends WebResourceError {
    private final int status;

    Error(int status) {
      this.status = status;
    }

    public int getErrorCode() {
      switch (status) {
        case 13: return ERROR_HOST_LOOKUP;
        case 6: case 9: case 10: case 11: case 12: return ERROR_CONNECT;
        case 7: return ERROR_TIMEOUT;
        case 1: case 2: case 3: case 4: case 5: return ERROR_FAILED_SSL_HANDSHAKE;
        case 15: return ERROR_REDIRECT_LOOP;
        case 17: return ERROR_AUTHENTICATION;
        case 18: return ERROR_PROXY_AUTHENTICATION;
        case 8: return ERROR_IO;
        default: return ERROR_UNKNOWN;
      }
    }

    public CharSequence getDescription() {
      switch (status) {
        case 13: return "net::ERR_NAME_NOT_RESOLVED";
        case 12: case 6: return "net::ERR_CONNECTION_REFUSED";
        case 9: return "net::ERR_CONNECTION_ABORTED";
        case 10: return "net::ERR_CONNECTION_RESET";
        case 11: return "net::ERR_INTERNET_DISCONNECTED";
        case 7: return "net::ERR_TIMED_OUT";
        case 1: case 2: case 3: case 4: case 5: return "net::ERR_CERT_INVALID";
        case 15: return "net::ERR_TOO_MANY_REDIRECTS";
        default: return "net::ERR_FAILED";
      }
    }
  }
}
