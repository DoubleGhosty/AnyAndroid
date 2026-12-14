package aa.host.services;

import aa.host.Reflect;
import aa.host.SystemServer;
import android.app.SyncNotedAppOp;
import android.os.IBinder;

/**
 * The "appops" service: a reduced AppOpsService (android-17.0.0_r1).
 *
 * <p>Nothing on AnyAndroid changes a mode: setting one needs MANAGE_APP_OPS_MODES, which only
 * the system (its settings and permission controller) holds. So every operation has its default
 * mode (AppOpsManager.opToDefaultMode), and MODE_FOREGROUND is evaluated as allowed, the
 * application being the process in front (evaluateForegroundMode). A package that is not the
 * caller's gets AppOpsService's answers: the default mode for checkOperation, MODE_ERRORED for
 * noteOperation and startOperation (verifyAndGetBypass fails), MODE_ERRORED for checkPackage.
 * Not kept: the history of noted and started operations, the watchers (no mode ever changes).
 */
public final class AppOpsService extends com.android.internal.app.IAppOpsService.Stub {
  private static final int MODE_ALLOWED = 0;
  private static final int MODE_ERRORED = 2;
  private static final int MODE_FOREGROUND = 4;
  private static final int SYSTEM_UID = 1000;

  private final PackageService packages;

  public AppOpsService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  /** verifyIncomingOp. */
  private static void verifyIncomingOp(int op) {
    int count = (Integer) Reflect.getStatic(Reflect.type("android.app.AppOpsManager"), "_NUM_OP");
    if (op < 0 || op >= count) throw new IllegalArgumentException("Bad operation #" + op);
  }

  private static int defaultMode(int op) {
    return (Integer) Reflect.callStatic(Reflect.type("android.app.AppOpsManager"), "opToDefaultMode", op);
  }

  /** Whether the package is the uid's (verifyAndGetBypass, resolvePackageName for the system). */
  private boolean owns(int uid, String packageName) {
    if (packageName == null) return false;
    if (uid == SYSTEM_UID || uid == 0) return "android".equals(packageName) || packages.getPackageUid(packageName, 0, 0) != -1;
    // The application's package, or a system package (its own or shared uid) whose code runs here.
    return packages.getPackageUid(packageName, 0, 0) == uid;
  }

  private int mode(int op, boolean raw) {
    int mode = defaultMode(op);
    return !raw && mode == MODE_FOREGROUND ? MODE_ALLOWED : mode;
  }

  private int check(int code, int uid, String packageName, boolean raw) {
    verifyIncomingOp(code);
    if (!owns(uid, packageName)) return defaultMode(code);
    return mode(code, raw);
  }

  /** shouldCollectNotes: no op is sampled for noted-op collection (AppOpsManager's messages). */
  public boolean shouldCollectNotes(int opCode) {
    verifyIncomingOp(opCode);
    return false;
  }

  public int checkOperation(int code, int uid, String packageName) {
    return check(code, uid, packageName, false);
  }

  public int checkOperationForDevice(int code, int uid, String packageName, String persistentDeviceId, int deviceId) {
    return check(code, uid, packageName, false);
  }

  public int checkOperationRaw(int code, int uid, String packageName, String attributionTag) {
    return check(code, uid, packageName, true);
  }

  public int checkOperationRawForDevice(int code, int uid, String packageName, String attributionTag, int deviceId) {
    return check(code, uid, packageName, true);
  }

  public int checkAudioOperation(int code, int usage, int uid, String packageName) {
    return check(code, uid, packageName, false);
  }

  private SyncNotedAppOp note(int code, int uid, String packageName, String attributionTag) {
    verifyIncomingOp(code);
    if (!owns(uid, packageName)) return new SyncNotedAppOp(MODE_ERRORED, code, attributionTag, packageName);
    return new SyncNotedAppOp(mode(code, false), code, attributionTag, packageName);
  }

  public SyncNotedAppOp noteOperation(int code, int uid, String packageName, String attributionTag,
      boolean shouldCollectAsyncNotedOp, String message, boolean shouldCollectMessage) {
    return note(code, uid, packageName, attributionTag);
  }

  public SyncNotedAppOp noteOperationForDevice(int code, int uid, String packageName, String attributionTag,
      int deviceId, boolean shouldCollectAsyncNotedOp, String message, boolean shouldCollectMessage) {
    return note(code, uid, packageName, attributionTag);
  }

  public SyncNotedAppOp startOperation(IBinder clientId, int code, int uid, String packageName, String attributionTag,
      boolean startIfModeDefault, boolean shouldCollectAsyncNotedOp, String message, boolean shouldCollectMessage,
      int attributionFlags, int attributionChainId) {
    return note(code, uid, packageName, attributionTag);
  }

  public SyncNotedAppOp startOperationForDevice(IBinder clientId, int code, int uid, String packageName,
      String attributionTag, int deviceId, boolean startIfModeDefault, boolean shouldCollectAsyncNotedOp,
      String message, boolean shouldCollectMessage, int attributionFlags, int attributionChainId) {
    return note(code, uid, packageName, attributionTag);
  }

  /** finishOperation: nothing is tracked as running. */
  public void finishOperation(IBinder clientId, int code, int uid, String packageName, String attributionTag) {
    verifyIncomingOp(code);
  }

  public void finishOperationForDevice(IBinder clientId, int code, int uid, String packageName, String attributionTag,
      int deviceId) {
    verifyIncomingOp(code);
  }

  public int checkPackage(int uid, String packageName) {
    java.util.Objects.requireNonNull(packageName);
    return owns(uid, packageName) ? MODE_ALLOWED : MODE_ERRORED;
  }

  /** enforceManageAppOpsModes: Context.enforcePermission(MANAGE_APP_OPS_MODES), held by the system only. */
  private static void enforceManageAppOpsModes(int callingUid) {
    if (callingUid == SYSTEM_UID || callingUid == 0) return;
    throw new SecurityException("uid " + callingUid + " does not have android.permission.MANAGE_APP_OPS_MODES.");
  }

  public void setMode(int code, int uid, String packageName, int mode) {
    enforceManageAppOpsModes(android.os.Binder.getCallingUid());
  }

  public void setUidMode(int code, int uid, int mode) {
    enforceManageAppOpsModes(android.os.Binder.getCallingUid());
  }

  /** The watchers are kept by no one: no mode ever changes. */
  public void startWatchingMode(int op, String packageName, com.android.internal.app.IAppOpsCallback callback) {}

  public void startWatchingModeWithFlags(int op, String packageName, int flags,
      com.android.internal.app.IAppOpsCallback callback) {}

  public void stopWatchingMode(com.android.internal.app.IAppOpsCallback callback) {}
}
