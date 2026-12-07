package aa.host.services;

import android.app.AlarmManager;
import android.app.IAlarmListener;
import android.app.IAlarmManager;
import android.app.PendingIntent;
import android.app.compat.CompatChanges;
import android.os.Binder;
import android.os.SystemClock;
import android.os.WorkSource;
import java.util.ArrayList;
import java.util.List;

/**
 * The "alarm" service: the bookkeeping of com.android.server.alarm.AlarmManagerService of
 * android-17.0.0_r1 (set, remove, removeAll, the next alarm clock, the exact alarm checks).
 *
 * <p>What is reproduced: the checks of set (package of the caller, repeating listener alarms,
 * a PendingIntent or a listener but not both, alarm type, negative time, interval clamped to
 * [1 min, 365 days]); an alarm replaces the earlier one with the same PendingIntent or listener
 * (setImplLocked, Alarm.matches); RTC times are converted to elapsed time (convertToElapsed);
 * the next alarm clock is that of the earliest alarm carrying an AlarmClockInfo
 * (updateNextAlarmClockLocked); canScheduleExactAlarms follows the compatibility changes of the
 * application's target SDK.
 *
 * <p>Not done yet: <b>alarms are not delivered</b>. The activity service creates the intent
 * senders (PendingIntentController) but cannot send them yet (IIntentSender.send, starting a
 * service, broadcasts); a warning is written when an alarm is set. Canceling a pending intent
 * removes its alarms. No device idle mode, no batching nor app standby
 * quotas, no wake-ups (an alarm in AnyAndroid would only fire while the application runs).
 */
public final class AlarmService extends IAlarmManager.Stub {
  /** AlarmManager.RTC_WAKEUP, RTC, ELAPSED_REALTIME_WAKEUP, ELAPSED_REALTIME. */
  private static final int RTC_WAKEUP = 0;
  private static final int RTC = 1;
  private static final int ELAPSED_REALTIME = 3;
  /** AlarmManagerService.Constants: DEFAULT_MIN_INTERVAL, DEFAULT_MAX_INTERVAL. */
  private static final long MIN_INTERVAL = 60 * 1000L;
  private static final long MAX_INTERVAL = 365 * 24 * 60 * 60 * 1000L;
  /** Constants.DEFAULT_PRIORITY_ALARM_DELAY. */
  private static final long PRIORITY_ALARM_DELAY = 60_000L;
  /** AlarmManager.REQUIRE_EXACT_ALARM_PERMISSION, ENABLE_USE_EXACT_ALARM, SCHEDULE_EXACT_ALARM_DENIED_BY_DEFAULT. */
  private static final long REQUIRE_EXACT_ALARM_PERMISSION = 171306433L;
  private static final long ENABLE_USE_EXACT_ALARM = 218533173L;
  private static final long SCHEDULE_EXACT_ALARM_DENIED_BY_DEFAULT = 226439802L;
  /** PackageManager.PERMISSION_GRANTED. */
  private static final int PERMISSION_GRANTED = 0;

  /** One alarm, as com.android.server.alarm.Alarm keeps what is used here. */
  static final class Alarm {
    final int type;
    final long whenElapsed;
    final long interval;
    final PendingIntent operation;
    final IAlarmListener listener;
    final String listenerTag;
    final AlarmManager.AlarmClockInfo alarmClock;
    final String sourcePackage;
    final int uid;

    Alarm(int type, long whenElapsed, long interval, PendingIntent operation, IAlarmListener listener,
        String listenerTag, AlarmManager.AlarmClockInfo alarmClock, String sourcePackage, int uid) {
      this.type = type;
      this.whenElapsed = whenElapsed;
      this.interval = interval;
      this.operation = operation;
      this.listener = listener;
      this.listenerTag = listenerTag;
      this.alarmClock = alarmClock;
      this.sourcePackage = sourcePackage;
      this.uid = uid;
    }

    /** Alarm.matches(PendingIntent, IAlarmListener). */
    boolean matches(PendingIntent pi, IAlarmListener rec) {
      return operation != null ? operation.equals(pi) : rec != null && listener.asBinder().equals(rec.asBinder());
    }
  }

  private final PackageService packages;
  /** Sorted by elapsed trigger time, as the AlarmStore. */
  private final List<Alarm> alarms = new ArrayList<>();
  private boolean warned;

  public AlarmService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  @Override
  public void set(String callingPackage, int type, long triggerAtTime, long windowLength, long interval, int flags,
      PendingIntent operation, IAlarmListener directReceiver, String listenerTag, WorkSource workSource,
      AlarmManager.AlarmClockInfo alarmClock) {
    int callingUid = Binder.getCallingUid();
    if (packages.getPackageUid(callingPackage, 0, 0) != callingUid) {
      throw new SecurityException("Package " + callingPackage + " does not belong to the calling uid " + callingUid);
    }
    if (interval != 0 && directReceiver != null) {
      throw new IllegalArgumentException("Repeating alarms cannot use AlarmReceivers");
    }
    if (workSource != null) {
      throw new SecurityException("AlarmManager.set: Neither user " + callingUid
          + " nor current process has android.permission.UPDATE_DEVICE_STATS.");
    }
    // AlarmManagerService.setImpl.
    if ((operation == null && directReceiver == null) || (operation != null && directReceiver != null)) {
      warn("Alarms must either supply a PendingIntent or an AlarmReceiver");
      return;
    }
    if (interval > 0 && interval < MIN_INTERVAL) {
      interval = MIN_INTERVAL;
    } else if (interval > MAX_INTERVAL) {
      interval = MAX_INTERVAL;
    }
    if (type < RTC_WAKEUP || type > ELAPSED_REALTIME) {
      throw new IllegalArgumentException("Invalid alarm type " + type);
    }
    if (triggerAtTime < 0) {
      triggerAtTime = 0;
    }
    long whenElapsed = triggerAtTime;
    if (type == RTC_WAKEUP || type == RTC) {
      whenElapsed -= System.currentTimeMillis() - SystemClock.elapsedRealtime();
    }
    Alarm a = new Alarm(type, whenElapsed, interval, operation, directReceiver, listenerTag, alarmClock,
        callingPackage, callingUid);
    synchronized (alarms) {
      removeLocked(operation, directReceiver);
      int at = 0;
      while (at < alarms.size() && alarms.get(at).whenElapsed <= whenElapsed) at++;
      alarms.add(at, a);
    }
    if (!warned) {
      warned = true;
      warn("[AnyAndroid] alarme enregistrée mais jamais livrée : PendingIntent.send et les diffusions "
          + "ne sont pas encore disponibles");
    }
  }

