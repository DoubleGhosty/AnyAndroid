package aa.host.services;

import aa.host.Reflect;
import aa.host.SystemServer;
import android.app.SyncNotedAppOp;
import android.os.IBinder;

/**
 * The "appops" service: a reduced AppOpsService (android-17.0.0_r1).
 *
 * <p>Setting a mode needs MANAGE_APP_OPS_MODES, which only the system and the permission
 * controller hold (KotlinUtils.allowAppOp when a runtime permission is granted). A mode is the
 * uid's (setUidMode) when it differs from the operation's default, else the package's
 * (setMode), else the default (AppOpsManager.opToDefaultMode), as checkOperationUnchecked
 * finds it; modes are set on the operation's switch (opToSwitch), and setting the default (or
 * MODE_DEFAULT for a package) removes it. MODE_FOREGROUND is evaluated as allowed, the
 * application being the process in front (evaluateForegroundMode). A package that is not the
 * caller's gets AppOpsService's answers: the default mode for checkOperation, MODE_ERRORED for
 * noteOperation and startOperation (verifyAndGetBypass fails), MODE_ERRORED for checkPackage.
 * Not kept: the modes between runs (appops.xml), the history of noted and started operations,
 * the watchers (they are not told of a change).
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

  private static final int MODE_DEFAULT = 3;
  /** The modes set: per uid, and per uid and package ("uid package"), by operation switch. */
  private final java.util.Map<Integer, java.util.Map<Integer, Integer>> uidModes = new java.util.HashMap<>();
  private final java.util.Map<String, java.util.Map<Integer, Integer>> packageModes = new java.util.HashMap<>();

  private static int opToSwitch(int op) {
    return (Integer) Reflect.callStatic(Reflect.type("android.app.AppOpsManager"), "opToSwitch", op);
  }

  /** checkOperationUnchecked: the uid's mode when it is not the default, else the package's. */
  private synchronized int mode(int op, int uid, String packageName, boolean raw) {
    int code = opToSwitch(op);
    int mode = defaultMode(code);
    java.util.Map<Integer, Integer> forUid = uidModes.get(uid);
    Integer uidMode = forUid == null ? null : forUid.get(code);
    if (uidMode != null && uidMode != mode) {
      mode = uidMode;
    } else {
      java.util.Map<Integer, Integer> forPackage = packageModes.get(uid + " " + packageName);
      Integer packageMode = forPackage == null ? null : forPackage.get(code);
      if (packageMode != null) mode = packageMode;
    }
    return !raw && mode == MODE_FOREGROUND ? MODE_ALLOWED : mode;
  }

  private int check(int code, int uid, String packageName, boolean raw) {
    verifyIncomingOp(code);
    if (!owns(uid, packageName)) return defaultMode(code);
    return mode(code, uid, packageName, raw);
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

  /** The mode noteOp gives a service that notes the operation for its caller. */
  int noteMode(int code, int uid, String packageName) {
    return owns(uid, packageName) ? mode(code, uid, packageName, false) : MODE_ERRORED;
  }

  private SyncNotedAppOp note(int code, int uid, String packageName, String attributionTag) {
    verifyIncomingOp(code);
    if (!owns(uid, packageName)) return new SyncNotedAppOp(MODE_ERRORED, code, attributionTag, packageName);
    return new SyncNotedAppOp(mode(code, uid, packageName, false), code, attributionTag, packageName);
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

  /** enforceManageAppOpsModes: Context.enforcePermission(MANAGE_APP_OPS_MODES). */
  private void enforceManageAppOpsModes(int callingUid) {
    if (callingUid == SYSTEM_UID || callingUid == 0) return;
    if (packages.checkUidPermission("android.permission.MANAGE_APP_OPS_MODES", callingUid) == 0) return;
    throw new SecurityException("uid " + callingUid + " does not have android.permission.MANAGE_APP_OPS_MODES.");
  }

  /** setMode: the package's mode of the operation's switch; MODE_DEFAULT removes it. */
  public void setMode(int code, int uid, String packageName, int mode) {
    enforceManageAppOpsModes(android.os.Binder.getCallingUid());
    verifyIncomingOp(code);
    if (packageName == null) return;
    int op = opToSwitch(code);
    synchronized (this) {
      java.util.Map<Integer, Integer> forPackage = packageModes.computeIfAbsent(uid + " " + packageName, k -> new java.util.HashMap<>());
      if (mode == MODE_DEFAULT || mode == defaultMode(op)) {
        forPackage.remove(op);
      } else {
        forPackage.put(op, mode);
      }
    }
  }

  /** setUidMode: the uid's mode of the operation's switch; its default removes it. */
  public void setUidMode(int code, int uid, int mode) {
    enforceManageAppOpsModes(android.os.Binder.getCallingUid());
    verifyIncomingOp(code);
    int op = opToSwitch(code);
    synchronized (this) {
      java.util.Map<Integer, Integer> forUid = uidModes.computeIfAbsent(uid, k -> new java.util.HashMap<>());
      if (mode == defaultMode(op)) {
        forUid.remove(op);
      } else {
        forUid.put(op, mode);
      }
    }
  }

  /** The watchers are not kept: they are not told of a change. */
  public void startWatchingMode(int op, String packageName, com.android.internal.app.IAppOpsCallback callback) {}

  public void startWatchingModeWithFlags(int op, String packageName, int flags,
      com.android.internal.app.IAppOpsCallback callback) {}

  public void stopWatchingMode(com.android.internal.app.IAppOpsCallback callback) {}
}
