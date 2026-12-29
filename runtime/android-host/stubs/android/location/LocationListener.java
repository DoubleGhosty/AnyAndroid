package android.location;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface LocationListener {
  void onLocationChanged(Location location);

  default void onFlushComplete(int requestCode) {}

  default void onProviderEnabled(String provider) {}

  default void onProviderDisabled(String provider) {}
}
