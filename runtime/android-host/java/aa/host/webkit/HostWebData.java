package aa.host.webkit;

import android.webkit.GeolocationPermissions;
import android.webkit.ServiceWorkerClient;
import android.webkit.ServiceWorkerController;
import android.webkit.ServiceWorkerWebSettings;
import android.webkit.TracingConfig;
import android.webkit.TracingController;
import android.webkit.ValueCallback;
import android.webkit.WebIconDatabase;
import android.webkit.WebViewDatabase;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.Executor;

/**
 * The other objects a WebViewFactoryProvider gives (WebViewDatabase, GeolocationPermissions, ServiceWorkerController,
 * TracingController, WebIconDatabase): what the application writes there, it reads back. They last as long as the
 * process, where Chromium keeps the first two on the disk. WebGeolocation reads the answers for the position; WebView2 is
 * told of nothing here: ServiceWorkerClient hears of no request.
 */
final class HostWebData {
  private HostWebData() {}

  /** User names and passwords of HTTP authentication. Forms are the autofill service's since Android 8. */
  static final class Database extends WebViewDatabase {
    private final Map<String, String[]> credentials = new HashMap<>();

    private static String key(String host, String realm) {
      return host + "\n" + realm;
    }

    public synchronized void setHttpAuthUsernamePassword(String host, String realm, String username, String password) {
      if (host != null && realm != null) credentials.put(key(host, realm), new String[] {username, password});
    }

    public synchronized String[] getHttpAuthUsernamePassword(String host, String realm) {
      String[] found = credentials.get(key(host, realm));
      return found == null ? null : found.clone();
    }

    public synchronized boolean hasHttpAuthUsernamePassword() {
      return !credentials.isEmpty();
    }

    public synchronized void clearHttpAuthUsernamePassword() {
      credentials.clear();
    }

    public boolean hasUsernamePassword() {
      return false;
    }

    public void clearUsernamePassword() {}

    public boolean hasFormData() {
      return false;
    }

    public void clearFormData() {}
  }

  static final class Geolocation extends GeolocationPermissions {
    private final Map<String, Boolean> kept = new HashMap<>();

    /** AwGeolocationPermissions keeps an origin as GURL writes it: "https://example.com/". */
    static String key(String origin) {
      return OriginRule.Origin.of(origin) + "/";
    }

    /** The answer kept for an origin, null without one. */
    synchronized Boolean answer(String origin) {
      return kept.get(key(origin));
    }

    synchronized void keep(String origin, boolean allow) {
      if (origin != null) kept.put(key(origin), allow);
    }

    public void allow(String origin) {
      keep(origin, true);
    }

    public synchronized void clear(String origin) {
      kept.remove(key(origin));
    }

    public synchronized void clearAll() {
      kept.clear();
    }

    public synchronized void getAllowed(String origin, ValueCallback<Boolean> callback) {
      boolean answer = Boolean.TRUE.equals(answer(origin));
      WebViewHost.onMain(() -> callback.onReceiveValue(answer));
    }

    public synchronized void getOrigins(ValueCallback<Set<String>> callback) {
      Set<String> answer = new HashSet<>(kept.keySet());
      WebViewHost.onMain(() -> callback.onReceiveValue(answer));
    }
  }

  static final class ServiceWorkers extends ServiceWorkerController {
    private final Settings settings = new Settings();

    public ServiceWorkerWebSettings getServiceWorkerWebSettings() {
      return settings;
    }

    public void setServiceWorkerClient(ServiceWorkerClient client) {}
  }

  /** The values of AwServiceWorkerSettings at first. */
  private static final class Settings extends ServiceWorkerWebSettings {
    private int cacheMode = -1;  // WebSettings.LOAD_DEFAULT
    private boolean content = true, file, blocked;

    public synchronized void setCacheMode(int mode) {
      cacheMode = mode;
    }

    public synchronized int getCacheMode() {
      return cacheMode;
    }

    public synchronized void setAllowContentAccess(boolean allow) {
      content = allow;
    }

    public synchronized boolean getAllowContentAccess() {
      return content;
    }

    public synchronized void setAllowFileAccess(boolean allow) {
      file = allow;
    }

    public synchronized boolean getAllowFileAccess() {
      return file;
    }

    public synchronized void setBlockNetworkLoads(boolean flag) {
      blocked = flag;
    }

    public synchronized boolean getBlockNetworkLoads() {
      return blocked;
    }
  }

  /** A trace holds no event: WebView2's are not collected. */
  static final class Tracing extends TracingController {
    private boolean tracing;

    public synchronized void start(TracingConfig config) {
      if (config == null) throw new IllegalArgumentException("tracingConfig must be non null");
      if (tracing) throw new IllegalStateException("cannot start tracing: tracing is already enabled");
      tracing = true;
    }

    public synchronized boolean isTracing() {
      return tracing;
    }

    public synchronized boolean stop(OutputStream out, Executor executor) {
      if (!tracing) return false;
      tracing = false;
      if (out == null) return true;
      executor.execute(() -> {
        try (OutputStream closed = out) {
          closed.write("{\"traceEvents\":[]}".getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
          // the application's stream
        }
      });
      return true;
    }
  }

  /** Nothing since Android 4.3 (WebIconDatabase's own documentation, Chromium's WebIconDatabaseAdapter). */
  static final class Icons extends WebIconDatabase {
    public void open(String path) {}

    public void close() {}

    public void removeAllIcons() {}

    public void requestIconForPageUrl(String url, IconListener listener) {}

    public void bulkRequestIconForPageUrl(android.content.ContentResolver resolver, String where, IconListener listener) {}

    public void retainIconForPageUrl(String url) {}

    public void releaseIconForPageUrl(String url) {}
  }
}
