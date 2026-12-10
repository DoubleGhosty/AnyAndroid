package aa.host.services;

import android.net.connectivity.android.net.netstats.StatsResult;
import android.net.connectivity.android.net.netstats.TrafficStatsRateLimitCacheConfig;
import android.os.Binder;

/**
 * The "netstats" service: NetworkStatsService (packages/modules/Connectivity, android-17.0.0_r1)
 * for TrafficStats and NetworkStatsManager.
 *
 * <p>On a phone it reads what netd's eBPF program counts per UID and per interface. Here the
 * counts come from the bridge's sockets (libcore_net.cpp: the process's internet traffic,
 * loopback never counted, payload bytes, packets estimated): they are the UID's, and the device
 * total, since the process is the only one. No interface is known (the connectivity service has
 * no network), so interface statistics are null (TrafficStats.UNSUPPORTED) and there is no
 * mobile interface. A UID other than the caller's gets null, as in getUidStats, unless the
 * caller is the system. Not done: sessions (NetworkStatsManager.querySummary and history),
 * usage callbacks, providers, persisted history.
 */
public final class NetworkStatsService extends android.net.INetworkStatsService.Stub {
  private static final int SYSTEM_UID = 1000;

  /** rxBytes, rxPackets, txBytes, txPackets of the process's internet sockets. */
  private static native long[] nativeTrafficCounters();

  private static StatsResult counters() {
    long[] c = nativeTrafficCounters();
    return new StatsResult(c[0], c[1], c[2], c[3]);
  }

  /** getUidStats: the caller's own UID (or any for the system); the process is the only app. */
  @Override
  public StatsResult getUidStats(int uid) {
    int callingUid = Binder.getCallingUid();
    if (callingUid != SYSTEM_UID && callingUid != uid) return null;
    if (uid != android.os.Process.myUid()) return new StatsResult(0, 0, 0, 0);
    return counters();
  }

  /** getTotalStats: all the device's traffic, which is the process's here. */
  @Override
  public StatsResult getTotalStats() {
    return counters();
  }

  /** getIfaceStats: no interface is known to the device. */
  @Override
  public StatsResult getIfaceStats(String iface) {
    java.util.Objects.requireNonNull(iface);
    return null;
  }

  /** getRateLimitCacheConfig: the client-side cache off (fresh counts on every call). */
  @Override
  public TrafficStatsRateLimitCacheConfig getRateLimitCacheConfig() {
    return new TrafficStatsRateLimitCacheConfig.Builder().setIsCacheEnabled(false).setExpiryDurationMs(0)
        .setMaxEntries(0).build();
  }

  @Override
  public String[] getMobileIfaces() {
    return new String[0];
  }

  /** incrementOperationCount: the checks of NetworkStatsService; operations are not kept. */
  @Override
  public void incrementOperationCount(int uid, int tag, int operationCount) {
    if (Binder.getCallingUid() != uid && Binder.getCallingUid() != SYSTEM_UID) {
      throw new SecurityException("NetworkStats: Neither user " + Binder.getCallingUid()
          + " nor current process has android.permission.UPDATE_DEVICE_STATS.");
    }
    if (operationCount < 0) throw new IllegalArgumentException("operation count can only be incremented");
    if (tag == 0) throw new IllegalArgumentException("operation count must have specific tag");
  }

  @Override
  public void forceUpdate() {}

  @Override
  public void noteUidForeground(int uid, boolean uidForeground) {}

  @Override
  public void advisePersistThreshold(long thresholdBytes) {}
}
