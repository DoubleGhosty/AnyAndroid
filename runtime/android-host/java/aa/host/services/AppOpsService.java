package aa.host.services;

import aa.host.Reflect;
import android.app.SyncNotedAppOp;
import android.content.pm.PermissionInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteException;
import com.android.internal.app.IAppOpsCallback;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * The "appops" service: a reduced AppOpsService (android-17.0.0_r1).
 *
 * <p>The operation of a runtime permission follows it (AppOpService of the permission service): refused without the
 * permission, allowed with it, or allowed in front only (MODE_FOREGROUND) when the permission has a background one the
 * application does not hold: the location, the camera and the microphone. The capabilities of the uid then decide
 * ({@link ForegroundUids}).
 *
 * <p>Setting a mode needs MANAGE_APP_OPS_MODES, which only the system and the permission
 * controller hold (KotlinUtils.allowAppOp when a runtime permission is granted). A mode is the
 * uid's (setUidMode) when it differs from the operation's default, else the package's
 * (setMode), else the default (AppOpsManager.opToDefaultMode), as checkOperationUnchecked
 * finds it; modes are set on the operation's switch (opToSwitch), and setting the default (or
 * MODE_DEFAULT for a package) removes it. A package that is not the
 * caller's gets AppOpsService's answers: the default mode for checkOperation, MODE_ERRORED for
 * noteOperation and startOperation (verifyAndGetBypass fails), MODE_ERRORED for checkPackage.
 *
 * <p>Those who watch the modes are told of a change (startWatchingMode). Not kept: the modes between runs (appops.xml), the
 * history of noted and started operations; the watchers of active, started and noted operations.
 */
public final class AppOpsService extends com.android.internal.app.IAppOpsService.Stub {
  static final int OP_NONE = -1;
  static final int MODE_ALLOWED = 0;
  static final int MODE_IGNORED = 1;
  static final int MODE_ERRORED = 2;
  static final int MODE_DEFAULT = 3;
  static final int MODE_FOREGROUND = 4;
  private static final int SYSTEM_UID = 1000;
  private static final Class<?> MANAGER = Reflect.type("android.app.AppOpsManager");

  private final PackageService packages;
  private final PermissionService permissions;

