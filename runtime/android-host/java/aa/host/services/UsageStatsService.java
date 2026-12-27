package aa.host.services;

import android.app.usage.UsageEvents;
import android.app.usage.UsageEventsQuery;
import android.content.pm.ParceledListSlice;
import android.os.Binder;
import android.os.IBinder;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Objects;
import java.util.Set;

/**
 * The "usagestats" service (UsageStatsService and AppStandbyController, android-17.0.0_r1) of a
 * device whose usage history is empty, with the permission checks of the original.
 *
 * <p>App standby is off, as the image's config_enableAutoPowerModes (false) sets it
 * (AppStandbyController.Injector.isAppIdleEnabled): every installed package is in
 * STANDBY_BUCKET_EXEMPTED, none is inactive, and a change of bucket has no effect. GmsCore asks
 * for the bucket of the recipient of each push message.
 *
 * <p>Not done: the history itself (the activities shown, the interactions and the choices
 * reported are checked, then dropped; queries find nothing), the time limits and session
 * observers, broadcast response statistics.
 */
public final class UsageStatsService extends android.app.usage.IUsageStatsManager.Stub {
  private static final int SYSTEM_UID = 1000;
  private static final int OP_GET_USAGE_STATS = 43;
  private static final int MODE_ALLOWED = 0, MODE_DEFAULT = 3;
  private static final int STANDBY_BUCKET_EXEMPTED = 5, STANDBY_BUCKET_NEVER = 50;
  private static final int USAGE_SOURCE_TASK_ROOT_ACTIVITY = 1;

  private final PackageService packages;
  private final AppOpsService appOps;
  /** mUsageReporters: the tokens started, by activity. */
  private final Map<Integer, Set<String>> usageReporters = new HashMap<>();

