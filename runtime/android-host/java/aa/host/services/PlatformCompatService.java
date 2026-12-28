package aa.host.services;

import aa.host.Reflect;
import android.content.pm.ApplicationInfo;
import com.android.internal.compat.IPlatformCompat;

/**
 * The "platform_compat" service (com.android.server.compat.PlatformCompat of
 * android-17.0.0_r1): whether a compatibility change applies to an application, for the system
 * side (CompatChanges.isChangeEnabled with a uid or a package, as ForegroundServiceTypePolicy
 * asks). The rules are those of /system/etc/compatconfig that the process loaded
 * (CompatibilityRules), checked against the application's target SDK; a uid or package without
 * an application gets the change's default (enabled unless disabled).
 *
 * <p>Not done: overrides (adb am compat, the platform's own), the statsd reports (reportChange
 * is accepted without effect), the permission checks (READ_COMPAT_CHANGE_CONFIG,
 * LOG_COMPAT_CHANGE): the system side shares this process with the application, so the calling
 * uid does not tell them apart.
 */
public final class PlatformCompatService extends IPlatformCompat.Stub {
  private final PackageService packages;

  public PlatformCompatService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  /** CompatibilityRules.isChangeEnabled(changeId, targetSdk). */
  private static boolean rules(long changeId, int targetSdk) {
    return (Boolean) Reflect.callStatic(Reflect.type("com.android.internal.compat.CompatibilityRules"),
        "isChangeEnabled", changeId, targetSdk);
  }

  /** CompatConfig.defaultChangeIdValue: enabled unless the change is disabled for every target. */
  private static boolean defaultValue(long changeId) {
    return rules(changeId, Integer.MAX_VALUE);
  }

  @Override
  public boolean isChangeEnabled(long changeId, ApplicationInfo appInfo) {
    return appInfo == null ? defaultValue(changeId) : rules(changeId, appInfo.targetSdkVersion);
  }

  @Override
  public boolean isChangeEnabledByPackageName(long changeId, String packageName, int userId) {
    ApplicationInfo ai = packages.getApplicationInfo(packageName, 0, userId);
    return isChangeEnabled(changeId, ai);
  }

  /** Every package of the uid must have the change; a uid without package gets the default. */
  @Override
  public boolean isChangeEnabledByUid(long changeId, int uid) {
    String[] names = packages.getPackagesForUid(uid);
    if (names == null) return defaultValue(changeId);
    for (String name : names) if (!isChangeEnabledByPackageName(changeId, name, uid / 100000)) return false;
    return true;
  }

  @Override
  public void reportChange(long changeId, ApplicationInfo appInfo) {}

  @Override
  public void reportChangeByPackageName(long changeId, String packageName, int userId) {}

  @Override
  public void reportChangeByUid(long changeId, int uid) {}
}
