package android.content;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class AttributionSource {
  public AttributionSource(int uid, String packageName, String attributionTag) {}

  public int getUid() {
    throw new RuntimeException("stub");
  }

  public AttributionSource(AttributionSourceState attributionSourceState) {
    throw new RuntimeException("stub");
  }

  public String getPackageName() {
    throw new RuntimeException("stub");
  }

  public android.os.IBinder getToken() {
    throw new RuntimeException("stub");
  }

  public AttributionSource getNext() {
    throw new RuntimeException("stub");
  }

  public AttributionSourceState asState() {
    throw new RuntimeException("stub");
  }

  public AttributionSource withToken(android.os.IBinder token) {
    throw new RuntimeException("stub");
  }

  public AttributionSource withDefaultToken() {
    throw new RuntimeException("stub");
  }

  public boolean equalsExceptToken(AttributionSource other) {
    throw new RuntimeException("stub");
  }

  public void enforceCallingUid() {
    throw new RuntimeException("stub");
  }
}
