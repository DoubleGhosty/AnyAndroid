package android.app;

import android.os.Binder;
import android.os.WorkSource;

public interface IAlarmManager {
  abstract class Stub extends Binder implements IAlarmManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}

    public static IAlarmManager asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }
  }

  void set(String callingPackage, int type, long triggerAtTime, long windowLength, long interval, int flags,
      PendingIntent operation, IAlarmListener listener, String listenerTag, WorkSource workSource,
      AlarmManager.AlarmClockInfo alarmClock);
  boolean canScheduleExactAlarms(String packageName);
  boolean hasScheduleExactAlarm(String packageName, int userId);
  void remove(PendingIntent operation, IAlarmListener listener);
  void removeAll(String packageName);
  long getNextWakeFromIdleTime();
  AlarmManager.AlarmClockInfo getNextAlarmClock(int userId);
  long getPrioritizedAlarmDelay();
}
