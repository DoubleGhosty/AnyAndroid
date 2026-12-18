package aa.host.services;

import aa.host.Reflect;
import android.content.Intent;

/**
 * Broadcasts the system sends on its own (android-17.0.0_r1):
 *
 * <ul>
 *   <li>ACTION_BATTERY_CHANGED, sticky, as BatteryService.sendBatteryChangedIntentLocked builds it,
 *       from the host's power supply (Windows' GetSystemPowerStatus): level, plugged on mains,
 *       charging, full, low (config_lowBatteryWarningLevel of framework-res). A PC without
 *       battery reports none present, plugged on mains, level 100. Voltage, temperature, current
 *       and cycle count are unknown (0). Sent at start, then whenever the state changes;
 *   <li>ACTION_TIME_TICK on every minute, as AlarmManagerService schedules it, with its flags
 *       (registered receivers only, foreground);
 *   <li>ACTION_LOCKED_BOOT_COMPLETED then ACTION_BOOT_COMPLETED, as UserController.finishUserBoot and
 *       finishUserUnlockedCompleted send them: ordered, to the holders of RECEIVE_BOOT_COMPLETED,
 *       with EXTRA_USER_HANDLE and FLAG_RECEIVER_NO_ABORT | FLAG_RECEIVER_OFFLOAD |
 *       FLAG_RECEIVER_INCLUDE_BACKGROUND (manifest receivers of an application targeting Android 8
 *       or later get them), once the application's process has attached.
 * </ul>
 *
 * Not sent yet: TIME_SET, TIMEZONE_CHANGED, LOCALE_CHANGED, SCREEN_ON/OFF, USER_UNLOCKED.
 */
public final class SystemBroadcasts {
  private static final int FLAG_RECEIVER_REGISTERED_ONLY = 0x40000000;
  private static final int FLAG_RECEIVER_REPLACE_PENDING = 0x20000000;
  private static final int FLAG_RECEIVER_FOREGROUND = 0x10000000;
  private static final int FLAG_RECEIVER_VISIBLE_TO_INSTANT_APPS = 0x00200000;
  private static final int FLAG_RECEIVER_NO_ABORT = 0x08000000;
  private static final int FLAG_RECEIVER_OFFLOAD = 0x80000000;
  private static final int FLAG_RECEIVER_INCLUDE_BACKGROUND = 0x01000000;
  /** BatteryManager constants. */
  private static final int STATUS_UNKNOWN = 1, STATUS_CHARGING = 2, STATUS_DISCHARGING = 3,
      STATUS_NOT_CHARGING = 4, STATUS_FULL = 5;
  private static final int HEALTH_UNKNOWN = 1, HEALTH_GOOD = 2;
  private static final int PLUGGED_AC = 1;
  private static final int CHARGING_POLICY_DEFAULT = 1;
  private static final int CAPACITY_LEVEL_UNKNOWN = -1;
  private static final int BATTERY_SCALE = 100;

  private static native int[] nativePowerStatus();

  /** The battery state last sent: plugged, low (for the job constraints, BatteryController). */
  static volatile boolean sPlugged = true, sLow = false;
  /** Whether the battery charges now (BatteryManager.BATTERY_STATUS_CHARGING). */
  static volatile boolean sCharging = false;
  /** The last level (0-100), status (BatteryManager.BATTERY_STATUS_*) and presence sent. */
  static volatile int sLevel = 100, sStatus = 1;
  static volatile boolean sPresent = false;
  /** Called when that state changes (JobSchedulerService re-evaluates its jobs). */
  static volatile Runnable onBatteryChanged;

  private final ActivityService activity;
  private int sequence;
  private String lastState;

  SystemBroadcasts(ActivityService activity) {
    this.activity = activity;
  }

  /** LOCKED_BOOT_COMPLETED, then BOOT_COMPLETED, for user 0 (see the class comment). */
  static void sendBootCompleted(ActivityService activity) {
    for (String action : new String[] {"android.intent.action.LOCKED_BOOT_COMPLETED", "android.intent.action.BOOT_COMPLETED"}) {
      Intent boot = new Intent(action);
      boot.putExtra("android.intent.extra.user_handle", 0);
      boot.addFlags(FLAG_RECEIVER_NO_ABORT | FLAG_RECEIVER_OFFLOAD | FLAG_RECEIVER_INCLUDE_BACKGROUND);
      activity.sendOrderedSystemBroadcast(boot, new String[] {"android.permission.RECEIVE_BOOT_COMPLETED"});
    }
  }

