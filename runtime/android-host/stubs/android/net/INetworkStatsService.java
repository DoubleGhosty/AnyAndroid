package android.net;

import android.net.connectivity.android.net.netstats.StatsResult;
import android.net.connectivity.android.net.netstats.TrafficStatsRateLimitCacheConfig;

public interface INetworkStatsService {
  abstract class Stub extends android.os.Binder implements INetworkStatsService {
    public Stub() {}
  }

  StatsResult getUidStats(int uid);

  StatsResult getTotalStats();

  StatsResult getIfaceStats(String iface);

  TrafficStatsRateLimitCacheConfig getRateLimitCacheConfig();

  String[] getMobileIfaces();

  void incrementOperationCount(int uid, int tag, int operationCount);

  void forceUpdate();

  void noteUidForeground(int uid, boolean uidForeground);

  void advisePersistThreshold(long thresholdBytes);

  INetworkStatsSession openSessionForUsageStats(int flags, String callingPackage);
}
