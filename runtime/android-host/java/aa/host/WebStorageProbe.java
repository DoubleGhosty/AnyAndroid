package aa.host;

import android.os.Handler;
import android.os.Looper;
import android.webkit.DownloadListener;
import android.webkit.ValueCallback;
import android.webkit.WebStorage;
import android.webkit.WebView;
import java.util.Map;
import java.util.concurrent.Callable;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * What a page keeps on the device, seen by the application (e2e process-webview-storage): a WebView without a window
 * shows a page of https://exemple.test given by the application, whose scripts fill localStorage and IndexedDB and set
 * a cookie. WebView.postVisualStateCallback answers; WebStorage tells what the origin uses, leaves it when another
 * origin is deleted, and clears it with deleteAllData, but not the cookie. Then the page asks for a download, which
 * the DownloadListener hears of. Last, the provider's other objects (WebViewDatabase, GeolocationPermissions,
 * ServiceWorkerController, TracingController). One line per check.
 */
public final class WebStorageProbe {
  private WebStorageProbe() {}

  private static final Handler main = new Handler(Looper.getMainLooper());
  private static final long SOME = 200000;  // less than the random numbers written, even compressed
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

  private interface Ask<T> {
    void with(ValueCallback<T> callback) throws Exception;
  }

  /** What a callback is given, "rien" after 20 s. */
  private static <T> Object answer(Ask<T> ask) throws Exception {
    LinkedBlockingQueue<Object> told = new LinkedBlockingQueue<>();
    onMain(() -> {
      ask.with(value -> told.add(String.valueOf(value) + (Looper.myLooper() == Looper.getMainLooper() ? "" : " (autre fil)")));
      return null;
    });
    Object value = told.poll(20, TimeUnit.SECONDS);
    return value == null ? "rien" : value;
  }

  private static String script(String code) throws Exception {
    return (String) answer((ValueCallback<String> c) -> Reflect.call(view, "evaluateJavascript", code, c));
  }

  /** Until the script answers `wanted`, 10 s at most. */
  private static String until(String code, String wanted) throws Exception {
    String value = null;
    for (int i = 0; i < 100; i++) {
      value = script(code);
      if (value.equals(wanted)) break;
      Thread.sleep(100);
    }
    return value;
  }

  private static long number(Object answer) {
    return Long.parseLong((String) answer);
  }

  private static void say(String what, Object value) {
    System.out.println("page : " + what + " : " + value);
  }

