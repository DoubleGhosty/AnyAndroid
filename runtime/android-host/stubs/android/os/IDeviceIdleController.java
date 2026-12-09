package android.os;

public interface IDeviceIdleController {
  abstract class Stub extends Binder implements IDeviceIdleController {
    public Stub(PermissionEnforcer enforcer) {}
  }
}
