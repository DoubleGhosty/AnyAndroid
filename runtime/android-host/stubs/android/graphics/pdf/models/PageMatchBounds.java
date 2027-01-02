package android.graphics.pdf.models;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class PageMatchBounds {
  private PageMatchBounds() {}
  public native java.util.List<android.graphics.RectF> getBounds();
  public native int getTextStartIndex();
}
