package android.graphics.pdf.content;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class PdfPageLinkContent {
  private PdfPageLinkContent() {}
  public native java.util.List<android.graphics.RectF> getBounds();
  public native android.net.Uri getUri();
}
