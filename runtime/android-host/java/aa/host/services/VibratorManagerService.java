package aa.host.services;

import android.os.Binder;
import android.os.CombinedVibration;
import android.os.IBinder;
import android.os.ICancellationSignal;
import android.os.IVibratorManagerService;
import android.os.IVibratorStateListener;
import android.os.RemoteException;
import android.os.VibrationAttributes;
import android.os.VibratorInfo;
import android.os.vibrator.HapticGeneratorSession;
import android.os.vibrator.IHapticGeneratorSessionCallback;
import android.os.vibrator.IVibrationSessionCallback;

/**
 * The "vibrator_manager" service of a device without a vibrator, which a PC is: what VibratorManagerService
 * (android-17.0.0_r1) answers when its HAL lists none. Vibrator.hasVibrator is false; a vibration is accepted from who may
 * ask for it and has no effect.
 */
public final class VibratorManagerService extends IVibratorManagerService.Stub {
  private static final String VIBRATE = "android.permission.VIBRATE", STATE = "android.permission.ACCESS_VIBRATOR_STATE";
  /** VendorVibrationSession.STATUS_UNSUPPORTED, IHapticGeneratorSessionCallback.ERROR_CODE_UNSUPPORTED. */
  private static final int STATUS_UNSUPPORTED = 3, ERROR_UNSUPPORTED = 1;

  private final PackageService packages;

  public VibratorManagerService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  private boolean holds(String permission) {
    int uid = Binder.getCallingUid();
    return uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == 0;
  }

  /** Context.enforceCallingOrSelfPermission. */
  private void enforce(String permission, String what) {
    if (holds(permission)) return;
    throw new SecurityException(what + ": Neither user " + Binder.getCallingUid() + " nor current process has " + permission + ".");
  }

  /** PermissionEnforcer.enforcePermission, for the methods with EnforcePermission. */
  private void require(String permission) {
    if (!holds(permission)) throw new SecurityException("Access denied, requires: " + permission);
  }

  /** enforceUpdateAppOpsStatsPermission: who speaks for another uid. */
  private void enforceUid(int uid) {
    if (uid != Binder.getCallingUid()) require("android.permission.UPDATE_APP_OPS_STATS");
  }

  public int[] getVibratorIds() {
    return new int[0];
  }

  public int getCapabilities() {
    return 0;
  }

  public VibratorInfo getVibratorInfo(int vibratorId) {
    return null;
  }

  public boolean isVibrating(int vibratorId) {
    require(STATE);
    return false;
  }

  public boolean registerVibratorStateListener(int vibratorId, IVibratorStateListener listener) {
    require(STATE);
    return false;
  }

  public boolean unregisterVibratorStateListener(int vibratorId, IVibratorStateListener listener) {
    require(STATE);
    return false;
  }

  public boolean setAlwaysOnEffect(int uid, String opPkg, int alwaysOnId, CombinedVibration effect, VibrationAttributes attrs) {
    enforce("android.permission.VIBRATE_ALWAYS_ON", "setAlwaysOnEffect");
    return effect == null;  // taken away; no vibrator can be given one
  }

  public void vibrate(int uid, int deviceId, String opPkg, CombinedVibration effect, VibrationAttributes attrs, String reason,
      IBinder token) {
    enforce(VIBRATE, "vibrate");
    if (token != null) enforceUid(uid);
  }

  public void cancelVibrate(int usageFilter, IBinder token) {
    enforce(VIBRATE, "cancelVibrate");
  }

  /** Without a permission (View.performHapticFeedback). */
  public void performHapticFeedback(int uid, int deviceId, String opPkg, int constant, int usage, String reason, int flags,
      int privFlags) {
    enforceUid(uid);
  }

  public void performHapticFeedbackForInputDevice(int uid, int deviceId, String opPkg, int constant, int inputDeviceId,
      int inputSource, String reason, int flags, int privFlags) {
    enforceUid(uid);
  }

  public ICancellationSignal startVendorVibrationSession(int uid, int deviceId, String opPkg, int[] vibratorIds,
      VibrationAttributes attrs, String reason, IVibrationSessionCallback callback) throws RemoteException {
    require(VIBRATE);
    require("android.permission.VIBRATE_VENDOR_EFFECTS");
    require("android.permission.START_VIBRATION_SESSIONS");
    if (callback == null) return null;
    enforceUid(uid);
    callback.onFinished(STATUS_UNSUPPORTED);
    return null;
  }

  public void startHapticGeneratorSession(int vibratorId, HapticGeneratorSession.Config config,
      IHapticGeneratorSessionCallback callback) throws RemoteException {
    require("android.permission.USE_VIBRATOR_HAPTIC_GENERATOR");
    callback.onError(ERROR_UNSUPPORTED);
  }
}
