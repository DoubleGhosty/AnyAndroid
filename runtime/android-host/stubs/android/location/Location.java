package android.location;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class Location {
  public Location(String provider) {}

  public Location(Location location) {}

  public double getLatitude() {
    throw new RuntimeException("stub");
  }

  public void setLatitude(double latitudeDegrees) {
    throw new RuntimeException("stub");
  }

  public double getLongitude() {
    throw new RuntimeException("stub");
  }

  public void setLongitude(double longitudeDegrees) {
    throw new RuntimeException("stub");
  }

  public float getAccuracy() {
    throw new RuntimeException("stub");
  }

  public void setAccuracy(float horizontalAccuracyMeters) {
    throw new RuntimeException("stub");
  }

  public void setAltitude(double altitudeMeters) {
    throw new RuntimeException("stub");
  }

  public void setVerticalAccuracyMeters(float altitudeAccuracyMeters) {
    throw new RuntimeException("stub");
  }

  public void setBearing(float bearingDegrees) {
    throw new RuntimeException("stub");
  }

  public void setSpeed(float speedMetersPerSecond) {
    throw new RuntimeException("stub");
  }

  public boolean hasAccuracy() {
    throw new RuntimeException("stub");
  }

  public long getTime() {
    throw new RuntimeException("stub");
  }

  public void setTime(long timeMs) {
    throw new RuntimeException("stub");
  }

  public void setElapsedRealtimeNanos(long elapsedRealtimeNs) {
    throw new RuntimeException("stub");
  }

  public long getElapsedRealtimeNanos() {
    throw new RuntimeException("stub");
  }

  public long getElapsedRealtimeMillis() {
    throw new RuntimeException("stub");
  }

  public long getElapsedRealtimeAgeMillis() {
    throw new RuntimeException("stub");
  }

  public float distanceTo(Location dest) {
    throw new RuntimeException("stub");
  }

  public boolean isComplete() {
    throw new RuntimeException("stub");
  }

  public boolean isMock() {
    throw new RuntimeException("stub");
  }

  public void setMock(boolean mock) {
    throw new RuntimeException("stub");
  }

  public String getProvider() {
    throw new RuntimeException("stub");
  }

  public void removeBearing() {
    throw new RuntimeException("stub");
  }

  public void removeSpeed() {
    throw new RuntimeException("stub");
  }

  public void removeAltitude() {
    throw new RuntimeException("stub");
  }

  public void setExtras(android.os.Bundle extras) {
    throw new RuntimeException("stub");
  }
}
