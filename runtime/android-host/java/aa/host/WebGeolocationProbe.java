package aa.host;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.webkit.GeolocationPermissions;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebView;
import java.util.concurrent.Callable;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * navigator.geolocation of a page (e2e process-webview-location), over a simulated source: refused without a
 * WebChromeClient, by its answer, by the settings, in a page that is not secure; unavailable when the application has no
 * permission; then the position as LocationManager gives it to the application, exact or approximate; the answer that is
 * kept; a watch, which ends with the page or with clearWatch; the prompt hidden when its page goes. One line per check.
 */
public final class WebGeolocationProbe {
  private WebGeolocationProbe() {}

  private static final Handler main = new Handler(Looper.getMainLooper());
  private static final String PAGE = "https://exemple.test";
  private static WebView view;
  private static volatile int prompts, hidden;
  private static volatile Boolean allow = false;  // null: no answer
  private static boolean retain;
  private static String asked;

  /** The application's client. */
  private static final class Chrome extends WebChromeClient {
    @Override
    public void onGeolocationPermissionsShowPrompt(String origin, GeolocationPermissions.Callback callback) {
      prompts++;
      asked = origin + (Looper.myLooper() == Looper.getMainLooper() ? "" : " (autre fil)");
      if (allow != null) callback.invoke(origin, allow, retain);
    }

    @Override
    public void onGeolocationPermissionsHidePrompt() {
      hidden++;
    }
  }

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

  private static String script(String code) throws Exception {
    LinkedBlockingQueue<String> told = new LinkedBlockingQueue<>();
    onMain(() -> Reflect.call(view, "evaluateJavascript", code, (ValueCallback<String>) value -> told.add(String.valueOf(value))));
    return told.poll(20, TimeUnit.SECONDS);
  }

  /** The value of `code` once `met` says true, twenty seconds at most. */
  private static String until(String code, String met) throws Exception {
    long end = SystemClock.elapsedRealtime() + 20000;
    while (!"true".equals(script(met)) && SystemClock.elapsedRealtime() < end) Thread.sleep(50);
    return script(code);
  }

  private static void load(String origin) throws Exception {
    onMain(() -> Reflect.call(view, "loadDataWithBaseURL", origin + "/page", "<title>t</title><p>Une page", "text/html", "utf-8", null));
    until("0", "document.readyState==='complete'&&location.origin==='" + origin + "'&&!window.seen&&(window.seen=true)");
  }

  private static void say(String what, Object value) {
    System.out.println("page : " + what + " : " + value);
  }

  // The place of the tests is written as what it must be; an approximate position is random.
  private static final String TELL =
      "function(p){var c=p.coords,far=Math.hypot((c.latitude-48.8584)*111320,(c.longitude-2.2945)*73240);"
          + "window.got=(far<1?'à la tour Eiffel':far<6000?'à moins de six kilomètres':'loin')+' à '+Math.round(c.accuracy)+' m près, altitude '"
          + "+c.altitude+', '+c.altitudeAccuracy+' '+c.heading+' '+c.speed+', heure '+(Math.abs(Date.now()-p.timestamp)<60000)"
          + "+', types '+(p instanceof GeolocationPosition&&c instanceof GeolocationCoordinates);}";
  private static final String FAIL =
      "function(e){window.got='erreur '+e.code+' ('+e.message+') '+(e instanceof GeolocationPositionError&&e.code===e['"
          + "PERMISSION_DENIED']);}";

  private static void ask(String what, String options) throws Exception {
    int before = prompts;
    script("window.got=null;navigator.geolocation.getCurrentPosition(" + TELL + "," + FAIL + "," + options + ")");
    String got = until("window.got", "window.got!==null");
    say(what, got + ", demandes " + (prompts - before));
  }

  private static String state(boolean listening) throws Exception {
    long end = SystemClock.elapsedRealtime() + 20000;
    String state;
    while ((state = ProcessLauncher.locationFromProbe()).equals("aucun client") == listening && SystemClock.elapsedRealtime() < end) {
      Thread.sleep(50);
    }
    return state.equals("aucun client") ? state : "un client";
  }

  private static void check(Context app) throws Exception {
    String pkg = (String) Reflect.call(app, "getPackageName");
    onMain(() -> {
      view = WebView.class.getConstructor(Context.class).newInstance(app);
      Reflect.call(Reflect.call(view, "getSettings"), "setJavaScriptEnabled", true);
      return null;
    });
    load(PAGE);
    ask("sans WebChromeClient", "{}");
    onMain(() -> Reflect.call(view, "setWebChromeClient", new Chrome()));
    ask("refusée par l'application", "{}");
    say("origine demandée", asked);
    allow = true;
    ask("application sans permission", "{}");
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.COARSE, true);
    ask("approchée", "{enableHighAccuracy:true}");
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, true);
    ask("précise", "{enableHighAccuracy:true}");
    ask("délai de 0 ms", "{timeout:0}");
    retain = true;
    ask("réponse gardée", "{}");
    ask("ensuite", "{}");
    say("après", state(false));
    script("window.n=0;window.w=navigator.geolocation.watchPosition(function(){window.n++;})");
    say("suivie", until("window.n>=2", "window.n>=2") + ", " + state(true));
    script("navigator.geolocation.clearWatch(window.w)");
    say("suivi arrêté", state(false));
    script("window.n=0;window.w=navigator.geolocation.watchPosition(function(){window.n++;})");
    say("suivie encore", until("window.n>=1", "window.n>=1") + ", " + state(true));
    onMain(() -> Reflect.call(view, "onPause"));
    say("vue en pause", state(false));
    onMain(() -> Reflect.call(view, "onResume"));
    say("vue reprise", state(true));
    load("https://autre.test");
    say("page remplacée", state(false));
    allow = null;
    int before = prompts;
    script("navigator.geolocation.getCurrentPosition(function(){})");
    for (int i = 0; i < 400 && prompts == before; i++) Thread.sleep(50);
    say("autre origine", "demandes " + (prompts - before) + ", cachées " + hidden);
    load(PAGE);
    for (int i = 0; i < 400 && hidden == 0; i++) Thread.sleep(50);
    say("partie sans réponse", "cachées " + hidden);
    Reflect.call(onMain(() -> Reflect.call(view, "getSettings")), "setGeolocationEnabled", false);
    ask("éteinte dans les réglages", "{}");
    Reflect.call(onMain(() -> Reflect.call(view, "getSettings")), "setGeolocationEnabled", true);
    load("http://exemple.test");
    ask("page non sûre", "{}");
    onMain(() -> Reflect.call(view, "destroy"));
  }

  public static Object run(Object app) {
    if (!aa.host.webkit.WebViewHost.available()) {
      System.out.println("page : [SKIP] pas de WebView2");
      return Boolean.TRUE;
    }
    LocationClient.start(() -> {
      try {
        check((Context) app);
      } catch (Exception e) {
        throw new IllegalStateException(e);
      }
    });
    return Boolean.FALSE;
  }
}
