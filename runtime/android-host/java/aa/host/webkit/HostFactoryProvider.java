package aa.host.webkit;

import android.webkit.CookieManager;
import android.webkit.GeolocationPermissions;
import android.webkit.ServiceWorkerController;
import android.webkit.TokenBindingService;
import android.webkit.TracingController;
import android.webkit.ValueCallback;
import android.webkit.WebIconDatabase;
import android.webkit.WebStorage;
import android.webkit.WebView;
import android.webkit.WebViewDatabase;
import android.webkit.WebViewFactoryProvider;
import android.webkit.WebViewProvider;

/**
 * The application's WebViewFactoryProvider (WebViewFactory.sProviderInstance): its WebViews are
 * WebView2 instances (ADR-010). Its static part (WebView's static methods) too.
 */
public final class HostFactoryProvider implements WebViewFactoryProvider, WebViewFactoryProvider.Statics {
  static final HostWebData.Database database = new HostWebData.Database();
  private final HostWebData.Geolocation geolocation = new HostWebData.Geolocation();
  private final HostWebData.ServiceWorkers serviceWorkers = new HostWebData.ServiceWorkers();
  private final HostWebData.Tracing tracing = new HostWebData.Tracing();
  private final HostWebData.Icons icons = new HostWebData.Icons();
  private final HostWebStorage storage = new HostWebStorage();
  private HostCookieManager cookies;

  /** WebViewFactory.CHROMIUM_WEBVIEW_FACTORY_METHOD, called once per process. */
  public static WebViewFactoryProvider create(android.webkit.WebViewDelegate delegate) {
    WebViewHost.nativeInit(delegate.getDataDirectorySuffix());
    return new HostFactoryProvider();
  }

  public WebViewProvider createWebView(WebView webView, WebView.PrivateAccess privateAccess) {
    return new HostWebView(webView, privateAccess);
  }

  public WebViewFactoryProvider.Statics getStatics() {
    return this;
  }

  public synchronized CookieManager getCookieManager() {
    if (cookies == null) cookies = new HostCookieManager();
    return cookies;
  }

  public WebStorage getWebStorage() {
    return storage;
  }

  public WebViewDatabase getWebViewDatabase(android.content.Context context) {
    return database;
  }

  public GeolocationPermissions getGeolocationPermissions() {
    return geolocation;
  }

  public ServiceWorkerController getServiceWorkerController() {
    return serviceWorkers;
  }

  public TracingController getTracingController() {
    return tracing;
  }

  public WebIconDatabase getWebIconDatabase() {
    return icons;
  }

  /** None, as Chromium's WebViewChromiumFactoryProvider. */
  public TokenBindingService getTokenBindingService() {
    return null;
  }

  public ClassLoader getWebViewClassLoader() {
    return HostFactoryProvider.class.getClassLoader();
  }

  // --- Statics ---

  public String findAddress(String addr) {
    return null;
  }

  public String getDefaultUserAgent(android.content.Context context) {
    return WebViewHost.defaultUserAgent();
  }

  public void freeMemoryForTests() {}

  public void setWebContentsDebuggingEnabled(boolean enable) {}

  public void clearClientCertPreferences(Runnable onCleared) {
    if (onCleared != null) onCleared.run();
  }

  public void enableSlowWholeDocumentDraw() {}

  public android.net.Uri[] parseFileChooserResult(int resultCode, android.content.Intent intent) {
    return null;
  }

  /** Safe Browsing is not available: the callback hears false. */
  public void initSafeBrowsing(android.content.Context context, ValueCallback<Boolean> callback) {
    if (callback != null) callback.onReceiveValue(false);
  }

  public void setSafeBrowsingWhitelist(java.util.List<String> hosts, ValueCallback<Boolean> callback) {
    if (callback != null) callback.onReceiveValue(true);
  }

  public android.net.Uri getSafeBrowsingPrivacyPolicyUrl() {
    return android.net.Uri.parse("https://policies.google.com/privacy");
  }
}
