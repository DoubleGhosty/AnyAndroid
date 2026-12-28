package aa.host.services;

import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteException;
import android.security.advancedprotection.IAdvancedProtectionCallback;
import android.security.advancedprotection.IAdvancedProtectionService;
import java.util.HashMap;
import java.util.Map;

/**
 * The "advanced_protection" service (AdvancedProtectionService of Android 17) with Advanced
 * Protection mode off, as on a device where the user never turned it on: no feature is enforced.
 * Permissions as the AIDL's @EnforcePermission: QUERY_ADVANCED_PROTECTION_MODE to read,
 * MANAGE_ADVANCED_PROTECTION_MODE for the features.
 *
 * Not done: turning the mode on (its callbacks are only told the mode is off, as they register),
 * the callbacks of the features, feature provisioning.
 */
public final class AdvancedProtectionService extends IAdvancedProtectionService.Stub {
  private final PackageService packages;

  public AdvancedProtectionService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  private void enforce(String permission) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == 0) return;
    throw new SecurityException("Access denied, requires: " + permission);
  }

  public boolean isAdvancedProtectionEnabled() {
    enforce("android.permission.QUERY_ADVANCED_PROTECTION_MODE");
    return false;
  }

  /** The callbacks, by binder; one goes with its process. */
  private final Map<IBinder, IAdvancedProtectionCallback> callbacks = new HashMap<>();

  /** sendCallbackAdded: the callback is told the current mode at once, from the service's thread. */
  @Override
  public void registerAdvancedProtectionCallback(IAdvancedProtectionCallback callback) throws RemoteException {
    enforce("android.permission.QUERY_ADVANCED_PROTECTION_MODE");
    IBinder b = callback.asBinder();
    b.linkToDeath(() -> {
      synchronized (callbacks) {
        callbacks.remove(b);
      }
    }, 0);
    synchronized (callbacks) {
      callbacks.put(b, callback);
    }
    SystemBackground.handler().post(() -> {
      try {
        callback.onAdvancedProtectionChanged(false);
      } catch (RemoteException e) {
        // Its process is gone: the death recipient removes it.
      }
    });
  }

  @Override
  public void unregisterAdvancedProtectionCallback(IAdvancedProtectionCallback callback) {
    enforce("android.permission.QUERY_ADVANCED_PROTECTION_MODE");
    synchronized (callbacks) {
      callbacks.remove(callback.asBinder());
    }
  }

  public java.util.List getAdvancedProtectionFeatures(int[] types) {
    enforce("android.permission.MANAGE_ADVANCED_PROTECTION_MODE");
    return new java.util.ArrayList<>();
  }
}
