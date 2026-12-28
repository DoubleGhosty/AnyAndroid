package android.security.advancedprotection;

public interface IAdvancedProtectionService {
  abstract class Stub extends android.os.Binder implements IAdvancedProtectionService {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  void registerAdvancedProtectionCallback(IAdvancedProtectionCallback callback) throws android.os.RemoteException;

  void unregisterAdvancedProtectionCallback(IAdvancedProtectionCallback callback);
}
