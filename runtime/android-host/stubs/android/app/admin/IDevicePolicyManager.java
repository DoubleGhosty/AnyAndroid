package android.app.admin;

public interface IDevicePolicyManager {
  abstract class Stub extends android.os.Binder implements IDevicePolicyManager {
    public Stub() {}
  }

  SystemUpdatePolicy getSystemUpdatePolicy();
}