  private static void run(Object app, String origin) throws Exception {
    LinkedBlockingQueue<String> downloads = new LinkedBlockingQueue<>();
    onMain(() -> {
      view = WebView.class.getConstructor(Class.forName("android.content.Context")).newInstance(app);
      Object settings = Reflect.call(view, "getSettings");
      Reflect.call(settings, "setJavaScriptEnabled", true);
      Reflect.call(settings, "setDomStorageEnabled", true);
      Object agent = Reflect.call(settings, "getUserAgentString");
      DownloadListener listener = (url, userAgent, disposition, mime, length) ->
          downloads.add(url + ", " + mime + ", agent de la page " + userAgent.equals(agent));
      Reflect.call(view, "setDownloadListener", listener);
      Reflect.call(view, "loadDataWithBaseURL", origin + "/page", "<title>t</title><p>Une page", "text/html", "utf-8", null);
      return null;
    });
    say("origine", until("document.readyState == 'complete' ? location.origin : ''", "\"" + origin + "\""));
    script("localStorage.setItem('a', 'b'); document.cookie = 'c=1; max-age=1000';"
        + "var r = indexedDB.open('base', 1);"
        + "r.onupgradeneeded = e => e.target.result.createObjectStore('s');"
        + "r.onsuccess = e => { var d = e.target.result, t = d.transaction('s', 'readwrite');"
        + "  t.objectStore('s').put(Array.from({length: 30000}, Math.random).join(), 'k'); t.oncomplete = () => { d.close(); window.ok = 1; }; };");
    say("rempli", until("window.ok", "1") + ", localStorage " + script("localStorage.length") + ", cookie " + script("document.cookie"));
    say("prête à dessiner", answer((ValueCallback<Long> c) -> Reflect.call(view, "postVisualStateCallback", 7L,
        new WebView.VisualStateCallback() {
          @Override
          public void onComplete(long requestId) {
            c.onReceiveValue(requestId);
          }
        })));
    WebStorage storage = onMain(WebStorage::getInstance);
    Ask<Long> usage = c -> Reflect.call(storage, "getUsageForOrigin", origin, c);
    say("espace pris", number(answer(usage)) >= SOME);
    Ask<Long> quota = c -> Reflect.call(storage, "getQuotaForOrigin", origin, c);
    say("espace permis", number(answer(quota)) > 1000000);
    say("origines", answer((ValueCallback<Map<String, Object>> c) -> Reflect.call(storage, "getOrigins", c)));
    Reflect.call(storage, "deleteOrigin", "https://autre.test");
    Thread.sleep(500);
    say("autre origine effacée", "localStorage " + script("localStorage.length") + ", " + (number(answer(usage)) >= SOME));
    Reflect.call(storage, "deleteAllData");
    String left = until("localStorage.length", "0");
    long used = number(answer(usage));
    // The usage is 0 as well when nothing answers: the quota, of the same answer, tells the two apart.
    boolean freed = used < SOME && number(answer(quota)) > 1000000;
    script("window.bases = -1; indexedDB.databases().then(l => window.bases = l.length);");
    say("tout effacé", "localStorage " + left + ", bases " + until("window.bases", "0") + ", espace rendu " + freed + ", cookie " + script("document.cookie"));
    script("var l = document.createElement('a'); l.href = 'data:application/octet-stream;base64,AAECAw=='; l.download = 'f.bin';"
        + "document.body.append(l); l.click();");
    say("téléchargement", downloads.poll(10, TimeUnit.SECONDS));
    data(app, origin);
    onMain(() -> Reflect.call(view, "destroy"));
  }

  private static Object instance(String name, Object... args) throws Exception {
    return onMain(() -> Reflect.callStatic(Class.forName("android.webkit." + name), "getInstance", args));
  }

  private static void data(Object app, String origin) throws Exception {
    Object database = instance("WebViewDatabase", app);
    Reflect.call(database, "clearFormData");
    onMain(() -> Reflect.call(view, "setHttpAuthUsernamePassword", "hôte", "domaine", "nom", "secret"));
    Object[] kept = (Object[]) Reflect.call(database, "getHttpAuthUsernamePassword", "hôte", "domaine");
    boolean has = (Boolean) Reflect.call(database, "hasHttpAuthUsernamePassword");
    Reflect.call(database, "clearHttpAuthUsernamePassword");
    say("identifiants", java.util.Arrays.toString(kept) + " " + has + ", puis "
        + Reflect.call(database, "getHttpAuthUsernamePassword", "hôte", "domaine") + ", formulaires "
        + Reflect.call(database, "hasFormData"));
    Object geolocation = instance("GeolocationPermissions");
    Reflect.call(geolocation, "allow", origin);
    say("position", answer((ValueCallback<Object> c) -> Reflect.call(geolocation, "getOrigins", c)) + ", "
        + answer((ValueCallback<Boolean> c) -> Reflect.call(geolocation, "getAllowed", "https://autre.test", c)));
    Object workers = Reflect.call(instance("ServiceWorkerController"), "getServiceWorkerWebSettings");
    Object tracing = instance("TracingController");
    say("service workers", Reflect.call(workers, "getCacheMode") + " " + Reflect.call(workers, "getAllowContentAccess") + " "
        + Reflect.call(workers, "getBlockNetworkLoads") + ", trace " + Reflect.call(tracing, "isTracing"));
  }

  public static Object run(Object app) {
    if (!aa.host.webkit.WebViewHost.available()) {
      System.out.println("page : [SKIP] pas de WebView2");
      return Boolean.TRUE;
    }
    Thread thread = new Thread(() -> {
      try {
        run(app, "https://exemple.test");
      } catch (Throwable t) {
        t.printStackTrace();
        say("échec", t);
      }
      ProcessLauncher.endFromProbe();
    }, "sonde");
    thread.start();
    return Boolean.FALSE;
  }
}
