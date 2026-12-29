package android.webkit;

// Declaration of the framework class for javac only (see ../../../README.md).
public class WebChromeClient {
  public void onProgressChanged(WebView view, int newProgress) {}
  public void onReceivedTitle(WebView view, String title) {}
  public void onGeolocationPermissionsShowPrompt(String origin, GeolocationPermissions.Callback callback) {}
  public void onGeolocationPermissionsHidePrompt() {}
}
