package android.webkit;

// Declaration of the framework class for javac only (see ../../../README.md).
public class GeolocationPermissions {
  public GeolocationPermissions() {}

  public interface Callback {
    void invoke(String origin, boolean allow, boolean retain);
  }
}
