package aa.host;

import android.app.Activity;
import android.print.PrintAttributes;
import android.print.PrintDocumentAdapter;
import android.webkit.WebView;
import android.webkit.WebViewClient;

/**
 * An application that prints a web page (e2e process-webview-print), as Android's guide says: a WebView made for this, never shown,
 * and its adapter given to PrintManager once the page is there. Two pages, one blue and one green.
 */
public final class WebPrintProbe {
  private WebPrintProbe() {}

  private static final String PAGE = "<html><body style='margin:0'><div style='height:9in;background:#0000ff;break-after:page'></div>"
      + "<div style='height:9in;background:#009900;color:white;font-size:40px'>Seconde page</div></body></html>";
  /** As the application would keep it. */
  private static WebView view;

  public static Object run(Object app) {
    Activity activity = PrintProbe.activity();
    view = new WebView(activity);
    view.setWebViewClient(new WebViewClient() {
      @Override
      public void onPageFinished(WebView page, String url) {
        PrintDocumentAdapter document = (PrintDocumentAdapter) Reflect.call(page, "createPrintDocumentAdapter", "Page");
        view = null;
        PrintProbe.print(activity, "Page", document, new PrintAttributes.Builder().build());
      }
    });
    Reflect.call(view, "loadDataWithBaseURL", null, PAGE, "text/HTML", "UTF-8", null);
    return Boolean.FALSE;
  }
}
