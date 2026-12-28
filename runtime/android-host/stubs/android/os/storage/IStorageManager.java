package android.os.storage;

public interface IStorageManager {
  abstract class Stub extends android.os.Binder implements IStorageManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  long getCacheQuotaBytes(String volumeUuid, int uid);

  long getAllocatableBytes(String volumeUuid, int flags, String callingPackage);

  void allocateBytes(String volumeUuid, long bytes, int flags, String callingPackage);
}
