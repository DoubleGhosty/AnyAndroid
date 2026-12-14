package android.app;

public class ActivityManager {
  public static class TaskDescription {}

  public static class RunningTaskInfo {}

  public static class RecentTaskInfo {}

  public static class MemoryInfo {
    public long advertisedMem;
    public long availMem;
    public long totalMem;
    public long threshold;
    public boolean lowMemory;
    public long hiddenAppThreshold;
    public long secondaryServerThreshold;
    public long visibleAppThreshold;
    public long foregroundAppThreshold;
  }

  public static class RunningServiceInfo {
    public android.content.ComponentName service;
    public int pid;
    public int uid;
    public String process;
    public boolean foreground;
    public long activeSince;
    public boolean started;
    public int clientCount;
    public long lastActivityTime;
    public int flags;
  }

  public static class RunningAppProcessInfo {
    public static final int IMPORTANCE_FOREGROUND = 100;
    public String processName;
    public String[] pkgList;

    public RunningAppProcessInfo() {}

    public RunningAppProcessInfo(String processName, int pid, String[] pkgList) {}

    public int pid;
    public int uid;
    public int importance;
    public int importanceReasonCode;
    public int lastTrimLevel;
    public int lru;
  }

  public static final class PendingIntentInfo {
    public PendingIntentInfo(String creatorPackage, int creatorUid, boolean immutable, int intentSenderType) {}

    public String getCreatorPackage() {
      throw new RuntimeException("stub");
    }

    public int getCreatorUid() {
      throw new RuntimeException("stub");
    }

    public boolean isImmutable() {
      throw new RuntimeException("stub");
    }

    public int getIntentSenderType() {
      throw new RuntimeException("stub");
    }
  }
}
