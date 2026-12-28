package aa.host.services;

import android.os.Binder;
import java.util.ArrayList;
import java.util.List;

/**
 * The "batterystats" service (BatteryStatsService) of a process whose battery history is not
 * collected: each BatteryUsageStatsQuery gets an empty BatteryUsageStats (no consumer, no power
 * model), from the start of the process to now; the remaining discharge and charge times are
 * unknown (-1, as computeBatteryTimeRemaining reports without enough history). isCharging
 * follows the host's power supply, as ACTION_BATTERY_CHANGED does (SystemBroadcasts). Queries
 * need BATTERY_STATS (@EnforcePermission of IBatteryStats).
 */
public final class BatteryStatsService extends com.android.internal.app.IBatteryStats.Stub {
  private static final String BATTERY_STATS = "android.permission.BATTERY_STATS";
  private final PackageService packages;
  private final long startMillis = System.currentTimeMillis();

  public BatteryStatsService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  private void enforce() {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || packages.checkUidPermission(BATTERY_STATS, uid) == 0) return;
    throw new SecurityException("Access denied, requires: " + BATTERY_STATS);
  }

  public List getBatteryUsageStats(List queries) {
    enforce();
    List<Object> out = new ArrayList<>();
    if (queries == null) return out;
    long now = System.currentTimeMillis();
    for (int i = 0; i < queries.size(); i++) {
      try {
        Class<?> builderType = Class.forName("android.os.BatteryUsageStats$Builder");
        Object builder = builderType.getConstructor(String[].class).newInstance((Object) new String[0]);
        builderType.getMethod("setStatsStartTimestamp", long.class).invoke(builder, startMillis);
        builderType.getMethod("setStatsEndTimestamp", long.class).invoke(builder, now);
        out.add(builderType.getMethod("build").invoke(builder));
      } catch (ReflectiveOperationException e) {
        throw new IllegalStateException(e);
      }
    }
    return out;
  }

  public boolean isCharging() {
    return SystemBroadcasts.sCharging;
  }

  public long computeBatteryTimeRemaining() {
    return -1;
  }

  public long computeChargeTimeRemaining() {
    return -1;
  }

  public long getAwakeTimeBattery() {
    enforce();
    return 0;
  }

  /**
   * takeUidSnapshotsAsync: the health statistics of each uid; other uids than the caller's need
   * BATTERY_STATS, and the refusal goes to the receiver. Nothing is recorded for a uid here:
   * getHealthStatsForUidLocked then gives statistics without any measurement.
   */
  @Override
  public void takeUidSnapshotsAsync(int[] requestUids, android.os.ResultReceiver resultReceiver) {
    int caller = Binder.getCallingUid();
    boolean onlyCaller = true;
    for (int uid : requestUids) onlyCaller &= uid == caller;
    if (!onlyCaller && caller != 0 && caller != 1000 && packages.checkUidPermission(BATTERY_STATS, caller) != 0) {
      android.os.Bundle refused = new android.os.Bundle();
      refused.putString("exception", "Neither user " + caller + " nor current process has " + BATTERY_STATS + ".");
      aa.host.Reflect.call(resultReceiver, "send", 2, refused);  // KEY_EXCEPTION_MESSAGE, RESULT_SECURITY_EXCEPTION
      return;
    }
    SystemBackground.handler().post(() -> {
      Class<?> parceler = aa.host.Reflect.type("android.os.health.HealthStatsParceler");
      Object constants = aa.host.Reflect.getStatic(aa.host.Reflect.type("android.os.health.UidHealthStats"), "CONSTANTS");
      Object results = java.lang.reflect.Array.newInstance(parceler, requestUids.length);
      for (int i = 0; i < requestUids.length; i++) {
        java.lang.reflect.Array.set(results, i, aa.host.Reflect.newInstance(parceler,
            aa.host.Reflect.newInstance(aa.host.Reflect.type("android.os.health.HealthStatsWriter"), constants)));
      }
      android.os.Bundle data = new android.os.Bundle();
      aa.host.Reflect.call(data, "putParcelableArray", "uid_snapshots", results);  // KEY_UID_SNAPSHOTS
      aa.host.Reflect.call(resultReceiver, "send", 0, data);  // RESULT_OK
    });
  }
}
