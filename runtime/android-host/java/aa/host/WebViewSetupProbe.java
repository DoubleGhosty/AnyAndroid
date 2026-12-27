package aa.host;

import android.webkit.WebView;

/**
 * What a process does before its first WebView (e2e process-webview-setup): choose the suffix of
 * its data directory, which Android accepts until the provider is created, then refuses, and
 * disable the WebView, refused then too. The Google application does it in its Application.
 */
public final class WebViewSetupProbe {
  private WebViewSetupProbe() {}

  private static String outcome(Runnable call) {
    try {
      call.run();
      return "accepté";
    } catch (RuntimeException e) {
      Throwable cause = e.getCause() instanceof java.lang.reflect.InvocationTargetException ? e.getCause().getCause() : e;
      return cause.getMessage();
    }
  }

  public static Object run(Object app) throws Exception {
    Runnable suffix = () -> Reflect.callStatic(WebView.class, "setDataDirectorySuffix", "sonde");
    String before = outcome(suffix);
    String agent = (String) Class.forName("android.webkit.WebSettings")
        .getMethod("getDefaultUserAgent", Class.forName("android.content.Context")).invoke(null, app);
    Object provider = Reflect.callStatic(Class.forName("android.webkit.WebViewFactory"), "getProvider");
    System.out.println("WebView : suffixe " + before + ", agent " + agent.contains("; wv) AppleWebKit/") + ", fournisseur "
        + provider.getClass().getSimpleName() + ", ensuite " + outcome(suffix) + " ; "
        + outcome(() -> Reflect.callStatic(WebView.class, "disableWebView")));
    return null;
  }
}
