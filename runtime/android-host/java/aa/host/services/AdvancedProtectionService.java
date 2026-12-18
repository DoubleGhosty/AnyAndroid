package aa.host.services;

import android.os.Binder;
import android.security.advancedprotection.IAdvancedProtectionService;

/**
 * The "advanced_protection" service (AdvancedProtectionService of Android 17) with Advanced
 * Protection mode off, as on a device where the user never turned it on: no feature is enforced.
 * Permissions as the AIDL's @EnforcePermission: QUERY_ADVANCED_PROTECTION_MODE to read,
 * MANAGE_ADVANCED_PROTECTION_MODE for the features.
 *
 * Not done: turning the mode on, callbacks, feature provisioning.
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

  public java.util.List getAdvancedProtectionFeatures(int[] types) {
    enforce("android.permission.MANAGE_ADVANCED_PROTECTION_MODE");
    return new java.util.ArrayList<>();
  }
}