  /** The first battery state, then the minute ticks (each also checks the battery). */
  public static void start(ActivityService activity) {
    SystemBroadcasts b = new SystemBroadcasts(activity);
    b.sendBatteryChanged();
    Thread ticks = new Thread(b::tickLoop, "TimeTick");
    ticks.setDaemon(true);
    ticks.start();
  }

  private void tickLoop() {
    while (true) {
      long now = System.currentTimeMillis();
      long next = now + (60000 - now % 60000);
      try {
        Thread.sleep(next - now);
      } catch (InterruptedException e) {
        return;
      }
      Intent tick = new Intent("android.intent.action.TIME_TICK");
      tick.addFlags(FLAG_RECEIVER_REGISTERED_ONLY | FLAG_RECEIVER_FOREGROUND | FLAG_RECEIVER_VISIBLE_TO_INSTANT_APPS);
      activity.sendSystemBroadcast(tick);
      sendBatteryChanged();
    }
  }

  private static int systemInteger(String name, int def) {
    try {
      Object res = Reflect.callStatic(Reflect.type("android.content.res.Resources"), "getSystem");
      int id = (Integer) Reflect.call(res, "getIdentifier", name, "integer", "android");
      return id == 0 ? def : (Integer) Reflect.call(res, "getInteger", id);
    } catch (RuntimeException e) {
      return def;
    }
  }

  private static int systemDrawable(String name) {
    Object res = Reflect.callStatic(Reflect.type("android.content.res.Resources"), "getSystem");
    return (Integer) Reflect.call(res, "getIdentifier", name, "drawable", "android");
  }

  /** BatteryService.sendBatteryChangedIntentLocked, when the state changed. */
  private synchronized void sendBatteryChanged() {
    int[] power = nativePowerStatus();
    int ac = power[0], flag = power[1], percent = power[2];
    boolean present = flag != 128 && flag != 255 && percent <= 100;
    boolean plugged = !present || ac == 1;
    int level = present ? percent : 100;
    int status;
    if (!present) {
      status = STATUS_UNKNOWN;
    } else if ((flag & 8) != 0) {
      status = STATUS_CHARGING;
    } else if (plugged) {
      status = level >= 100 ? STATUS_FULL : STATUS_NOT_CHARGING;
    } else {
      status = STATUS_DISCHARGING;
    }
    boolean low = present && !plugged && level <= systemInteger("config_lowBatteryWarningLevel", 20);
    String state = present + "/" + plugged + "/" + level + "/" + status + "/" + low;
    if (state.equals(lastState)) return;
    lastState = state;
    sPlugged = plugged;
    sCharging = status == STATUS_CHARGING;
    sLevel = level;
    sStatus = status;
    sPresent = present;
    sLow = low;
    Runnable changed = onBatteryChanged;
    if (changed != null) changed.run();
    // getIconLocked: the charging icon while charging, or plugged and full.
    boolean chargeIcon = status == STATUS_CHARGING || (plugged && level >= 100 && present);
    Intent intent = new Intent("android.intent.action.BATTERY_CHANGED");
    intent.addFlags(FLAG_RECEIVER_REGISTERED_ONLY | FLAG_RECEIVER_REPLACE_PENDING);
    intent.putExtra("seq", ++sequence);
    intent.putExtra("status", status);
    intent.putExtra("health", present ? HEALTH_GOOD : HEALTH_UNKNOWN);
    intent.putExtra("present", present);
    intent.putExtra("level", level);
    intent.putExtra("battery_low", low);
    intent.putExtra("scale", BATTERY_SCALE);
    intent.putExtra("icon-small", systemDrawable(chargeIcon ? "stat_sys_battery_charge" : "stat_sys_battery"));
    intent.putExtra("plugged", plugged ? PLUGGED_AC : 0);
    intent.putExtra("voltage", 0);
    intent.putExtra("temperature", 0);
    intent.putExtra("technology", present ? "Li-ion" : "");
    intent.putExtra("invalid_charger", 0);
    intent.putExtra("max_charging_current", 0);
    intent.putExtra("max_charging_voltage", 0);
    intent.putExtra("charge_counter", 0);
    intent.putExtra("android.os.extra.CYCLE_COUNT", 0);
    intent.putExtra("android.os.extra.CHARGING_STATUS", CHARGING_POLICY_DEFAULT);
    intent.putExtra("android.os.extra.CAPACITY_LEVEL", CAPACITY_LEVEL_UNKNOWN);
    activity.sendStickySystemBroadcast(intent);
  }
}
