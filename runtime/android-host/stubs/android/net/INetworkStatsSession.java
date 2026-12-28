package android.net;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface INetworkStatsSession {
  abstract class Stub extends android.os.Binder implements INetworkStatsSession {
    public Stub() {}
  }

  NetworkStats getDeviceSummaryForNetwork(NetworkTemplate template, long start, long end);

  NetworkStats getSummaryForNetwork(NetworkTemplate template, long start, long end);

  NetworkStatsHistory getHistoryForNetwork(NetworkTemplate template, int fields);

  NetworkStatsHistory getHistoryIntervalForNetwork(NetworkTemplate template, int fields, long start, long end);

  NetworkStats getSummaryForAllUid(NetworkTemplate template, long start, long end, boolean includeTags);

  NetworkStats getTaggedSummaryForAllUid(NetworkTemplate template, long start, long end);

  NetworkStatsHistory getHistoryForUid(NetworkTemplate template, int uid, int set, int tag, int fields);

  NetworkStatsHistory getHistoryIntervalForUid(NetworkTemplate template, int uid, int set, int tag, int fields,
      long start, long end);

  int[] getRelevantUids();

  void close();
}
