package aa.host.services;

import android.os.IPullAtomCallback;
import android.os.ParcelFileDescriptor;
import java.util.HashMap;
import java.util.Map;

/**
 * The "statsmanager" service (StatsManagerService of the statsd APEX) without statsd: pull atom
 * callbacks are kept as StatsManagerService keeps them for statsd, which never pulls here (no
 * metrics are collected). Configurations, data and subscriptions need DUMP and
 * PACKAGE_USAGE_STATS, as StatsManagerService.enforceDumpAndUsageStatsPermission checks; with
 * them, nothing is collected: no data, no experiment, no metadata.
 */
public final class StatsManagerService extends android.os.IStatsManagerService.Stub {
  private final PackageService packages;
  private final Map<Integer, IPullAtomCallback> pullers = new HashMap<>();

  public StatsManagerService(PackageService packages) {
    this.packages = packages;
  }

  private void enforceDumpAndUsageStats() {
    int uid = android.os.Binder.getCallingUid();
    if (uid == 0 || uid == 1000) return;
    for (String p : new String[] {"android.permission.DUMP", "android.permission.PACKAGE_USAGE_STATS"}) {
      if (packages.checkUidPermission(p, uid) != 0) {
        throw new SecurityException("UID " + uid + " does not have " + p + ".");
      }
    }
  }

  /** registerPullAtomCallback needs REGISTER_STATS_PULL_ATOM (enforceRegisterStatsPullAtomPermission). */
  public synchronized void registerPullAtomCallback(int atomTag, long coolDownMillis, long timeoutMillis,
      int[] additiveFields, IPullAtomCallback pullerCallback) {
    int uid = android.os.Binder.getCallingUid();
    if (uid != 0 && uid != 1000 && packages.checkUidPermission("android.permission.REGISTER_STATS_PULL_ATOM", uid) != 0) {
      throw new SecurityException("Need REGISTER_STATS_PULL_ATOM permission.: Neither user " + uid
          + " nor current process has android.permission.REGISTER_STATS_PULL_ATOM.");
    }
    pullers.put(atomTag, pullerCallback);
  }

  public synchronized void unregisterPullAtomCallback(int atomTag) {
    pullers.remove(atomTag);
  }

  public long[] getRegisteredExperimentIds() {
    enforceDumpAndUsageStats();
    return new long[0];
  }

  public byte[] getMetadata(String packageName) {
    enforceDumpAndUsageStats();
    return new byte[0];
  }

  public byte[] getData(long key, String packageName) {
    enforceDumpAndUsageStats();
    return new byte[0];
  }

  public void getDataFd(long key, String packageName, ParcelFileDescriptor writeFd) {
    enforceDumpAndUsageStats();
  }

  public void addConfiguration(long configId, byte[] config, String packageName) {
    enforceDumpAndUsageStats();
  }

  public void addConfigurationFd(long configId, ParcelFileDescriptor fd, String packageName) {
    enforceDumpAndUsageStats();
  }

  public void removeConfiguration(long configId, String packageName) {
    enforceDumpAndUsageStats();
  }

  public void setDataFetchOperation(long configId, android.app.PendingIntent pendingIntent, String packageName) {
    enforceDumpAndUsageStats();
  }

  public void removeDataFetchOperation(long configId, String packageName) {
    enforceDumpAndUsageStats();
  }

  public long[] setActiveConfigsChangedOperation(android.app.PendingIntent pendingIntent, String packageName) {
    enforceDumpAndUsageStats();
    return new long[0];
  }

  public void removeActiveConfigsChangedOperation(String packageName) {
    enforceDumpAndUsageStats();
  }

  public void setBroadcastSubscriber(long configId, long subscriberId, android.app.PendingIntent pendingIntent,
      String packageName) {
    enforceDumpAndUsageStats();
  }

  public void unsetBroadcastSubscriber(long configId, long subscriberId, String packageName) {
    enforceDumpAndUsageStats();
  }

  public long[] setRestrictedMetricsChangedOperation(android.app.PendingIntent pendingIntent, long configKey,
      String configPackage) {
    enforceDumpAndUsageStats();
    return new long[0];
  }

  public void removeRestrictedMetricsChangedOperation(long configKey, String configPackage) {
    enforceDumpAndUsageStats();
  }
}
