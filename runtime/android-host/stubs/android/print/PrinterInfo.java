package android.print;

public final class PrinterInfo {
  public static final int STATUS_IDLE = Stubs.integer();
  public static final int STATUS_UNAVAILABLE = Stubs.integer();

  public PrinterId getId() {
    throw new RuntimeException("stub");
  }

  public static final class Builder {
    public Builder(PrinterId printerId, String name, int status) {}

    public Builder(PrinterInfo other) {}

    public Builder setDescription(String description) {
      throw new RuntimeException("stub");
    }

    public Builder setCapabilities(PrinterCapabilitiesInfo capabilities) {
      throw new RuntimeException("stub");
    }

    public Builder incCustomPrinterIconGen() {
      throw new RuntimeException("stub");
    }

    public PrinterInfo build() {
      throw new RuntimeException("stub");
    }
  }
}
