package aa.host.services;

import android.content.IRestrictionsManager;
import android.content.Intent;
import android.os.Binder;
import android.os.Bundle;
import android.os.PersistableBundle;

/**
 * The "restrictions" service (RestrictionsManagerService of Android 17) of a device without a
 * device administrator: no application restrictions, no restrictions provider. Google's Play
 * Store reads it while its Application is created (getSystemService returned null without it).
 *
 * Not done: device policy (DevicePolicyManagerService), hence restrictions providers and the
 * permission requests they answer.
 */
public final class RestrictionsService extends IRestrictionsManager.Stub {
  private final PackageService packages;

  public RestrictionsService(PackageService packages) {
    this.packages = packages;
  }

  /**
   * getApplicationRestrictions: UserManager.getApplicationRestrictions for the caller, whose
   * package it must be (UserManagerService checks it); none set: an empty Bundle.
   */
  public Bundle getApplicationRestrictions(String packageName) {
    enforceCallerMatchesPackage(packageName, "Only system may: get application restrictions for other user/app " + packageName);
    return new Bundle();
  }

  /** getApplicationRestrictionsPerAdminForUser: one Bundle per administrator: none. */
  public java.util.List<Bundle> getApplicationRestrictionsPerAdminForUser(int userId, String packageName) {
    enforceCallerMatchesPackage(packageName, "Only system may: get application restrictions for other user/app " + packageName);
    return new java.util.ArrayList<>();
  }

  /** hasRestrictionsProvider: DevicePolicyManager.getRestrictionsProvider: none. */
  public boolean hasRestrictionsProvider() {
    return false;
  }

  /** requestPermission: the caller's package checked, then no provider to ask. */
  public void requestPermission(String packageName, String requestType, String requestId, PersistableBundle requestData) {
    enforceCallerMatchesPackage(packageName, "Package name does not match caller ");
    throw new IllegalStateException("Cannot request permission without a restrictions provider registered");
  }

  /** createLocalApprovalIntent: no restrictions provider, no intent. */
  public Intent createLocalApprovalIntent() {
    return null;
  }

  /** notifyPermissionResponse: only the restrictions provider may answer: there is none. */
  public void notifyPermissionResponse(String packageName, PersistableBundle response) {
    throw new SecurityException("No restrictions provider registered for user");
  }

  private void enforceCallerMatchesPackage(String packageName, String message) {
    int uid = Binder.getCallingUid();
    if (uid == 1000 || uid == 0) return;
    String[] own = packages.getPackagesForUid(uid);
    if (own != null) {
      for (String p : own) if (p.equals(packageName)) return;
    }
    throw new SecurityException(message.endsWith(" ") ? message + uid : message);
  }
}