  public UsageStatsService(PackageService packages, AppOpsService appOps) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.appOps = appOps;
  }

  private boolean holds(String permission) {
    int uid = Binder.getCallingUid();
    return uid == 0 || uid == SYSTEM_UID || packages.checkUidPermission(permission, uid) == 0;
  }

  private void enforce(String permission) {
    if (!holds(permission)) throw new SecurityException("Access denied, requires: " + permission);
  }

  private boolean hasQueryPermission(String callingPackage) {
    int uid = Binder.getCallingUid();
    if (uid == SYSTEM_UID) return true;
    int mode = appOps.noteMode(OP_GET_USAGE_STATS, uid, callingPackage);
    if (mode == MODE_DEFAULT) return holds("android.permission.PACKAGE_USAGE_STATS");
    return mode == MODE_ALLOWED;
  }

  private boolean canReportUsageStats() {
    return holds("android.permission.REPORT_USAGE_STATS");
  }

  private void checkCallerIsSameApp(String pkg) {
    int uid = Binder.getCallingUid();
    if (pkg == null || packages.getPackageUid(pkg, 0, 0) != uid) {
      throw new SecurityException("Calling uid " + uid + " cannot query eventsfor package " + pkg);
    }
  }

  // The history is empty: nothing to list (UsageStatsManager makes an empty result of null).

  public ParceledListSlice queryUsageStats(int bucketType, long beginTime, long endTime, String callingPackage,
      int userId) {
    return null;
  }

  public ParceledListSlice queryConfigurationStats(int bucketType, long beginTime, long endTime,
      String callingPackage) {
    return null;
  }

  public ParceledListSlice queryEventStats(int bucketType, long beginTime, long endTime, String callingPackage) {
    return null;
  }

  public UsageEvents queryEvents(long beginTime, long endTime, String callingPackage) {
    return null;
  }

  public UsageEvents queryEventsWithFilter(UsageEventsQuery query, String callingPackage) {
    Objects.requireNonNull(query);
    Objects.requireNonNull(callingPackage);
    return null;
  }

  public UsageEvents queryEventsForPackage(long beginTime, long endTime, String callingPackage) {
    checkCallerIsSameApp(callingPackage);
    return null;
  }

  public UsageEvents queryEventsForUser(long beginTime, long endTime, int userId, String callingPackage) {
    return null;
  }

  public UsageEvents queryEventsForPackageForUser(long beginTime, long endTime, int userId, String pkg,
      String callingPackage) {
    if (!hasQueryPermission(callingPackage)) return null;
    if (Binder.getCallingUid() != SYSTEM_UID) checkCallerIsSameApp(pkg);
    return null;
  }

  public long getLastTimeAnyComponentUsed(String packageName, String callingPackage) {
    if (!holds("android.permission.INTERACT_ACROSS_USERS")) {
      throw new SecurityException("Caller doesn't have INTERACT_ACROSS_USERS permission");
    }
    if (!hasQueryPermission(callingPackage)) {
      throw new SecurityException("Don't have permission to query usage stats");
    }
    return 0;
  }

  // App standby, off on this device.

  public boolean isAppStandbyEnabled() {
    return false;
  }

  public boolean isAppInactive(String packageName, int userId, String callingPackage) {
    return false;
  }

  public void setAppInactive(String packageName, boolean idle, int userId) {
    if (!holds("android.permission.CHANGE_APP_IDLE_STATE")) {
      throw new SecurityException("No permission to change app idle state: Neither user " + Binder.getCallingUid()
          + " nor current process has android.permission.CHANGE_APP_IDLE_STATE.");
    }
  }

  private void checkBucketQuery(String packageName, String callingPackage, String what) {
    int packageUid = packages.getPackageUid(packageName, 0, 0);
    if (packageUid != Binder.getCallingUid() && !hasQueryPermission(callingPackage)) {
      throw new SecurityException("Don't have permission to query " + what.replace("standby", "app standby"));
    }
    if (packageUid < 0) {
      throw new IllegalArgumentException("Cannot get " + what + " for non existent package (" + packageName + ")");
    }
  }

  public int getAppStandbyBucket(String packageName, String callingPackage, int userId) {
    checkBucketQuery(packageName, callingPackage, "standby bucket");
    return STANDBY_BUCKET_EXEMPTED;
  }

  public int getAppMinStandbyBucket(String packageName, String callingPackage, int userId) {
    checkBucketQuery(packageName, callingPackage, "min standby bucket");
    return packageName == null ? STANDBY_BUCKET_NEVER : STANDBY_BUCKET_EXEMPTED;
  }

  /** The buckets of the packages of the history: none. */
  public ParceledListSlice getAppStandbyBuckets(String callingPackage, int userId) {
    if (!hasQueryPermission(callingPackage)) {
      throw new SecurityException("Don't have permission to query app standby bucket");
    }
    return ParceledListSlice.emptyList();
  }

  public void setAppStandbyBucket(String packageName, int bucket, int userId) {
    enforce("android.permission.CHANGE_APP_IDLE_STATE");
  }

  public void setAppStandbyBuckets(ParceledListSlice appBuckets, int userId) {
    enforce("android.permission.CHANGE_APP_IDLE_STATE");
  }

  // Reports: checked, then dropped.

  public void reportChooserSelection(String packageName, int userId, String contentType, String[] annotations,
      String action) {
    if (packageName == null) throw new IllegalArgumentException("Package selection must not be null.");
    if (contentType == null || contentType.isBlank() || action == null || action.isBlank()) return;
    if (!canReportUsageStats()) {
      throw new SecurityException("Only the system or holders of the REPORT_USAGE_STATS"
          + " permission are allowed to call reportChooserSelection");
    }
  }

  public void reportUserInteraction(String packageName, int userId) {
    if (!canReportUsageStats()) {
      throw new SecurityException("Only the system or holders of the REPORT_USAGE_STATS"
          + " permission are allowed to call reportUserInteraction");
    }
    if (packages.getPackageUid(packageName, 0, userId) < 0) {
      throw new IllegalArgumentException("Package " + packageName + " does not exist!");
    }
  }

  public void reportUsageStart(IBinder activity, String token, String callingPackage) {
    reportPastUsageStart(activity, token, 0, callingPackage);
  }

  public void reportPastUsageStart(IBinder activity, String token, long timeAgoMs, String callingPackage) {
    synchronized (usageReporters) {
      if (!usageReporters.computeIfAbsent(activity.hashCode(), k -> new HashSet<>()).add(token)) {
        throw new IllegalArgumentException(token + " for " + callingPackage
            + " is already reported as started for this activity");
      }
    }
  }

  public void reportUsageStop(IBinder activity, String token, String callingPackage) {
    synchronized (usageReporters) {
      Set<String> tokens = usageReporters.get(activity.hashCode());
      if (tokens == null) {
        throw new IllegalArgumentException("Unknown reporter trying to stop token " + token + " for " + callingPackage);
      }
      if (!tokens.remove(token)) {
        throw new IllegalArgumentException(token + " for " + callingPackage
            + " is already reported as stopped for this activity");
      }
    }
  }

  public int getUsageSource() {
    if (!holds("android.permission.OBSERVE_APP_USAGE")) {
      throw new SecurityException("Caller doesn't have OBSERVE_APP_USAGE permission");
    }
    return USAGE_SOURCE_TASK_ROOT_ACTIVITY;
  }

  public void forceUsageSourceSettingRead() {}
}
