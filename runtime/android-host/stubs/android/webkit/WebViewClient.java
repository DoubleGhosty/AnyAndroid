package android.webkit;

import android.graphics.Bitmap;

// Declaration of the framework class for javac only (see ../../../README.md).
public class WebViewClient {
  public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
    throw new RuntimeException("stub");
  }
  public void onPageStarted(WebView view, String url, Bitmap favicon) {}
  public void onPageFinished(WebView view, String url) {}
  public void onPageCommitVisible(WebView view, String url) {}
  public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {}
  public void doUpdateVisitedHistory(WebView view, String url, boolean isReload) {}
}
