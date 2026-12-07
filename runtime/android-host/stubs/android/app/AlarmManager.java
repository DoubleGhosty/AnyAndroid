package android.app;

public class AlarmManager {
  public static final class AlarmClockInfo {
    public AlarmClockInfo(long triggerTime, PendingIntent showIntent) {}

    public long getTriggerTime() {
      throw new RuntimeException("stub");
    }
  }
}
