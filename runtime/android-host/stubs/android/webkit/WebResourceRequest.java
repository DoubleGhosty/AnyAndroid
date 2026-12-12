package android.webkit;

// Declaration of the framework class for javac only (see ../../../README.md).
public interface WebResourceRequest {
  android.net.Uri getUrl();
  boolean isForMainFrame();
  boolean isRedirect();
  boolean hasGesture();
  String getMethod();
  java.util.Map<String, String> getRequestHeaders();
}
