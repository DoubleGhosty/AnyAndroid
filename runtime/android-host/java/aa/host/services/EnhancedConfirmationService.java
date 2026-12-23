package aa.host.services;

import android.app.ecm.IEnhancedConfirmationManager;

/**
 * The "ecm_enhanced_confirmation" service (EnhancedConfirmationService of the permission module,
 * android-17.0.0_r1), which the PermissionController asks before showing a request for a
 * restricted setting or permission (GrantPermissionsActivity.blockRestrictedPermissions).
 * EnhancedConfirmationService restricts them only for a package installed from an untrusted
 * source (a downloaded or local file, PackageInstaller.PACKAGE_SOURCE_DOWNLOADED_FILE or
 * LOCAL_FILE); AnyAndroid records no package source, so nothing is restricted and no
 * restriction can be cleared (the neutral answers of the other methods: null reason, false).
 */
public final class EnhancedConfirmationService extends IEnhancedConfirmationManager.Stub {
  /** IEnhancedConfirmationManager.isRestricted: no package comes from an untrusted source. */
  public boolean isRestricted(String packageName, String settingIdentifier, int userId) {
    return false;
  }
}
