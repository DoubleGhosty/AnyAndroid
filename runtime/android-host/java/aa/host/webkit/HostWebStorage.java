package aa.host.webkit;

import android.webkit.ValueCallback;
import android.webkit.WebStorage;
import java.util.HashMap;
import java.util.Map;

/**
 * WebStorage over the storage of WebView2 (one per process, as in Android): IndexedDB, localStorage
 * and Web SQL, without the cookies. The answers come on the main thread, as Chromium's.
 *
 * <p>WebView2 does not list the origins that store something: getOrigins answers none.
 */
final class HostWebStorage extends WebStorage {
  @SuppressWarnings("rawtypes")
  public void getOrigins(ValueCallback<Map> callback) {
    WebViewHost.onMain(() -> callback.onReceiveValue(new HashMap<>()));
  }

  public void getUsageForOrigin(String origin, ValueCallback<Long> callback) {
    ask(origin, "usage", callback);
  }

  public void getQuotaForOrigin(String origin, ValueCallback<Long> callback) {
    ask(origin, "quota", callback);
  }

  private void ask(String origin, String field, ValueCallback<Long> callback) {
    Thread thread = new Thread(() -> {
      String json = origin == null ? null : WebViewHost.nativeStorageUsage(origin);
      long value = 0;
      try {
        if (json != null) value = new org.json.JSONObject(json).optLong(field);
      } catch (org.json.JSONException e) {
        // nothing known of this origin
      }
      long answer = value;
      WebViewHost.onMain(() -> callback.onReceiveValue(answer));
    }, "WebStorage");
    thread.setDaemon(true);
    thread.start();
  }

  /** Nothing in Chromium either: the browser shares the space out itself. */
  public void setQuotaForOrigin(String origin, long quota) {}

  public void deleteOrigin(String origin) {
    if (origin != null) WebViewHost.nativeClearStorage(origin);
  }

  public void deleteAllData() {
    WebViewHost.nativeClearStorage(null);
  }
}
