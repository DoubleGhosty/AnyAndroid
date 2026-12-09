package aa.host.services;

import aa.host.Reflect;
import android.os.Binder;

/**
 * The "legacy_permission" service: the access checks of LegacyPermissionManagerService
 * (android-17.0.0_r1) to device identifiers and to the phone number. App ops keep their default
 * modes on AnyAndroid (see {@link AppOpsService}); there is no device policy owner, no carrier
 * privilege, and default permissions are never granted to telephony or carrier applications
 * (there are none).
 */
public final class LegacyPermissionService extends android.permission.ILegacyPermissionManager.Stub {
  private static final int PERMISSION_GRANTED = 0;
  private static final int PERMISSION_DENIED = -1;
  private static final int MODE_ALLOWED = 0;
  private static final int MODE_FOREGROUND = 4;
  private static final int Q = 29;

  private final PackageService packages;

  public LegacyPermissionService(PackageService packages) {
    this.packages = packages;
  }

  private boolean granted(String permission, int uid) {
    return uid == 1000 || uid == 0 || packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED;
  }

  /** AppOpsManager.noteOpNoThrow with the op's default mode, the only one on AnyAndroid. */
  private static boolean opAllowed(String op) {
    Class<?> ops = Reflect.type("android.app.AppOpsManager");
    int code = (Integer) Reflect.callStatic(ops, "strOpToOp", op);
    int mode = (Integer) Reflect.callStatic(ops, "opToDefaultMode", code);
    return mode == MODE_ALLOWED || mode == MODE_FOREGROUND;
  }

  /**
   * verifyCallerCanCheckAccess: an application only checks for itself, and the package must be
   * the uid's.
   */
  private void verifyCallerCanCheckAccess(String packageName, String message, int pid, int uid) {
    int callingUid = Binder.getCallingUid();
    int callingPid = Binder.getCallingPid();
    boolean reportError = callingUid % 100000 >= 10000 && (callingUid != uid || callingPid != pid);
    if (packageName != null && uid % 100000 >= 10000 && packages.getPackageUid(packageName, 0, 0) != uid) {
      reportError = true;
    }
    if (reportError) {
      throw new SecurityException(String.format("Calling uid %d, pid %d cannot access for package %s (uid=%d, pid=%d): %s",
          callingUid, callingPid, packageName, uid, pid, message));
    }
  }

  public int checkDeviceIdentifierAccess(String packageName, String message, String callingFeatureId, int pid,
      int uid) {
    verifyCallerCanCheckAccess(packageName, message, pid, uid);
    int appId = uid % 100000;
    if (appId == 1000 || appId == 0) return PERMISSION_GRANTED;
    if (granted("android.permission.READ_PRIVILEGED_PHONE_STATE", uid)) return PERMISSION_GRANTED;
    if (packageName != null && opAllowed("android:read_device_identifiers")) return PERMISSION_GRANTED;
    return PERMISSION_DENIED;
  }

  /** checkPermissionAndAppop: the permission (when one is named) and its app op. */
  private boolean permissionAndAppop(String permission, String op, int uid) {
    if (permission != null && !granted(permission, uid)) return false;
    return opAllowed(op);
  }

  public int checkPhoneNumberAccess(String packageName, String message, String callingFeatureId, int pid, int uid) {
    verifyCallerCanCheckAccess(packageName, message, pid, uid);
    if (granted("android.permission.READ_PRIVILEGED_PHONE_STATE", uid)) return PERMISSION_GRANTED;
    if (packageName == null) return PERMISSION_DENIED;
    boolean preR = packages.getPackageUid(packageName, 0, 0) != -1 && packages.getTargetSdkVersion(packageName) <= Q;
    if (preR && permissionAndAppop("android.permission.READ_PHONE_STATE", "android:read_phone_state", uid)) {
      return PERMISSION_GRANTED;
    }
    if (permissionAndAppop(null, "android:write_sms", uid)) return PERMISSION_GRANTED;
    if (permissionAndAppop("android.permission.READ_PHONE_NUMBERS", "android:read_phone_numbers", uid)) {
      return PERMISSION_GRANTED;
    }
    if (permissionAndAppop("android.permission.READ_SMS", "android:read_sms", uid)) return PERMISSION_GRANTED;
    return PERMISSION_DENIED;
  }
}
