package android;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class R {
  /** Not a constant javac could copy into the host code. */
  private static int integer() {
    throw new RuntimeException("stub");
  }

  public static final class attr {
    public static final int progressBarStyleHorizontal = integer();
  }

  public static final class string {
    public static final int cancel = integer();
  }

  public static final class style {
    public static final int Theme_DeviceDefault_Light_Dialog_Alert = integer();
  }
}
