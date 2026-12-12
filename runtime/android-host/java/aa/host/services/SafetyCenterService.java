package aa.host.services;

import android.os.Binder;

/**
 * The "safety_center" service (SafetyCenterService of the permission APEX) of a device whose
 * Safety Center is disabled (the safety_center_is_enabled flag off, a configuration AOSP
 * supports): isSafetyCenterEnabled is false, so callers fall back to their own screens, and the
 * calls a disabled Safety Center ignores are accepted without effect. Reading the status needs
 * READ_SAFETY_CENTER_STATUS or SEND_SAFETY_CENTER_UPDATE, as SafetyCenterService checks.
 */
public final class SafetyCenterService extends android.safetycenter.ISafetyCenterManager.Stub {
  private final PackageService packages;

  public SafetyCenterService(PackageService packages) {
    this.packages = packages;
  }

  public boolean isSafetyCenterEnabled() {
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != 1000 && packages.checkUidPermission("android.permission.READ_SAFETY_CENTER_STATUS", uid) != 0
        && packages.checkUidPermission("android.permission.SEND_SAFETY_CENTER_UPDATE", uid) != 0) {
      throw new SecurityException("isSafetyCenterEnabled requires android.permission.READ_SAFETY_CENTER_STATUS or "
          + "android.permission.SEND_SAFETY_CENTER_UPDATE");
    }
    return false;
  }

  public void refreshSafetySources(int refreshReason, int userId) {}

  public void refreshSpecificSafetySources(int refreshReason, int userId, java.util.List safetySourceIds) {}
}
