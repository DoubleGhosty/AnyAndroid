package android.os;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IVibratorManagerService extends IInterface {
  abstract class Stub extends Binder implements IVibratorManagerService {
    public Stub(PermissionEnforcer enforcer) {}

    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
