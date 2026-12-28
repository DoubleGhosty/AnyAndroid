package aa.host;

import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.webkit.ValueCallback;
import android.webkit.WebView;
import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.concurrent.Callable;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * androidx.webkit over the host's WebView (e2e process-webview-support), in the process of webkit-demo, which carries the
 * library's interfaces: the probe reaches the provider as WebViewCompat does, by the class loader of the WebView and
 * proxies of those interfaces. The probe serves its pages, one of 127.0.0.1 with a frame of localhost: the object of a message
 * listener is only in the pages its rules allow, the application is told the page's text, origin and frame, and its answer
 * reaches that page alone; an answer to a page that has gone reaches nothing. A script put at the start of the documents
 * runs before the page's own, until it is removed. One line per check.
 */
public final class WebSupportProbe {
  private WebSupportProbe() {}

  private static final String BOUNDARY = "org.chromium.support_lib_boundary.";
  private static final Handler main = new Handler(Looper.getMainLooper());
  private static final LinkedBlockingQueue<Object[]> messages = new LinkedBlockingQueue<>();
  private static ClassLoader loader;
  private static WebView view;

  private static <T> T onMain(Callable<T> call) throws Exception {
    LinkedBlockingQueue<Object[]> done = new LinkedBlockingQueue<>();
    main.post(() -> {
      try {
        done.add(new Object[] {call.call(), null});
      } catch (Exception e) {
        done.add(new Object[] {null, e});
      }
    });
    Object[] result = done.take();
    if (result[1] != null) throw (Exception) result[1];
    @SuppressWarnings("unchecked")
    T value = (T) result[0];
    return value;
  }

  private static void say(String what, Object value) {
    System.out.println("page : " + what + " : " + value);
  }

  /** BoundaryInterfaceReflectionUtil.castToSuppLibClass, then the call. */
  private static Object ask(Object handler, String type, String method, Object... args) throws Exception {
    Class<?> boundary = Class.forName(BOUNDARY + type, false, loader);
    Object proxy = Proxy.newProxyInstance(loader, new Class<?>[] {boundary}, (InvocationHandler) handler);
    for (Method m : boundary.getMethods()) {
      if (!m.getName().equals(method)) continue;
      try {
        return m.invoke(proxy, args);
      } catch (InvocationTargetException e) {
        if (e.getCause() instanceof Exception) throw (Exception) e.getCause();
        throw e;
      }
    }
    throw new NoSuchMethodException(method);
  }

  private static String script(String code) throws Exception {
    LinkedBlockingQueue<String> told = new LinkedBlockingQueue<>();
    onMain(() -> Reflect.call(view, "evaluateJavascript", code, (ValueCallback<String>) told::add));
    return told.poll(20, TimeUnit.SECONDS);
  }

  private static String until(String code, String wanted) throws Exception {
    String value = null;
    for (int i = 0; i < 100; i++) {
      value = script(code);
      if (wanted.equals(value)) break;
      Thread.sleep(100);
    }
    return value;
  }

  /** The listener of the application, called through its own handler (InvocationHandlerWithDelegateGetter). */
  private static Object listener() throws Exception {
    InvocationHandler target = (proxy, method, args) -> {
      if (method.getName().equals("getSupportedFeatures")) return new String[] {"WEB_MESSAGE_LISTENER"};
      if (Looper.myLooper() != Looper.getMainLooper()) System.out.println("page : message sur un autre fil");
      messages.add(args);
      return null;
    };
    return Class.forName("com.anyandroid.samples.webkit.Handler", true, loader).getConstructor(InvocationHandler.class).newInstance(target);
  }

  private static Object[] message(String what) throws Exception {
    Object[] m = messages.poll(20, TimeUnit.SECONDS);
    if (m == null) {
      say(what, "rien");
      return null;
    }
    say(what, "« " + ask(m[1], "WebMessageBoundaryInterface", "getData") + " » de " + String.valueOf((Uri) m[2]).replace(":" + port, ":PORT") + ", principale " + m[3] + ", vue "
        + (m[0] == view) + ", ports " + ((Object[]) ask(m[1], "WebMessageBoundaryInterface", "getPorts")).length);
    return m;
  }

  private static String refused(Object provider, String name, String... rules) throws Exception {
    try {
      ask(provider, "WebViewProviderBoundaryInterface", "addWebMessageListener", name, rules, listener());
      return "accepté";
    } catch (IllegalArgumentException e) {
      return e.getMessage();
    }
  }

