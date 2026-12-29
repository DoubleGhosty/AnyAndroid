package android.location;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class LocationResult {
  public static LocationResult wrap(java.util.List<Location> locations) {
    throw new RuntimeException("stub");
  }

  public LocationResult validate() throws BadLocationException {
    throw new RuntimeException("stub");
  }

  public static class BadLocationException extends Exception {
    public BadLocationException(String message) {}
  }
}
