package aa.host.services;

import aa.host.Reflect;
import android.net.INetworkStatsSession;
import android.net.NetworkStats;
import android.net.NetworkStatsHistory;
import android.net.NetworkTemplate;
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
 * caller is the system. No traffic is
 * recorded over time, so the sessions (NetworkStatsManager.querySummary and history) answer from
 * an empty collection, with its access checks. Not done: the recording, usage callbacks, providers.
 */
public final class NetworkStatsService extends android.net.INetworkStatsService.Stub {
  private static final int SYSTEM_UID = 1000;

  private final PackageService packages;
  private final AppOpsService appOps;

  public NetworkStatsService(PackageService packages, AppOpsService appOps) {
    this.packages = packages;
    this.appOps = appOps;
  }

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

  // --- Sessions ------------------------------------------------------------------------------------

  private boolean holds(String permission, int uid) {
    return uid == 0 || uid == SYSTEM_UID || packages.checkUidPermission(permission, uid) == 0;
  }

  /**
   * NetworkStatsAccess.checkAccessLevel: DEVICE (3) for the system and the network stack,
   * DEVICESUMMARY (2) with the usage access, DEFAULT (0), its own uid, for the others. There is no
   * carrier-privileged application, device owner or profile owner.
   */
  private int accessLevel(int uid, String callingPackage) {
    if (uid == SYSTEM_UID || holds("android.permission.NETWORK_STACK", uid)
        || holds("android.permission.MAINLINE_NETWORK_STACK", uid)) {
      return 3;
    }
    if (callingPackage != null) {
      int mode = appOps.noteMode(43, uid, callingPackage);  // OP_GET_USAGE_STATS
      if (mode == 0 || mode == 3 && holds("android.permission.PACKAGE_USAGE_STATS", uid)) return 2;
    }
    return holds("android.permission.READ_NETWORK_USAGE_HISTORY", uid) ? 2 : 0;
  }

  @Override
  public INetworkStatsSession openSessionForUsageStats(int flags, String callingPackage) {
    java.util.Objects.requireNonNull(callingPackage);
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != SYSTEM_UID && packages.getPackageUid(callingPackage, 0, 0) != uid) {
      throw new SecurityException(callingPackage + " does not belong to uid " + uid);
    }
    return new Session(callingPackage, uid, accessLevel(uid, callingPackage));
  }

  /** The session of openSessionInternal, on a NetworkStatsCollection in which nothing was recorded. */
  private final class Session extends INetworkStatsSession.Stub {
    private static final int UID_ALL = -1, SET_ALL = -1, TAG_NONE = 0, FIELD_ALL = 0xffffffff;
    private static final int MATCH_TEST = 11;

    private final String callingPackage;
    private final int callingUid, level;
    private final Object collection =
        Reflect.newInstance(Reflect.type("android.net.NetworkStatsCollection"), 3600000L, false, false);

    Session(String callingPackage, int callingUid, int level) {
      this.callingPackage = callingPackage;
      this.callingUid = callingUid;
      this.level = level;
    }

    /** enforceTemplatePermissions: naming a Wi-Fi network would tell where the user was. */
    private void enforce(NetworkTemplate template) {
      if (((java.util.Set<?>) Reflect.call(template, "getWifiNetworkKeys")).isEmpty()
          || (Integer) Reflect.call(template, "getMatchRule") == MATCH_TEST
          || holds("android.permission.ACCESS_FINE_LOCATION", Binder.getCallingUid())) {
        return;
      }
      throw new SecurityException("Access fine location is required when querying with wifi network keys, make sure the app "
          + "has the necessarypermissions and the location toggle is on.");
    }

    /** NetworkStatsCollection.getHistory, which refuses the uids the level does not reach. */
    private NetworkStatsHistory history(NetworkTemplate template, int uid, int set, int tag, int fields, long start, long end) {
      return (NetworkStatsHistory) checked(() -> Reflect.call(collection, "getHistory", template, null, uid, set, tag, fields,
          start, end, level, callingUid));
    }

    private NetworkStats summary(NetworkTemplate template, long start, long end) {
      return (NetworkStats) checked(() -> Reflect.call(collection, "getSummary", template, start, end, level, callingUid));
    }

    @Override
    public int[] getRelevantUids() {
      return (int[]) Reflect.call(collection, "getRelevantUids", level);
    }

    /** internalGetSummaryForNetwork: one entry, the total of the network's history. */
    private NetworkStats networkSummary(NetworkTemplate template, long start, long end) {
      enforce(template);
      history(template, UID_ALL, SET_ALL, TAG_NONE, FIELD_ALL, Long.MIN_VALUE, Long.MAX_VALUE);
      Object stats = Reflect.newInstance(Reflect.type("android.net.NetworkStats"), end - start, 1);
      Object entry = Reflect.newInstance(Reflect.type("android.net.NetworkStats$Entry"), null, UID_ALL, SET_ALL, TAG_NONE,
          -1, -1, -1, 0L, 0L, 0L, 0L, 0L);  // IFACE_ALL, METERED_ALL, ROAMING_ALL, DEFAULT_NETWORK_ALL
      Reflect.call(stats, "insertEntry", entry);
      return (NetworkStats) stats;
    }

    @Override
    public NetworkStats getDeviceSummaryForNetwork(NetworkTemplate template, long start, long end) {
      return networkSummary(template, start, end);
    }

    @Override
    public NetworkStats getSummaryForNetwork(NetworkTemplate template, long start, long end) {
      return networkSummary(template, start, end);
    }

    @Override
    public NetworkStatsHistory getHistoryForNetwork(NetworkTemplate template, int fields) {
      return getHistoryIntervalForNetwork(template, fields, Long.MIN_VALUE, Long.MAX_VALUE);
    }

    @Override
    public NetworkStatsHistory getHistoryIntervalForNetwork(NetworkTemplate template, int fields, long start, long end) {
      enforce(template);
      return history(template, UID_ALL, SET_ALL, TAG_NONE, fields, start, end);
    }

    @Override
    public NetworkStats getSummaryForAllUid(NetworkTemplate template, long start, long end, boolean includeTags) {
      enforce(template);
      return summary(template, start, end);
    }

    @Override
    public NetworkStats getTaggedSummaryForAllUid(NetworkTemplate template, long start, long end) {
      enforce(template);
      return summary(template, start, end);
    }

    @Override
    public NetworkStatsHistory getHistoryForUid(NetworkTemplate template, int uid, int set, int tag, int fields) {
      enforce(template);
      return history(template, uid, set, tag, fields, Long.MIN_VALUE, Long.MAX_VALUE);
    }

    @Override
    public NetworkStatsHistory getHistoryIntervalForUid(NetworkTemplate template, int uid, int set, int tag, int fields,
        long start, long end) {
      enforce(template);
      if (tag != TAG_NONE && uid != Binder.getCallingUid()) {
        throw new SecurityException("Calling package " + callingPackage
            + " cannot access tag information from a different uid");
      }
      return history(template, uid, set, tag, fields, start, end);
    }

    @Override
    public void close() {}
  }

  /** A reflective call whose SecurityException is the caller's. */
  private static Object checked(java.util.function.Supplier<Object> call) {
    try {
      return call.get();
    } catch (RuntimeException e) {
      for (Throwable t = e; t != null; t = t.getCause()) if (t instanceof SecurityException) throw (SecurityException) t;
      throw e;
    }
  }
}
