package aa.host.webkit;

import android.webkit.CookieManager;
import android.webkit.ValueCallback;
import android.webkit.WebView;

/** CookieManager over the cookies of WebView2 (one store per process, as in Android). */
final class HostCookieManager extends CookieManager {
  private boolean accept = true;
  private boolean thirdParty;

  public synchronized void setAcceptCookie(boolean accept) {
    this.accept = accept;
  }

  public synchronized boolean acceptCookie() {
    return accept;
  }

  public synchronized void setAcceptThirdPartyCookies(WebView webview, boolean accept) {
    thirdParty = accept;
  }

  public synchronized boolean acceptThirdPartyCookies(WebView webview) {
    return thirdParty;
  }

  public void setCookie(String url, String value) {
    if (url != null && value != null) WebViewHost.nativeSetCookie(url, value);
  }

  public void setCookie(String url, String value, ValueCallback<Boolean> callback) {
    setCookie(url, value);
    if (callback != null) callback.onReceiveValue(true);
  }

  /** Waits for WebView2's answer, as Chromium's CookieManager waits for its IO thread. */
  public String getCookie(String url) {
    return url == null ? null : WebViewHost.nativeGetCookies(url);
  }

  public String getCookie(String url, boolean privateBrowsing) {
    return getCookie(url);
  }

  public void removeSessionCookie() {}

  public void removeSessionCookies(ValueCallback<Boolean> callback) {
    if (callback != null) callback.onReceiveValue(false);
  }

  public void removeAllCookie() {
    WebViewHost.nativeRemoveAllCookies();
  }

  public void removeAllCookies(ValueCallback<Boolean> callback) {
    WebViewHost.nativeRemoveAllCookies();
    if (callback != null) callback.onReceiveValue(true);
  }

  public boolean hasCookies() {
    return true;
  }

  public boolean hasCookies(boolean privateBrowsing) {
    return true;
  }

  public void removeExpiredCookie() {}

  public void flush() {}

  protected boolean allowFileSchemeCookiesImpl() {
    return false;
  }

  protected void setAcceptFileSchemeCookiesImpl(boolean accept) {}
}
