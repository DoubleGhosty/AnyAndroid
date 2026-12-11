package android.os.storage;

public interface IStorageManager {
  abstract class Stub extends android.os.Binder implements IStorageManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }
}