  private static void test(Object app) throws Exception {
    loader = (ClassLoader) Reflect.call(app, "getClassLoader");
    view = onMain(() -> {
      WebView v = WebView.class.getConstructor(Class.forName("android.content.Context")).newInstance(app);
      Reflect.call(Reflect.call(v, "getSettings"), "setJavaScriptEnabled", true);
      return v;
    });
    ClassLoader provider = (ClassLoader) Reflect.callStatic(WebView.class, "getWebViewClassLoader");
    Object factory = Class.forName("org.chromium.support_lib_glue.SupportLibReflectionUtil", false, provider)
        .getDeclaredMethod("createWebViewProviderFactory").invoke(null);
    say("fonctions", Arrays.toString((String[]) ask(factory, "WebViewProviderFactoryBoundaryInterface", "getSupportedFeatures")));
    Object web = ask(factory, "WebViewProviderFactoryBoundaryInterface", "createWebView", view);
    String type = "WebViewProviderBoundaryInterface";
    ServerSocket server = new ServerSocket(0, 50, InetAddress.getByName("127.0.0.1"));
    port = server.getLocalPort();
    Thread pages = new Thread(() -> serve(server), "pages");
    pages.setDaemon(true);
    pages.start();
    String here = "http://127.0.0.1:" + port, other = "http://localhost:" + port;

    ask(web, type, "addWebMessageListener", "canal", new String[] {"https://*.exemple.test", here}, listener());
    ask(web, type, "addWebMessageListener", "cadre", new String[] {other}, listener());
    ask(web, type, "addWebMessageListener", "ailleurs", new String[] {"http://127.0.0.1", "https://127.0.0.1:" + port}, listener());
    say("refus", refused(web, "canal", "*") + " ; " + refused(web, "x", "exemple.test") + " ; " + refused(web, "x", "https://*") + " ; "
        + refused(web, "x", "https://a.*.test") + " ; " + refused(web, "", "*"));
    Object script = ask(web, type, "addDocumentStartJavaScript", "window.debut = (window.debut || 0) + 1;", new String[] {"*"});
    ask(web, type, "addDocumentStartJavaScript", "window.reserve = 1;", new String[] {other});

    load(here + "/a");
    say("au début", until("window.vu", "\"1 object undefined undefined undefined\""));
    script("canal.postMessage('un « texte »\\n2')");
    Object[] first = message("message");
    ask(first[4], "JsReplyProxyBoundaryInterface", "postMessage", "réponse \"1\"");
    say("réponse", until("[window.recu, window.recu2].join('|')", "\"réponse \\\"1\\\"|réponse \\\"1\\\"\""));
    Object peer = new Object();
    script("canal.postMessage('encore')");
    Object[] second = message("second");
    say("même page", ask(first[4], "JsReplyProxyBoundaryInterface", "getOrCreatePeer", (Callable<Object>) () -> peer)
        == ask(second[4], "JsReplyProxyBoundaryInterface", "getOrCreatePeer", (Callable<Object>) Object::new));
    say("autre type", script("try { canal.postMessage(3) } catch (e) { e.name }"));
    // What a page can do without the object: the host's own channel, with another listener's name.
    script("chrome.webview.postMessage({aaListener: 'cadre', data: 'faux'})");
    say("origine refusée", messages.poll(2, TimeUnit.SECONDS) == null);

    // A frame of the other origin has the other object, and its own answers.
    script("var f = document.createElement('iframe'); f.src = '" + other + "/cadre'; document.body.append(f);");
    Object[] frame = message("cadre");
    ask(frame[4], "JsReplyProxyBoundaryInterface", "postMessage", "au cadre");
    message("réponse du cadre");
    say("page principale", script("[window.recu, typeof cadre].join('|')"));

    ask(script, "ScriptHandlerBoundaryInterface", "remove");
    ask(web, type, "removeWebMessageListener", "cadre");
    load(here + "/b");
    say("page suivante", until("window.vu", "\" object undefined undefined undefined\""));
    ask(first[4], "JsReplyProxyBoundaryInterface", "postMessage", "trop tard");
    ask(frame[4], "JsReplyProxyBoundaryInterface", "postMessage", "trop tard");
    script("canal.postMessage('page b')");
    ask(message("message de b")[4], "JsReplyProxyBoundaryInterface", "postMessage", "à b");
    say("réponses", until("(window.toutes || []).join('|')", "\"à b\""));
    onMain(() -> Reflect.call(view, "destroy"));
  }

  private static int port;

  private static void load(String url) throws Exception {
    onMain(() -> Reflect.call(view, "loadUrl", url));
  }

  private static void serve(ServerSocket server) {
    while (true) {
      try (Socket socket = server.accept()) {
        String request = new BufferedReader(new InputStreamReader(socket.getInputStream(), StandardCharsets.UTF_8)).readLine();
        String page = request != null && request.startsWith("GET /cadre ")
            ? "<script>cadre.onmessage = e => cadre.postMessage('reçu ' + e.data);"
                + "cadre.postMessage([debut, typeof canal, reserve].join(' '));</script>"
            : "<script>window.vu = [window.debut, typeof canal, typeof cadre, typeof ailleurs, typeof reserve].join(' ');"
                + "window.toutes = []; canal.onmessage = e => { window.recu = e.data; toutes.push(e.data); };"
                + "canal.addEventListener('message', e => window.recu2 = e.data);</script><p>page</p>";
        byte[] body = page.getBytes(StandardCharsets.UTF_8);
        OutputStream out = socket.getOutputStream();
        out.write(("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " + body.length
            + "\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.UTF_8));
        out.write(body);
        out.flush();
      } catch (IOException e) {
        // the browser's connection opened ahead, closed without a request
      }
    }
  }

  public static Object run(Object app) {
    if (!aa.host.webkit.WebViewHost.available()) {
      System.out.println("page : [SKIP] pas de WebView2");
      return Boolean.TRUE;
    }
    new Thread(() -> {
      try {
        test(app);
      } catch (Throwable t) {
        t.printStackTrace();
        say("échec", t);
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }
}
