package aa.host.services;

import android.os.Binder;
import android.os.IBinder;
import android.os.IPowerManager;
import android.os.IWakeLockCallback;
import android.os.PowerManager;
import android.os.WorkSource;
import java.util.HashMap;
import java.util.Map;

/**
 * The "power" service: the wake locks of com.android.server.power.PowerManagerService of
 * android-17.0.0_r1, without effect on the computer (it neither sleeps nor turns its screen off
 * for AnyAndroid, so the device is always interactive).
 *
 * <p>What is reproduced: the checks of acquireWakeLock and releaseWakeLock (lock and package
 * required, PowerManager.validateWakeLockParameters, WAKE_LOCK, DEVICE_POWER for a doze lock,
 * UPDATE_DEVICE_STATS for a work source; the early screen timeout and partial sleep locks are
 * refused, their feature flags being off), a lock acquired again with the same binder updates
 * it, and isWakeLockLevelSupportedInternal (no proximity sensor).
 */
public final class PowerService extends IPowerManager.Stub {
  /** PowerManager levels and flags. */
  private static final int PARTIAL_WAKE_LOCK = 1;
  private static final int SCREEN_DIM_WAKE_LOCK = 6;
  private static final int SCREEN_BRIGHT_WAKE_LOCK = 10;
  private static final int FULL_WAKE_LOCK = 26;
  private static final int DOZE_WAKE_LOCK = 64;
  private static final int DRAW_WAKE_LOCK = 128;
  private static final int SCREEN_TIMEOUT_OVERRIDE_WAKE_LOCK = 256;
  private static final int PARTIAL_SLEEP_WAKE_LOCK = 512;
  /** PackageManager.PERMISSION_GRANTED; Process.SYSTEM_UID. */
  private static final int PERMISSION_GRANTED = 0;
  private static final int SYSTEM_UID = 1000;
  /** PowerManager.ServiceType.SCREEN_BRIGHTNESS. */
  private static final int SERVICE_SCREEN_BRIGHTNESS = 7;

  /** PowerManagerService.WakeLock, as far as it is kept. */
  static final class WakeLock {
    int flags;
    String tag;
    final String packageName;
    final int uid;

    WakeLock(int flags, String tag, String packageName, int uid) {
      this.flags = flags;
      this.tag = tag;
      this.packageName = packageName;
      this.uid = uid;
    }
  }

  private final PackageService packages;
  private final Map<IBinder, WakeLock> wakeLocks = new HashMap<>();

  public PowerService(PackageService packages) {
    this.packages = packages;
  }

  /** Context.enforceCallingOrSelfPermission for the calling application. */
  private void enforce(String permission) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == SYSTEM_UID || packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED) return;
    throw new SecurityException("Neither user " + uid + " nor current process has " + permission + ".");
  }

  @Override
  public void acquireWakeLock(IBinder lock, int flags, String tag, String packageName, WorkSource ws,
      String historyTag, int displayId, IWakeLockCallback callback) {
    if (lock == null) throw new IllegalArgumentException("lock must not be null");
    if (packageName == null) throw new IllegalArgumentException("packageName must not be null");
    PowerManager.validateWakeLockParameters(flags, tag);
    enforce("android.permission.WAKE_LOCK");
    if ((flags & DOZE_WAKE_LOCK) != 0) enforce("android.permission.DEVICE_POWER");
    if ((flags & (SCREEN_TIMEOUT_OVERRIDE_WAKE_LOCK | PARTIAL_SLEEP_WAKE_LOCK)) != 0) {
      throw new IllegalArgumentException("Acquiring an unsupported wake lock: flags=" + flags + ", tag=" + tag);
    }
    if (ws != null && !ws.isEmpty()) enforce("android.permission.UPDATE_DEVICE_STATS");
    int uid = Binder.getCallingUid();
    synchronized (wakeLocks) {
      WakeLock existing = wakeLocks.get(lock);
      if (existing != null) {
        existing.flags = flags;
        existing.tag = tag;
      } else {
        wakeLocks.put(lock, new WakeLock(flags, tag, packageName, uid));
      }
    }
  }

  @Override
  public void releaseWakeLock(IBinder lock, int flags) {
    if (lock == null) throw new IllegalArgumentException("lock must not be null");
    enforce("android.permission.WAKE_LOCK");
    if ((flags & PARTIAL_SLEEP_WAKE_LOCK) != 0) {
      throw new IllegalArgumentException("Releasing an unsupported wake lock: flags=" + flags);
    }
    synchronized (wakeLocks) {
      wakeLocks.remove(lock);
    }
  }

  /** Whom the lock works for only counts for the battery statistics, which are not kept: the checks alone. */
  @Override
  public void updateWakeLockWorkSource(IBinder lock, WorkSource ws, String historyTag) {
    if (lock == null) throw new IllegalArgumentException("lock must not be null");
    enforce("android.permission.WAKE_LOCK");
    if (ws != null && !ws.isEmpty()) enforce("android.permission.UPDATE_DEVICE_STATS");
    synchronized (wakeLocks) {
      if (!wakeLocks.containsKey(lock)) {
        throw new IllegalArgumentException("Wake lock not active: " + lock + " from uid " + Binder.getCallingUid());
      }
    }
  }

  @Override
  public boolean isWakeLockLevelSupported(int level) {
    switch (level) {
      case PARTIAL_WAKE_LOCK:
      case SCREEN_DIM_WAKE_LOCK:
      case SCREEN_BRIGHT_WAKE_LOCK:
      case FULL_WAKE_LOCK:
      case DOZE_WAKE_LOCK:
      case DRAW_WAKE_LOCK:
        return true;
      default:
        return false;  // no proximity sensor; early screen timeout and partial sleep flags off
    }
  }

  /** The screen of AnyAndroid is the window on the computer: always on. */
  @Override
  public boolean isInteractive() {
    return true;
  }

  /**
   * BatterySaverPolicy.getBatterySaverPolicy with OFF_POLICY: nothing is restricted for any service; the brightness
   * factor of the screen is 1, the others keep the builder's values.
   */
  @Override
  public android.os.PowerSaveState getPowerSaveState(int serviceType) {
    android.os.PowerSaveState.Builder state = new android.os.PowerSaveState.Builder();
    return serviceType == SERVICE_SCREEN_BRIGHTNESS ? state.setBrightnessFactor(1f).build() : state.build();
  }

  /** isPowerSaveMode: battery saver is off (it is never turned on here). */
  public boolean isPowerSaveMode() {
    return false;
  }

  /** isAmbientDisplaySuppressed: no ambient display to suppress. */
  public boolean isAmbientDisplaySuppressed() {
    return false;
  }

  /** isDisplayInteractive: the display's power group follows the screen, always on. */
  public boolean isDisplayInteractive(int displayId) {
    return true;
  }

  /**
   * isDeviceIdleMode, isLightDeviceIdleMode: Doze never starts, the screen being on (the
   * "deviceidle" service stays ACTIVE).
   */
  public boolean isDeviceIdleMode() {
    return false;
  }

  public boolean isLightDeviceIdleMode() {
    return false;
  }

  /** isLowPowerStandbyEnabled: Low Power Standby is off (the platform's default). */
  public boolean isLowPowerStandbyEnabled() {
    return false;
  }
}
