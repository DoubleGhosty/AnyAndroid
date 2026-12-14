package android.app.supervision;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ISupervisionManager {
  abstract class Stub extends android.os.Binder implements ISupervisionManager {
    public Stub() {}
  }
}