  public AppOpsService(PackageService packages, PermissionService permissions) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.permissions = permissions;
    permissions.setAppOps(this);
    ForegroundUids.listen(this::foregroundChanged);
    packages.changes.onRemoval(r -> {  // packageRemoved, uidRemoved
      synchronized (this) {
        packageModes.remove(r.uid + " " + r.packageName);
        if (r.uidGone) uidModes.remove(r.uid);
      }
    });
  }

  private static int operations() {
    return (Integer) Reflect.getStatic(MANAGER, "_NUM_OP");
  }

  /** verifyIncomingOp. */
  private static void verifyIncomingOp(int op) {
    if (op < 0 || op >= operations()) throw new IllegalArgumentException("Bad operation #" + op);
  }

  private static int defaultMode(int op) {
    return (Integer) Reflect.callStatic(MANAGER, "opToDefaultMode", op);
  }

  /** AppOpsManager.permissionToOpCode: OP_NONE for a permission without an operation. */
  static int ofPermission(String permission) {
    return (Integer) Reflect.callStatic(MANAGER, "permissionToOpCode", permission);
  }

  /** Whether the package is the uid's (verifyAndGetBypass, resolvePackageName for the system). */
  private boolean owns(int uid, String packageName) {
    if (packageName == null) return false;
    if (uid == SYSTEM_UID || uid == 0) return "android".equals(packageName) || packages.getPackageUid(packageName, 0, 0) != -1;
    // The application's package, or a system package (its own or shared uid) whose code runs here.
    return packages.getPackageUid(packageName, 0, 0) == uid;
  }

  /** The modes set: per uid, and per uid and package ("uid package"), by operation switch. */
  private final Map<Integer, Map<Integer, Integer>> uidModes = new HashMap<>();
  private final Map<String, Map<Integer, Integer>> packageModes = new HashMap<>();

  private static int opToSwitch(int op) {
    return (Integer) Reflect.callStatic(MANAGER, "opToSwitch", op);
  }

  // --- The operations of the runtime permissions -------------------------------------------------------

  /** The runtime permission an operation follows, and that permission's background one (null: none). */
  private static final class Governing {
    final String permission, background;

    Governing(String permission, String background) {
      this.permission = permission;
      this.background = background;
    }
  }

  private volatile Map<Integer, Governing> governing;

  /** AppOpService.createPermissionAppOpMapping. */
  private Map<Integer, Governing> governing() {
    Map<Integer, Governing> built = governing;
    if (built != null) return built;
    built = new HashMap<>();
    for (int op = 0, count = operations(); op < count; op++) {
      String permission = (String) Reflect.callStatic(MANAGER, "opToPermission", op);
      // Several operations may have the permission: only one is its own.
      if (permission == null || ofPermission(permission) != op || !permissions.isRuntime(permission)) continue;
      PermissionInfo info = permissions.getPermissionInfo(permission, null, 0);
      built.put(op, new Governing(permission, info.backgroundPermission));
    }
    governing = built;
    return built;
  }

  private boolean holds(int uid, String permission) {
    return uid == 0 || uid == SYSTEM_UID || packages.checkUidPermission(permission, uid) == 0;
  }

  /** AppOpService.getUidModeFromPermissionState; getFullerPermission: a precise location is also an approximate one. */
  private int permissionMode(Governing g, int uid) {
    boolean granted = holds(uid, g.permission);
    if (!granted && "android.permission.ACCESS_COARSE_LOCATION".equals(g.permission)) {
      granted = holds(uid, "android.permission.ACCESS_FINE_LOCATION");
    }
    if (!granted) return MODE_IGNORED;
    return g.background == null || holds(uid, g.background) ? MODE_ALLOWED : MODE_FOREGROUND;
  }

  /** AppOpsUidStateTrackerImpl.evalMode, getOpCapability. */
  private static int evaluate(int op, int uid, int mode) {
    if (mode != MODE_FOREGROUND) return mode;
    int needed;
    switch (op) {
      case 0:   // OP_COARSE_LOCATION
      case 1:   // OP_FINE_LOCATION
      case 41:  // OP_MONITOR_LOCATION
      case 42:  // OP_MONITOR_HIGH_POWER_LOCATION
        needed = ForegroundUids.LOCATION;
        break;
      case 26:  // OP_CAMERA
        needed = ForegroundUids.CAMERA;
        break;
      case 27:   // OP_RECORD_AUDIO
      case 121:  // OP_RECEIVE_EXPLICIT_USER_INTERACTION_AUDIO
        needed = ForegroundUids.MICROPHONE;
        break;
      default:
        needed = op == OP_CONTROL_AUDIO ? ForegroundUids.AUDIO_CONTROL : ForegroundUids.FOREGROUND;
    }
    return (ForegroundUids.of(uid) & needed) != 0 ? MODE_ALLOWED : MODE_IGNORED;
  }

  private static final int OP_CONTROL_AUDIO = (Integer) Reflect.getStatic(MANAGER, "OP_CONTROL_AUDIO");

  /** checkOperationUnchecked: the uid's mode when it is not the default, else the package's. */
  private int mode(int op, int uid, String packageName, boolean raw) {
    int code = opToSwitch(op);
    int mode = defaultMode(code);
    Governing g = governing().get(code);
    Integer uidMode = g == null ? null : (Integer) permissionMode(g, uid);
    synchronized (this) {
      Map<Integer, Integer> forUid = uidModes.get(uid);
      if (g == null && forUid != null) uidMode = forUid.get(code);
      if (uidMode != null && uidMode != mode) {
        mode = uidMode;
      } else {
        Map<Integer, Integer> forPackage = packageModes.get(uid + " " + packageName);
        Integer packageMode = forPackage == null ? null : forPackage.get(code);
        if (packageMode != null) mode = packageMode;
      }
    }
    return raw ? mode : evaluate(code, uid, mode);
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
    return new SyncNotedAppOp(noteMode(code, uid, packageName), code, attributionTag, packageName);
  }

  public SyncNotedAppOp noteOperation(int code, int uid, String packageName, String attributionTag,
      boolean shouldCollectAsyncNotedOp, String message, boolean shouldCollectMessage) {
    return note(code, uid, packageName, attributionTag);
  }

  public SyncNotedAppOp noteOperationForDevice(int code, int uid, String packageName, String attributionTag,
      int deviceId, boolean shouldCollectAsyncNotedOp, String message, boolean shouldCollectMessage) {
    return note(code, uid, packageName, attributionTag);
  }

  // --- The operations that last ----------------------------------------------------------------------------

  /** AttributedOp.mInProgressEvents of a client: how many times it started "op uid package". */
  private static final class InProgress {
    final Map<String, Integer> times = new HashMap<>();
    IBinder.DeathRecipient death;
  }

  /** By client, as long as it has one in progress and lives. */
  private final Map<IBinder, InProgress> started = new HashMap<>();

  /** startOperationUnchecked: an operation that is not allowed is not started. */
  int start(IBinder clientId, int code, int uid, String packageName) {
    int mode = noteMode(code, uid, packageName);
    if (mode != MODE_ALLOWED || clientId == null) return mode;
    synchronized (started) {
      InProgress of = started.get(clientId);
      if (of == null) {
        InProgress added = new InProgress();
        added.death = () -> {
          synchronized (started) {
            started.remove(clientId, added);
          }
        };
        try {
          clientId.linkToDeath(added.death, 0);
        } catch (RemoteException e) {
          return mode;
        }
        started.put(clientId, of = added);
      }
      of.times.merge(code + " " + uid + " " + packageName, 1, Integer::sum);
    }
    return mode;
  }

  void finish(IBinder clientId, int code, int uid, String packageName) {
    synchronized (started) {
      InProgress of = started.get(clientId);
      if (of == null) return;
      of.times.computeIfPresent(code + " " + uid + " " + packageName, (k, n) -> n > 1 ? n - 1 : null);
      if (!of.times.isEmpty()) return;
      started.remove(clientId);
      clientId.unlinkToDeath(of.death, 0);
    }
  }

  public SyncNotedAppOp startOperation(IBinder clientId, int code, int uid, String packageName, String attributionTag,
      boolean startIfModeDefault, boolean shouldCollectAsyncNotedOp, String message, boolean shouldCollectMessage,
      int attributionFlags, int attributionChainId) {
    verifyIncomingOp(code);
    return new SyncNotedAppOp(start(clientId, code, uid, packageName), code, attributionTag, packageName);
  }

  public SyncNotedAppOp startOperationForDevice(IBinder clientId, int code, int uid, String packageName,
      String attributionTag, int deviceId, boolean startIfModeDefault, boolean shouldCollectAsyncNotedOp,
      String message, boolean shouldCollectMessage, int attributionFlags, int attributionChainId) {
    return startOperation(clientId, code, uid, packageName, attributionTag, startIfModeDefault, shouldCollectAsyncNotedOp,
        message, shouldCollectMessage, attributionFlags, attributionChainId);
  }

  public void finishOperation(IBinder clientId, int code, int uid, String packageName, String attributionTag) {
    verifyIncomingOp(code);
    finish(clientId, code, uid, packageName);
  }

  public void finishOperationForDevice(IBinder clientId, int code, int uid, String packageName, String attributionTag,
      int deviceId) {
    finishOperation(clientId, code, uid, packageName, attributionTag);
  }

  /** The operations of another uid are for the holders of WATCH_APPOPS. */
  public boolean isOperationActive(int code, int uid, String packageName) {
    int caller = Binder.getCallingUid();
    if (caller != uid && !holds(caller, "android.permission.WATCH_APPOPS")) return false;
    verifyIncomingOp(code);
    synchronized (started) {
      for (InProgress of : started.values()) if (of.times.containsKey(code + " " + uid + " " + packageName)) return true;
    }
    return false;
  }

  public int checkPackage(int uid, String packageName) {
    java.util.Objects.requireNonNull(packageName);
    return owns(uid, packageName) ? MODE_ALLOWED : MODE_ERRORED;
  }

  // --- Changing a mode ----------------------------------------------------------------------------------------

  /** enforceManageAppOpsModes: Context.enforcePermission(MANAGE_APP_OPS_MODES). */
  private void enforceManageAppOpsModes(int callingUid) {
    if (holds(callingUid, "android.permission.MANAGE_APP_OPS_MODES")) return;
    throw new SecurityException("uid " + callingUid + " does not have android.permission.MANAGE_APP_OPS_MODES.");
  }

  /** Sets the mode, or removes it when it is the default; whether that changes it. */
  private static boolean set(Map<Integer, Integer> modes, int op, int mode, boolean remove) {
    Integer before = remove ? modes.remove(op) : modes.put(op, mode);
    return remove ? before != null : before == null || before != mode;
  }

  /** setMode: the package's mode of the operation's switch; MODE_DEFAULT removes it. */
  public void setMode(int code, int uid, String packageName, int mode) {
    enforceManageAppOpsModes(Binder.getCallingUid());
    verifyIncomingOp(code);
    if (packageName == null) return;
    int op = opToSwitch(code);
    boolean changed;
    synchronized (this) {
      changed = set(packageModes.computeIfAbsent(uid + " " + packageName, k -> new HashMap<>()), op, mode,
          mode == MODE_DEFAULT || mode == defaultMode(op));
    }
    if (changed) tell(op, uid, packageName, false);
  }

  /** The mode of a package's operation, as the shell sets it (ProcessLauncher.appOpFromProbe). */
  public static void setFromProbe(AppOpsService ops, String packageName, int code, int mode) {
    int uid = ops.packages.getPackageUid(packageName, 0, 0);
    int op = opToSwitch(code);
    synchronized (ops) {
      set(ops.packageModes.computeIfAbsent(uid + " " + packageName, k -> new HashMap<>()), op, mode, mode == MODE_DEFAULT);
    }
    ops.tell(op, uid, packageName, false);
  }

  /** setUidMode: the uid's mode of the operation's switch; its default removes it. That of a runtime permission is its own. */
  public void setUidMode(int code, int uid, int mode) {
    enforceManageAppOpsModes(Binder.getCallingUid());
    verifyIncomingOp(code);
    int op = opToSwitch(code);
    if (governing().containsKey(op)) return;
    boolean changed;
    synchronized (this) {
      changed = set(uidModes.computeIfAbsent(uid, k -> new HashMap<>()), op, mode, mode == defaultMode(op));
    }
    if (changed) tell(op, uid, null, false);
  }

  private volatile Runnable permissionListener;

  /** Told when a location permission changes: a precise one lost leaves the approximate operation as it is. */
  void setPermissionListener(Runnable listener) {
    permissionListener = listener;
  }

  /** AppOpService.OnPermissionFlagsChangedListener: the operation of the permission, or those it is the background one of. */
  void permissionChanged(int uid, String permission) {
    Runnable listener = permissionListener;
    if (listener != null && permission.endsWith("_LOCATION")) listener.run();
    for (Map.Entry<Integer, Governing> e : governing().entrySet()) {
      Governing g = e.getValue();
      if (permission.equals(g.permission) || permission.equals(g.background)) tell(e.getKey(), uid, null, false);
    }
  }

  /** onUidStateChanged: the operations allowed in front only may have changed. */
  private void foregroundChanged(int uid) {
    for (Map.Entry<Integer, Governing> e : governing().entrySet()) {
      if (permissionMode(e.getValue(), uid) == MODE_FOREGROUND) tell(e.getKey(), uid, null, true);
    }
  }

  // --- Watching the modes ----------------------------------------------------------------------------------------

  /** AppOpsManager.WATCH_FOREGROUND_CHANGES, CALL_BACK_ON_SWITCHED_OP. */
  private static final int WATCH_FOREGROUND_CHANGES = 1, CALL_BACK_ON_SWITCHED_OP = 2;
  private static final int ALL_OPS = -2;

  /** ModeCallback, with what it is in mOpModeWatchers and mPackageModeWatchers for. */
  private static final class ModeWatcher {
    final IAppOpsCallback callback;
    final int flags;
    /** The operation it is told: the one it asked, or ALL_OPS for each operation of the switch. */
    final int told;
    final Set<Integer> switches = new HashSet<>();
    final Set<String> of = new HashSet<>();

    ModeWatcher(IAppOpsCallback callback, int flags, int told) {
      this.callback = callback;
      this.flags = flags;
      this.told = told;
    }
  }

  private final Map<IBinder, ModeWatcher> watchers = new HashMap<>();

  public void startWatchingMode(int op, String packageName, IAppOpsCallback callback) {
    startWatchingModeWithFlags(op, packageName, 0, callback);
  }

  public void startWatchingModeWithFlags(int op, String packageName, int flags, IAppOpsCallback callback) {
    if (op != OP_NONE) verifyIncomingOp(op);
    if (callback == null) return;
    IBinder binder = callback.asBinder();
    int switched = op == OP_NONE ? OP_NONE : opToSwitch(op);
    synchronized (watchers) {
      ModeWatcher w = watchers.get(binder);
      if (w == null) {
        int told = (flags & CALL_BACK_ON_SWITCHED_OP) != 0 ? switched : op == OP_NONE ? ALL_OPS : op;
        w = new ModeWatcher(callback, flags, told);
        try {
          binder.linkToDeath(() -> stopWatchingMode(callback), 0);
        } catch (RemoteException e) {
          return;
        }
        watchers.put(binder, w);
      }
      if (switched != OP_NONE) w.switches.add(switched);
      if (packageName != null) w.of.add(packageName);
    }
  }

  public void stopWatchingMode(IAppOpsCallback callback) {
    if (callback == null) return;
    synchronized (watchers) {
      watchers.remove(callback.asBinder());
    }
  }

  /** notifyOpChanged, for the package or, null, for each of the uid's (notifyOpChangedForAllPkgsInUid). */
  private void tell(int switched, int uid, String packageName, boolean foregroundOnly) {
    List<ModeWatcher> all;
    synchronized (watchers) {
      if (watchers.isEmpty()) return;
      all = new ArrayList<>(watchers.values());
    }
    String[] names = packageName != null ? new String[] {packageName} : packages.getPackagesForUid(uid);
    if (names == null) return;
    SystemBackground.handler().post(() -> {
      for (String name : names) {
        for (ModeWatcher w : all) {
          if (foregroundOnly && (w.flags & WATCH_FOREGROUND_CHANGES) == 0) continue;
          if (!w.switches.contains(switched) && !w.of.contains(name)) continue;
          try {
            if (w.told != ALL_OPS) {
              w.callback.opChanged(w.told == OP_NONE ? switched : w.told, uid, name, DEFAULT_DEVICE);
              continue;
            }
            for (int op = 0, count = operations(); op < count; op++) {
              if (opToSwitch(op) == switched) w.callback.opChanged(op, uid, name, DEFAULT_DEVICE);
            }
          } catch (RemoteException e) {
            // Its process is gone: its death takes it out.
          }
        }
      }
    });
  }

  /** VirtualDeviceManager.PERSISTENT_DEVICE_ID_DEFAULT. */
  private static final String DEFAULT_DEVICE = "default:0";
}
