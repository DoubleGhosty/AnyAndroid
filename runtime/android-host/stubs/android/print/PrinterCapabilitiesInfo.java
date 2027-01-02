package android.print;

public final class PrinterCapabilitiesInfo {
  public static final class Builder {
    public Builder(PrinterId printerId) {}

    public Builder addMediaSize(PrintAttributes.MediaSize mediaSize, boolean isDefault) {
      throw new RuntimeException("stub");
    }

    public Builder addResolution(PrintAttributes.Resolution resolution, boolean isDefault) {
      throw new RuntimeException("stub");
    }

    public Builder setMinMargins(PrintAttributes.Margins margins) {
      throw new RuntimeException("stub");
    }

    public Builder setColorModes(int colorModes, int defaultColorMode) {
      throw new RuntimeException("stub");
    }

    public Builder setDuplexModes(int duplexModes, int defaultDuplexMode) {
      throw new RuntimeException("stub");
    }

    public PrinterCapabilitiesInfo build() {
      throw new RuntimeException("stub");
    }
  }
}
