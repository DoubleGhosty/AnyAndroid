package android.app;

public class ActivityManager {
  public static class TaskDescription {}

  public static class RunningTaskInfo {}

  public static class RecentTaskInfo {}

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
