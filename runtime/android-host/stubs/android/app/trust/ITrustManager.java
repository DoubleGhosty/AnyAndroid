package android.app.trust;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ITrustManager {
  abstract class Stub extends android.os.Binder implements ITrustManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }
}
