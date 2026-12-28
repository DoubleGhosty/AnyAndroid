package android.webkit;

// Declaration of the framework class for javac only (see ../../../README.md).
public interface DownloadListener {
  void onDownloadStart(String url, String userAgent, String contentDisposition, String mimetype, long contentLength);
}
