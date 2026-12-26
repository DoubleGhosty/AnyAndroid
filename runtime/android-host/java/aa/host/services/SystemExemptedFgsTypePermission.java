package aa.host.services;

import android.app.ForegroundServiceTypePolicy;
import android.content.Context;
import android.content.pm.PackageInfo;
import android.os.ServiceManager;

/**
 * ActiveServices.SystemExemptedFgsTypePermission (android-17.0.0_r1): who may start a foreground
 * service of type "systemExempted" without the permissions of its policy, for the reasons of
 * AppRestrictionController (getPotentialSystemExemptionReason, getPotentialUserAllowedExemptionReason).
 * The Play Store's VpaService runs this way: Google's sysconfig puts it on the power-save allow list.
 *
 * <p>Kept: the uids below FIRST_APPLICATION_UID, the system's power-save allow lists, the system
 * modules, &lt;bg-restriction-exemption&gt; of the image's sysconfig, the operation
 * SYSTEM_EXEMPT_FROM_POWER_RESTRICTIONS and the user's allow list. What this device never has gives
 * no exemption: demo mode, a device or profile owner, an active administrator, a carrier
 * application, a holder of the emergency role. Not looked at: persistent processes and the
 * required package installer.
 */
public final class SystemExemptedFgsTypePermission extends ForegroundServiceTypePolicy.ForegroundServiceTypePermission {
  private static final int PERMISSION_GRANTED = 0;
  private static final int PERMISSION_DENIED = -1;
  private static final int FIRST_APPLICATION_UID = 10000;
  private static final int PER_USER_RANGE = 100000;
  /** AppOpsManager. */
  private static final int OP_ACTIVATE_VPN = 47;
  private static final int OP_ACTIVATE_PLATFORM_VPN = 94;
  private static final int OP_SYSTEM_EXEMPT_FROM_POWER_RESTRICTIONS = 128;
  private static final int MODE_ALLOWED = 0;
  /** ServiceInfo.FOREGROUND_SERVICE_TYPE_SYSTEM_EXEMPTED and _NONE. */
  private static final int TYPE_SYSTEM_EXEMPTED = 1 << 10;
  private static final int TYPE_NONE = 0;

  private final PackageService packages;

  public SystemExemptedFgsTypePermission(PackageService packages) {
    super("System exempted");
    this.packages = packages;
  }

  /** ActiveServices.initSystemExemptedFgsTypePermission. */
  static void init(PackageService packages) {
    ForegroundServiceTypePolicy.ForegroundServiceTypePolicyInfo info =
        ForegroundServiceTypePolicy.getDefaultPolicy().getForegroundServiceTypePolicyInfo(TYPE_SYSTEM_EXEMPTED, TYPE_NONE);
    if (info != null) info.setCustomPermission(new SystemExemptedFgsTypePermission(packages));
  }

  @Override
  public int checkPermission(Context context, int callerUid, int callerPid, String packageName,
      boolean allowWhileInUse) {
    return exempted(callerUid, packageName) ? PERMISSION_GRANTED : PERMISSION_DENIED;
  }

  private boolean exempted(int uid, String pkg) {
    if (uid >= 0 && uid % PER_USER_RANGE < FIRST_APPLICATION_UID) return true;  // REASON_SYSTEM_UID
    DeviceIdleService idle = (DeviceIdleService) ServiceManager.getService("deviceidle");
    if (idle.isSystemAllowlisted(uid)) return true;  // REASON_SYSTEM_ALLOW_LISTED
    if (isSystemModule(pkg)) return true;
    if (idle.isBgRestrictionExempted(pkg)) return true;  // REASON_SYSTEM_ALLOW_LISTED too
    AppOpsService ops = (AppOpsService) ServiceManager.getService("appops");
    if (ops.checkOperation(OP_SYSTEM_EXEMPT_FROM_POWER_RESTRICTIONS, uid, pkg) == MODE_ALLOWED) return true;
    // getPotentialUserAllowedExemptionReason: these two come before the user's list, and are not
    // among the reasons that this permission takes.
    if (ops.checkOperation(OP_ACTIVATE_VPN, uid, pkg) == MODE_ALLOWED
        || ops.checkOperation(OP_ACTIVATE_PLATFORM_VPN, uid, pkg) == MODE_ALLOWED) {
      return false;
    }
    return idle.isUserAllowlisted(uid);  // REASON_ALLOWLISTED_PACKAGE
  }

  /** AppRestrictionController.isSystemModule: a module, or a package read from an APEX. */
  private boolean isSystemModule(String pkg) {
    if (packages.getModuleInfo(pkg, 0) != null) return true;
    PackageInfo info = packages.getPackageInfo(pkg, 0, 0);
    return info != null && info.applicationInfo != null && info.applicationInfo.sourceDir != null
        && info.applicationInfo.sourceDir.startsWith("/apex");
  }
}
