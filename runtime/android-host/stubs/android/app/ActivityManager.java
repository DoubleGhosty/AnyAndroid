package android.app;

public class ActivityManager {
  public static class TaskDescription {}

  public static class RunningTaskInfo {}

  public static class RecentTaskInfo {}

  public static class RunningAppProcessInfo {
    public static final int IMPORTANCE_FOREGROUND = 100;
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
