package android.graphics.pdf.models;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class FormEditRecord {
  private FormEditRecord() {}

  public static final class Builder {
    public Builder(int type, int pageNumber, int widgetIndex) {}
    public native Builder setText(String text);
    public native FormEditRecord build();
  }
}