  @Override
  public boolean canScheduleExactAlarms(String packageName) {
    int callingUid = Binder.getCallingUid();
    if (packages.getPackageUid(packageName, 0, 0) != callingUid) {
      throw new SecurityException("Uid " + callingUid + " cannot query canScheduleExactAlarms for package " + packageName);
    }
    if (!CompatChanges.isChangeEnabled(REQUIRE_EXACT_ALARM_PERMISSION)) {
      return true;
    }
    return hasScheduleExactAlarmInternal(packageName) || hasUseExactAlarmInternal(packageName);
  }

  @Override
  public boolean hasScheduleExactAlarm(String packageName, int userId) {
    int callingUid = Binder.getCallingUid();
    if (userId != 0) {
      throw new SecurityException("hasScheduleExactAlarm: Neither user " + callingUid
          + " nor current process has android.permission.INTERACT_ACROSS_USERS_FULL.");
    }
    int uid = packages.getPackageUid(packageName, 0, userId);
    if (callingUid != uid) {
      throw new SecurityException("Uid " + callingUid + " cannot query hasScheduleExactAlarm for package " + packageName);
    }
    return uid > 0 && hasScheduleExactAlarmInternal(packageName);
  }

  /**
   * AlarmManagerService.hasScheduleExactAlarmInternal: only an application requesting
   * SCHEDULE_EXACT_ALARM is a candidate. Where the permission is denied by default (target SDK
   * 33 and above) it needs the user's grant, which AnyAndroid has no screen for: false. Before,
   * the app op keeps its default mode: true.
   */
  private boolean hasScheduleExactAlarmInternal(String packageName) {
    if (packages.checkPermission("android.permission.SCHEDULE_EXACT_ALARM", packageName, 0) != PERMISSION_GRANTED) {
      return false;
    }
    if (!CompatChanges.isChangeEnabled(REQUIRE_EXACT_ALARM_PERMISSION)) {
      return false;
    }
    return !CompatChanges.isChangeEnabled(SCHEDULE_EXACT_ALARM_DENIED_BY_DEFAULT);
  }

  /** AlarmManagerService.hasUseExactAlarmInternal: USE_EXACT_ALARM is a normal permission. */
  private boolean hasUseExactAlarmInternal(String packageName) {
    return CompatChanges.isChangeEnabled(ENABLE_USE_EXACT_ALARM)
        && packages.checkPermission("android.permission.USE_EXACT_ALARM", packageName, 0) == PERMISSION_GRANTED;
  }

  @Override
  public void remove(PendingIntent operation, IAlarmListener listener) {
    if (operation == null && listener == null) {
      warn("remove() with no intent or listener");
      return;
    }
    synchronized (alarms) {
      removeLocked(operation, listener);
    }
  }

  /**
   * AlarmManagerInternal.remove: the activity service canceled this pending intent
   * (PendingIntentController.makeIntentSenderCanceled), so its alarms go with it.
   */
  void removeForCanceledIntentSender(PendingIntent operation) {
    synchronized (alarms) {
      removeLocked(operation, null);
    }
  }

  private void removeLocked(PendingIntent operation, IAlarmListener listener) {
    if (operation == null && listener == null) return;
    alarms.removeIf(a -> a.matches(operation, listener));
  }

  @Override
  public void removeAll(String callingPackage) {
    int callingUid = Binder.getCallingUid();
    if (callingUid != packages.getPackageUid(callingPackage, 0, 0)) {
      throw new SecurityException("Package " + callingPackage + " does not belong to the calling uid " + callingUid);
    }
    synchronized (alarms) {
      alarms.removeIf(a -> callingPackage.equals(a.sourcePackage) && a.uid == callingUid);
    }
  }

  /** No device idle mode: nothing wakes the device from idle. */
  @Override
  public long getNextWakeFromIdleTime() {
    return Long.MAX_VALUE;
  }

  /** updateNextAlarmClockLocked: the earliest alarm carrying an AlarmClockInfo. */
  @Override
  public AlarmManager.AlarmClockInfo getNextAlarmClock(int userId) {
    if (userId == -2) {
      userId = 0; // UserHandle.USER_CURRENT
    }
    if (userId != 0) {
      throw new SecurityException("getNextAlarmClock: Neither user " + Binder.getCallingUid()
          + " nor current process has android.permission.INTERACT_ACROSS_USERS.");
    }
    synchronized (alarms) {
      for (Alarm a : alarms) {
        if (a.alarmClock != null) return a.alarmClock;
      }
    }
    return null;
  }

  @Override
  public long getPrioritizedAlarmDelay() {
    return PRIORITY_ALARM_DELAY;
  }

  /** Slog.w of AlarmManagerService, on stderr like the other host services. */
  private static void warn(String message) {
    System.err.println("W/AlarmManager: " + message);
  }
}
