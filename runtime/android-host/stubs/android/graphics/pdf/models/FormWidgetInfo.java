package android.graphics.pdf.models;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class FormWidgetInfo {
  private FormWidgetInfo() {}
  public native int getWidgetType();
  public native int getWidgetIndex();
  public native String getWidgetName();
  public native String getTextValue();
  public native android.graphics.Rect getWidgetRect();
  public native boolean isReadOnly();
}
