package aa.host.services;

import aa.host.Reflect;
import android.app.compat.CompatChanges;
import android.content.ComponentName;
import android.content.IIntentReceiver;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ActivityInfo;
import android.content.pm.ResolveInfo;
import android.os.Bundle;
import android.os.IBinder;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Broadcasts: com.android.server.am.BroadcastController (registering receivers, sending) and
 * BroadcastQueueImpl (delivering) of android-17.0.0_r1, for the one process AnyAndroid runs.
 *
 * <p>Registering (registerReceiverWithFeature): the caller's package, RECEIVER_EXPORTED and
 * RECEIVER_NOT_EXPORTED (not both; one of them required from target SDK 34 unless every action
 * is a protected broadcast of the platform), the sticky broadcasts matching the filter (the
 * first returned, all delivered to the new receiver).
 *
 * <p>Sending (broadcastIntentWithFeature, and pending intents of type broadcast): a protected
 * broadcast only from the system; sticky ones need BROADCAST_STICKY and no permission nor
 * component; the registered receivers (not for an explicit component, only the intent's
 * package if set) and, unless FLAG_RECEIVER_REGISTERED_ONLY, the manifest receivers, merged by
 * priority (a registered one first at equal priority). One record at a time, its receivers in
 * order (BroadcastProcessQueue of the only process): IApplicationThread.scheduleRegisteredReceiver
 * or scheduleReceiver, then finishReceiver before the next one, except a registered receiver of
 * an unordered broadcast without result receiver, assumed delivered. An ordered broadcast
 * carries its result from receiver to receiver, can be aborted (unless FLAG_RECEIVER_NO_ABORT)
 * and ends with its result receiver.
 *
 * <p>Skipped receivers (BroadcastSkipPolicy): not exported to another uid; a permission of the
 * receiver the sender lacks, or of the sender the receiver lacks; a manifest receiver of an
 * implicit broadcast (no component, no package, no FLAG_RECEIVER_INCLUDE_BACKGROUND) in an
 * application targeting Android 8 or later ("Background execution not allowed").
 *
 * <p>Delivery timeouts (BroadcastQueueImpl.dispatchReceivers, deliveryTimeoutLocked): a receiver
 * that must finish has BROADCAST_FG_TIMEOUT (FLAG_RECEIVER_FOREGROUND) or BROADCAST_BG_TIMEOUT,
 * times ro.hw_timeout_multiplier, from its dispatch (once its process is attached); past it, the
 * receiver is finished as timed out (its result dropped) and the queue goes on. A receiver
 * whose process cannot be started is skipped (startProcessLocked failed). finishReceiver is
 * taken from the process of the active receiver only (finishReceiverLocked's process queue): a
 * late one is ignored. Not done: appNotResponding kills the process (its ANR is only logged).
 *
 * <p>Not done: other users, the system's implicit-broadcast exemptions
 * (sysconfig), app ops, deferral of background broadcasts, broadcast
 * options, the broadcasts the system itself sends (TIME_TICK, BATTERY_CHANGED…).
 */
final class BroadcastQueue {
  /** Context.RECEIVER_VISIBLE_TO_INSTANT_APPS, RECEIVER_EXPORTED, RECEIVER_NOT_EXPORTED. */
  private static final int RECEIVER_VISIBLE_TO_INSTANT_APPS = 1;
  private static final int RECEIVER_EXPORTED = 2;
  private static final int RECEIVER_NOT_EXPORTED = 4;
  /** Intent.FLAG_RECEIVER_*. */
  private static final int FLAG_RECEIVER_REGISTERED_ONLY = 0x40000000;
  private static final int FLAG_RECEIVER_NO_ABORT = 0x08000000;
  private static final int FLAG_RECEIVER_INCLUDE_BACKGROUND = 0x01000000;
  private static final int FLAG_RECEIVER_EXCLUDE_BACKGROUND = 0x00800000;
  /** BroadcastController.DYNAMIC_RECEIVER_EXPLICIT_EXPORT_REQUIRED. */
  private static final long DYNAMIC_RECEIVER_EXPLICIT_EXPORT_REQUIRED = 161145287L;
  /** ActivityManager.BROADCAST_SUCCESS, PROCESS_STATE_TOP; Process.INVALID_UID, SYSTEM_UID. */
  static final int BROADCAST_SUCCESS = 0;
  private static final int PROCESS_STATE_TOP = 2;
  private static final int INVALID_UID = -1;
  private static final int SYSTEM_UID = 1000;
  /** PackageManager.PERMISSION_GRANTED; Build.VERSION_CODES.O. */
  private static final int PERMISSION_GRANTED = 0;
  private static final int O = 26;

  /** ReceiverList: the filters of one registered IIntentReceiver. */
  static final class ReceiverList {
    final IIntentReceiver receiver;
    final String packageName;
    final int uid;
    /** ReceiverList.app: the process that registered it (null: the application's first). */
    final Caller app;
    final List<BroadcastFilter> filters = new ArrayList<>();

    ReceiverList(IIntentReceiver receiver, String packageName, int uid, Caller app) {
      this.receiver = receiver;
      this.packageName = packageName;
      this.uid = uid;
      this.app = app;
    }
  }

  /**
   * A process of the application other than its first (ADR-011), as ProcessRecord: its name and
   * its IApplicationThread, through which its receivers are called.
   */
  static final class Caller {
    final String process;
    final Object thread;

    Caller(String process, Object thread) {
      this.process = process;
      this.thread = thread;
    }
  }

  /** BroadcastFilter: a registered filter, with what the registration said. */
  static final class BroadcastFilter {
    final IntentFilter filter;
    final ReceiverList receiverList;
    final String requiredPermission;
    final boolean exported;

    BroadcastFilter(IntentFilter filter, ReceiverList receiverList, String requiredPermission, boolean exported) {
      this.filter = filter;
      this.receiverList = receiverList;
      this.requiredPermission = requiredPermission;
      this.exported = exported;
    }
  }

  /** BroadcastRecord, as far as delivery needs it. */
  static final class BroadcastRecord {
    final Intent intent;
    final String callerPackage;
    final int callingUid;
    final String resolvedType;
    final String[] requiredPermissions;
    final List<Object> receivers;  // BroadcastFilter or ResolveInfo
    final boolean ordered;
    final boolean initialSticky;
    final IIntentReceiver resultTo;
    /** BroadcastRecord.resultToApp: the process of the result receiver (null: the first). */
    Caller resultToApp;
    int resultCode;
    String resultData;
    Bundle resultExtras;
    int nextReceiver;

    BroadcastRecord(Intent intent, String callerPackage, int callingUid, String resolvedType,
        String[] requiredPermissions, List<Object> receivers, boolean ordered, boolean initialSticky,
        IIntentReceiver resultTo, int resultCode, String resultData, Bundle resultExtras) {
      this.intent = intent;
      this.callerPackage = callerPackage;
      this.callingUid = callingUid;
      this.resolvedType = resolvedType;
      this.requiredPermissions = requiredPermissions;
      this.receivers = receivers;
      this.ordered = ordered;
      this.initialSticky = initialSticky;
      this.resultTo = resultTo;
      this.resultCode = resultCode;
      this.resultData = resultData;
      this.resultExtras = resultExtras;
    }

    /** BroadcastRecord.isAssumedDelivered. */
    boolean isAssumedDelivered(int index) {
      return receivers.get(index) instanceof BroadcastFilter && !ordered && resultTo == null;
    }
  }

  private final PackageService packages;
  private final Map<IBinder, ReceiverList> registered = new HashMap<>();
  /** Sticky broadcasts by action (mStickyBroadcasts of user 0). */
  private final Map<String, ArrayList<Intent>> stickies = new HashMap<>();
  private final ArrayDeque<BroadcastRecord> pending = new ArrayDeque<>();
  private BroadcastRecord active;
  private boolean awaitingFinish;
  /** The process of the receiver being waited for, and the number of its delivery. */
  private String awaitingProcess;
  private long delivery;
  /** Intent.FLAG_RECEIVER_FOREGROUND. */
  private static final int FLAG_RECEIVER_FOREGROUND = 0x10000000;
  private static final java.util.concurrent.ScheduledExecutorService timeouts =
      java.util.concurrent.Executors.newSingleThreadScheduledExecutor(r -> {
        Thread t = new Thread(r, "BroadcastTimeout");
        t.setDaemon(true);
        return t;
      });

  /** ActivityManagerService.BROADCAST_FG_TIMEOUT and BROADCAST_BG_TIMEOUT, as the record needs. */
  private static long timeoutMillis(BroadcastRecord r) {
    Object m = Reflect.getStatic(Reflect.type("android.os.Build"), "HW_TIMEOUT_MULTIPLIER");
    int multiplier = m instanceof Integer && (Integer) m > 0 ? (Integer) m : 1;
    return ((r.intent.getFlags() & FLAG_RECEIVER_FOREGROUND) != 0 ? 10_000L : 60_000L) * multiplier;
  }

  /** startDeliveryTimeoutLocked: the delivery `number` of `r`, finished as timed out if still waited for. */
  private void startDeliveryTimeout(BroadcastRecord r, long number, String process) {
    timeouts.schedule(() -> {
      synchronized (this) {
        if (!awaitingFinish || active != r || delivery != number) return;
        awaitingFinish = false;
        awaitingProcess = null;
      }
      System.err.println("E/ActivityManager: ANR in " + process + ", Reason: Broadcast of " + r.intent
          + " (timeout " + timeoutMillis(r) + " ms)");
      scheduleNext();
    }, timeoutMillis(r), java.util.concurrent.TimeUnit.MILLISECONDS);
  }

  /** finishReceiverActiveLocked(DELIVERY_FAILURE): the delivery `number` of `r` is skipped. */
  private void deliveryFailed(BroadcastRecord r, long number, String reason) {
    synchronized (this) {
      if (!awaitingFinish || active != r || delivery != number) return;
      awaitingFinish = false;
      awaitingProcess = null;
    }
    System.err.println("W/BroadcastQueue: " + reason + " for " + r.intent);
    scheduleNext();
  }

  BroadcastQueue(PackageService packages) {
    this.packages = packages;
  }

  private ProcessList processes;

  /** The application's other processes (ADR-011): receivers there are called there. */
  void setProcessList(ProcessList processes) {
    this.processes = processes;
    processes.addDeathListener(this::processDied);
  }

  /**
   * appDiedLocked for broadcasts (removeReceiverLocked of each ReceiverList of the process, then
   * BroadcastQueue.onApplicationCleanupLocked): its registered receivers go; a delivery waiting
   * on it is finished.
   */
  private void processDied(String key) {
    boolean advance = false;
    String process = ProcessList.nameOf(key);
    synchronized (this) {
      registered.values().removeIf(rl -> rl.app != null && key.equals(ProcessList.key(rl.app.process, rl.uid)));
      if (active != null && awaitingFinish && active.nextReceiver > 0
          && process.equals(processOf(active.receivers.get(active.nextReceiver - 1)))) {
        awaitingFinish = false;
        awaitingProcess = null;
        advance = true;
      }
    }
    if (advance) scheduleNext();
  }

  /** The process a receiver runs in: a registered one's, or a manifest one's android:process. */
  private String processOf(Object receiver) {
    if (receiver instanceof BroadcastFilter) {
      Caller app = ((BroadcastFilter) receiver).receiverList.app;
      return app != null ? app.process : packages.processName();
    }
    return ((ResolveInfo) receiver).activityInfo.processName;
  }

  /** Whether `process` is one of the application's other processes, attached (ADR-011). */
  private boolean isChild(String process) {
    return processes != null && processes.thread(process) != null;
  }

  /** Whether a manifest receiver runs in another of the application's processes (ADR-011). */
  private boolean inOwnProcess(ActivityInfo info) {
    if (processes == null || !aa.host.Processes.enabled() || info.processName == null || info.applicationInfo == null) {
      return false;
    }
    // Another package's receiver (a broadcast for it: its component or its package) goes to that
    // package's process, started if needed (ADR-012 M1 bis, as its providers and services).
    // The platform's (package "android", process "system") stay in system_server.
    if (!packages.ours(info.packageName)) return !"android".equals(info.packageName) && !"system".equals(info.processName);
    // With a system_server of its own (ADR-012 M2e), the main process is a child like the others.
    return aa.host.Processes.systemServer() || !info.processName.equals(info.applicationInfo.processName);
  }

  private boolean isSystem(int uid) {
    return uid == 0 || uid == SYSTEM_UID;
  }

  /**
   * BroadcastController.broadcastIntentLocked's isCallerSystem: the system's uids (root, system,
   * phone, bluetooth, NFC, secure element, network stack) may send protected broadcasts.
   */
  private boolean isSystemCaller(int uid) {
    switch (uid % 100000) {
      case 0: case 1000: case 1001: case 1002: case 1027: case 1068: case 1073:
        return true;
      default:
        return false;
    }
  }

  private boolean holds(int uid, String permission) {
    return isSystem(uid) || packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED;
  }

  /** IntentResolver.queryIntent for one filter, the type resolved as the caller gave it. */
  private static boolean matches(IntentFilter filter, Intent intent, String resolvedType) {
    String type = resolvedType != null ? resolvedType : intent.getType();
    return filter.match(intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(),
        "BroadcastQueue") >= 0;
  }

  // --- Registering -----------------------------------------------------------------------

  /** BroadcastController.registerReceiverWithFeature: the first matching sticky intent, or null. */
  Intent registerReceiver(String callerPackage, IIntentReceiver receiver, IntentFilter filter, String permission,
      int callingUid, int flags, Caller callerApp) {
    // BroadcastController: the caller's package must be one of its process's (getPkgList): the
    // first process's (the application and the system providers it hosts), or (ADR-012) the
    // package of the child process that calls.
    boolean ofCaller = callerPackage == null || (callerApp != null && processes != null
        ? callerPackage.equals(processes.packageOf(ProcessList.key(callerApp.process, callingUid)))
        : packages.isRunningHere(callerPackage));
    if (!isSystem(callingUid) && !ofCaller) {
      throw new SecurityException("Given caller package " + callerPackage + " is not running in process "
          + android.os.Process.myPid());
    }
    boolean onlyProtectedBroadcasts = true;
    List<Intent> stickyIntents = new ArrayList<>();
    synchronized (this) {
      for (int i = 0; i < filter.countActions(); i++) {
        String action = filter.getAction(i);
        ArrayList<Intent> list = stickies.get(action);
        if (list != null) stickyIntents.addAll(list);
        if (onlyProtectedBroadcasts) onlyProtectedBroadcasts = packages.isProtectedBroadcast(action);
      }
    }
    boolean explicitExportStateDefined = (flags & (RECEIVER_EXPORTED | RECEIVER_NOT_EXPORTED)) != 0;
    if ((flags & RECEIVER_EXPORTED) != 0 && (flags & RECEIVER_NOT_EXPORTED) != 0) {
      throw new IllegalArgumentException("Receiver can't specify both RECEIVER_EXPORTED and RECEIVER_NOT_EXPORTEDflag");
    }
    boolean requireExplicitFlag = CompatChanges.isChangeEnabled(DYNAMIC_RECEIVER_EXPLICIT_EXPORT_REQUIRED);
    if ((flags & RECEIVER_VISIBLE_TO_INSTANT_APPS) != 0 && (flags & RECEIVER_NOT_EXPORTED) != 0 && requireExplicitFlag) {
      throw new IllegalArgumentException(
          "Receiver can't specify both RECEIVER_VISIBLE_TO_INSTANT_APPS and RECEIVER_NOT_EXPORTED flag");
    }
    if (!onlyProtectedBroadcasts) {
      if (receiver == null && !explicitExportStateDefined) {
        flags |= RECEIVER_EXPORTED;
      } else if (requireExplicitFlag && !explicitExportStateDefined) {
        throw new SecurityException(callerPackage + ": One of RECEIVER_EXPORTED or RECEIVER_NOT_EXPORTED should be "
            + "specified when a receiver isn't being registered exclusively for system broadcasts");
      } else if (!requireExplicitFlag && (flags & RECEIVER_NOT_EXPORTED) == 0) {
        flags |= RECEIVER_EXPORTED;
      }
    } else if ((flags & RECEIVER_NOT_EXPORTED) == 0) {
      flags |= RECEIVER_EXPORTED;
    }
    List<Intent> allSticky = new ArrayList<>();
    for (Intent intent : stickyIntents) {
      if (matches(filter, intent, null)) allSticky.add(intent);
    }
    Intent sticky = allSticky.isEmpty() ? null : allSticky.get(0);
    if (receiver == null) return sticky;
    BroadcastFilter bf;
    synchronized (this) {
      ReceiverList rl = registered.get(receiver.asBinder());
      if (rl == null) {
        rl = new ReceiverList(receiver, callerPackage, callingUid, callerApp);
        registered.put(receiver.asBinder(), rl);
      }
      bf = new BroadcastFilter(filter, rl, permission, (flags & RECEIVER_EXPORTED) != 0);
      rl.filters.add(bf);
      // The sticky broadcasts the filter matches go to the new receiver, as broadcasts.
      for (Intent intent : allSticky) {
        List<Object> only = new ArrayList<>();
        only.add(bf);
        pending.add(new BroadcastRecord(intent, null, SYSTEM_UID, null, null, only, false, true, null, -1, null, null));
      }
    }
    scheduleNext();
    return sticky;
  }

  /** unregisterReceiver: its filters go; a delivery waiting on it is finished. */
  void unregisterReceiver(IIntentReceiver receiver) {
    boolean advance = false;
    synchronized (this) {
      ReceiverList rl = registered.remove(receiver.asBinder());
      if (rl == null) return;
      if (active != null && awaitingFinish && active.nextReceiver > 0) {
        Object current = active.receivers.get(active.nextReceiver - 1);
        if (current instanceof BroadcastFilter && ((BroadcastFilter) current).receiverList == rl) {
          awaitingFinish = false;
          awaitingProcess = null;
          advance = true;
        }
      }
    }
    if (advance) scheduleNext();
  }

  // --- Sending ---------------------------------------------------------------------------

  /** BroadcastController.broadcastIntentLocked: BROADCAST_SUCCESS once the record is queued. */
  int broadcastIntent(String callerPackage, Intent intent, String resolvedType, IIntentReceiver resultTo,
      int resultCode, String resultData, Bundle resultExtras, String[] requiredPermissions, boolean ordered,
      boolean sticky, int callingUid, int userId) {
    return broadcastIntent(callerPackage, intent, resolvedType, resultTo, resultCode, resultData, resultExtras,
        requiredPermissions, ordered, sticky, callingUid, userId, null);
  }

  int broadcastIntent(String callerPackage, Intent intent, String resolvedType, IIntentReceiver resultTo,
      int resultCode, String resultData, Bundle resultExtras, String[] requiredPermissions, boolean ordered,
      boolean sticky, int callingUid, int userId, Caller callerApp) {
    return broadcastIntent(callerPackage, intent, resolvedType, resultTo, resultCode, resultData, resultExtras,
        requiredPermissions, ordered, sticky, callingUid, userId, callerApp, Integer.MAX_VALUE);
  }

  /** `maxManifestApi`: BroadcastOptions' maximum target SDK of the manifest receivers. */
  int broadcastIntent(String callerPackage, Intent intent, String resolvedType, IIntentReceiver resultTo,
      int resultCode, String resultData, Bundle resultExtras, String[] requiredPermissions, boolean ordered,
      boolean sticky, int callingUid, int userId, Caller callerApp, int maxManifestApi) {
    if (intent == null) throw new IllegalArgumentException("Intent must not be null");
    if (intent.hasFileDescriptors()) throw new IllegalArgumentException("File descriptors passed in Intent");
    intent = new Intent(intent);
    if (userId != 0 && userId != -1 && userId != -2) {
      throw new SecurityException("Permission Denial: broadcast asks to run as user " + userId
          + " but is calling from uid " + callingUid);
    }
    String action = intent.getAction();
    // broadcastIntentLocked: the actions of SystemConfig's <allow-implicit-broadcast> (GMS images list
    // CHECKIN_COMPLETE, GSERVICES_CHANGED, c2dm's RECEIVE) still start manifest receivers.
    if (action != null && allowImplicitBroadcasts().contains(action)) intent.addFlags(FLAG_RECEIVER_INCLUDE_BACKGROUND);
    if (!isSystemCaller(callingUid) && packages.isProtectedBroadcast(action)) {
      throw new SecurityException("Permission Denial: not allowed to send broadcast " + action + " from pid="
          + android.os.Process.myPid() + ", uid=" + callingUid);
    }
    if (sticky) {
      if (!holds(callingUid, "android.permission.BROADCAST_STICKY")) {
        throw new SecurityException("Permission Denial: broadcastIntent() requesting a sticky broadcast from pid="
            + android.os.Process.myPid() + ", uid=" + callingUid + " requires android.permission.BROADCAST_STICKY");
      }
      if (requiredPermissions != null && requiredPermissions.length > 0) {
        throw new SecurityException("Sticky broadcasts can't target permission " + requiredPermissions[0]);
      }
      if (intent.getComponent() != null) {
        throw new SecurityException("Sticky broadcasts can't target a specific component");
      }
      final Intent stickyIntent = new Intent(intent);
      synchronized (this) {
        ArrayList<Intent> list = stickies.computeIfAbsent(action, a -> new ArrayList<>());
        list.removeIf(stickyIntent::filterEquals);  // the same sticky broadcast is replaced
        list.add(stickyIntent);
      }
    }
    // Manifest receivers (collectReceiverComponents), unless registered receivers only.
    List<ResolveInfo> receivers = new ArrayList<>();
    if ((intent.getFlags() & FLAG_RECEIVER_REGISTERED_ONLY) == 0 && maxManifestApi > 0) {
      for (Object o : packages.queryIntentReceivers(intent, resolvedType, 0x400, 0).getList()) {
        ResolveInfo r = (ResolveInfo) o;
        if (r.activityInfo.applicationInfo.targetSdkVersion <= maxManifestApi) receivers.add(r);
      }
    }
    List<BroadcastFilter> registeredReceivers = new ArrayList<>();
    synchronized (this) {
      if (intent.getComponent() == null) {
        for (ReceiverList rl : registered.values()) {
          if (intent.getPackage() != null && !intent.getPackage().equals(rl.packageName)) continue;
          for (BroadcastFilter bf : rl.filters) {
            if (matches(bf.filter, intent, resolvedType)) registeredReceivers.add(bf);
          }
        }
        registeredReceivers.sort((a, b) -> Integer.compare(b.filter.getPriority(), a.filter.getPriority()));
      }
    }
    // Merge into one list, by priority, registered receivers first at equal priority.
    List<Object> merged = new ArrayList<>();
    int it = 0, ir = 0;
    while (it < receivers.size() && ir < registeredReceivers.size()) {
      if (registeredReceivers.get(ir).filter.getPriority() >= receivers.get(it).priority) {
        merged.add(registeredReceivers.get(ir++));
      } else {
        merged.add(receivers.get(it++));
      }
    }
    while (ir < registeredReceivers.size()) merged.add(registeredReceivers.get(ir++));
    while (it < receivers.size()) merged.add(receivers.get(it++));
    if (merged.isEmpty() && resultTo == null) return BROADCAST_SUCCESS;
    BroadcastRecord record = new BroadcastRecord(intent, callerPackage, callingUid, resolvedType, requiredPermissions,
        merged, ordered, false, resultTo, resultCode, resultData, resultExtras);
    record.resultToApp = callerApp;
    synchronized (this) {
      pending.add(record);
    }
    scheduleNext();
    return BROADCAST_SUCCESS;
  }

  /** finishReceiver: the receiver is done; an ordered broadcast takes its result. */
  void finishReceiver(IBinder who, int resultCode, String resultData, Bundle resultExtras, boolean resultAbort) {
    finishReceiver(who, null, resultCode, resultData, resultExtras, resultAbort);
  }

  /** The same from the process `from` (null: any): only the active receiver's process finishes it. */
  void finishReceiver(IBinder who, String from, int resultCode, String resultData, Bundle resultExtras,
      boolean resultAbort) {
    synchronized (this) {
      if (active == null || !awaitingFinish) return;
      // The processes are told apart once one of them is a child (ADR-011): in the first one, the
      // system packages it hosts keep their own process names.
      if (from != null && awaitingProcess != null && !awaitingProcess.equals(from)
          && (isChild(from) || isChild(awaitingProcess))) {
        System.err.println("W/BroadcastQueue: Ignoring finishReceiverLocked; no active broadcast for " + from);
        return;
      }
      awaitingProcess = null;
      if (active.ordered) {
        active.resultCode = resultCode;
        active.resultData = resultData;
        active.resultExtras = resultExtras;
        if (resultAbort && (active.intent.getFlags() & FLAG_RECEIVER_NO_ABORT) == 0) {
          active.nextReceiver = active.receivers.size();
        }
      }
      awaitingFinish = false;
    }
    scheduleNext();
  }

  // --- Delivering ------------------------------------------------------------------------

  /** BroadcastSkipPolicy.shouldSkipMessage, as far as one process needs it: the reason, or null. */
  private String skipReason(BroadcastRecord r, Object receiver) {
    if (receiver instanceof BroadcastFilter) {
      BroadcastFilter f = (BroadcastFilter) receiver;
      int uid = f.receiverList.uid;
      if (!f.exported && uid != r.callingUid && !isSystem(r.callingUid)) {
        return "Exported Denial: sending " + r.intent + ", action: " + r.intent.getAction() + " from "
            + r.callerPackage + " (uid=" + r.callingUid + ") due to receiver " + f.receiverList.packageName
            + " (uid " + uid + ") not specifying RECEIVER_EXPORTED";
      }
      if (f.requiredPermission != null && !holds(r.callingUid, f.requiredPermission)) {
        return "Permission Denial: broadcasting " + r.intent + " from " + r.callerPackage + " requires "
            + f.requiredPermission + " due to registered receiver";
      }
      if (r.requiredPermissions != null) {
        for (String p : r.requiredPermissions) {
          if (!holds(uid, p)) {
            return "Permission Denial: receiving " + r.intent + " to " + f.receiverList.packageName + " requires " + p
                + " due to sender " + r.callerPackage + " (uid " + r.callingUid + ")";
          }
        }
      }
      return null;
    }
    ActivityInfo info = ((ResolveInfo) receiver).activityInfo;
    int uid = info.applicationInfo.uid;
    ComponentName component = new ComponentName(info.packageName, info.name);
    if (!info.exported && uid != r.callingUid && !isSystem(r.callingUid)) {
      return "Permission Denial: broadcasting " + r.intent + " from " + r.callerPackage + " (uid=" + r.callingUid
          + ") is not exported from uid " + uid + " due to receiver " + component.flattenToShortString();
    }
    if (info.permission != null && !holds(r.callingUid, info.permission)) {
      return "Permission Denial: broadcasting " + r.intent + " from " + r.callerPackage + " (uid=" + r.callingUid
          + ") requires " + info.permission + " due to receiver " + component.flattenToShortString();
    }
    if (r.requiredPermissions != null) {
      for (String p : r.requiredPermissions) {
        if (!holds(uid, p)) {
          return "Permission Denial: receiving " + r.intent + " to " + component.flattenToShortString() + " requires "
              + p + " due to sender " + r.callerPackage + " (uid " + r.callingUid + ")";
        }
      }
    }
    // getAppStartModeLOSP(..., alwaysRestrict) for a target of Android 8 or later: implicit
    // broadcasts do not start manifest receivers.
    // BroadcastSkipPolicy.disallowBackgroundStart: a broadcast that only holders of signature
    // permissions receive (GmsCore's CHECKIN_COMPLETE, GSERVICES_CHANGED) still starts them.
    boolean implicit = (r.intent.getFlags() & FLAG_RECEIVER_EXCLUDE_BACKGROUND) != 0
        || (r.intent.getComponent() == null && r.intent.getPackage() == null
            && (r.intent.getFlags() & FLAG_RECEIVER_INCLUDE_BACKGROUND) == 0
            && !isSignaturePerm(r.requiredPermissions));
    if (info.applicationInfo.targetSdkVersion >= O && implicit) {
      return "Background execution not allowed: receiving " + r.intent + " to " + component.flattenToShortString();
    }
    return null;
  }

  /** The directories SystemConfig.readAllPermissions reads (etc/sysconfig and etc/permissions). */
  private static final String[] SYSTEM_CONFIG_DIRS = {
    "/system/etc/sysconfig", "/system/etc/permissions", "/system_ext/etc/sysconfig", "/system_ext/etc/permissions",
    "/product/etc/sysconfig", "/product/etc/permissions", "/vendor/etc/sysconfig", "/vendor/etc/permissions",
    "/odm/etc/sysconfig", "/odm/etc/permissions"
  };
  private static java.util.Set<String> allowImplicit;

  /** SystemConfig.getAllowImplicitBroadcasts: the action of each <allow-implicit-broadcast>. */
  private static synchronized java.util.Set<String> allowImplicitBroadcasts() {
    if (allowImplicit != null) return allowImplicit;
    java.util.Set<String> out = new java.util.HashSet<>();
    for (String dir : SYSTEM_CONFIG_DIRS) {
      java.io.File[] files = new java.io.File(dir).listFiles();
      if (files == null) continue;
      java.util.Arrays.sort(files);
      for (java.io.File f : files) {
        if (!f.getName().endsWith(".xml")) continue;
        try (java.io.FileReader in = new java.io.FileReader(f)) {
          org.xmlpull.v1.XmlPullParser parser =
              (org.xmlpull.v1.XmlPullParser) Reflect.callStatic(Reflect.type("android.util.Xml"), "newPullParser");
          parser.setInput(in);
          for (int e = parser.next(); e != 1 /* END_DOCUMENT */; e = parser.next()) {
            if (e != 2 /* START_TAG */ || !"allow-implicit-broadcast".equals(parser.getName())) continue;
            String action = parser.getAttributeValue(null, "action");
            if (action != null) out.add(action);
          }
        } catch (java.io.IOException | org.xmlpull.v1.XmlPullParserException e) {
          System.err.println("W/SystemConfig: Got exception parsing permissions. " + e);
        }
      }
    }
    allowImplicit = out;
    return out;
  }

  /**
   * BroadcastSkipPolicy.isSignaturePerm: every permission is declared with the signature protection
   * and without the privileged flag (PROTECTION_MASK_BASE | PROTECTION_FLAG_PRIVILEGED).
   */
  private static boolean isSignaturePerm(String[] perms) {
    if (perms == null) return false;
    Object pm = android.os.ServiceManager.getService("permissionmgr");
    if (!(pm instanceof PermissionService)) return false;
    for (int i = perms.length - 1; i >= 0; i--) {
      android.content.pm.PermissionInfo pi = ((PermissionService) pm).getPermissionInfo(perms[i], "android", 0);
      if (pi == null) return false;
      if ((pi.protectionLevel & (0xf | 0x10)) != 2) return false;  // PROTECTION_SIGNATURE
    }
    return true;
  }

  /** The process's ApplicationThread, set when the application attaches. */
  private static Object thread() {
    return ActivityTaskService.sApplicationThread;
  }

  /**
   * Delivers the active record's receivers until one has to finish first (scheduleReceiverWarmLocked),
   * then the next records; a record ends with its result receiver (scheduleResultTo).
   */
  private void scheduleNext() {
    while (true) {
      BroadcastRecord r;
      Object receiver;
      int index;
      synchronized (this) {
        if (awaitingFinish) return;
        if (active == null) {
          active = pending.poll();
          if (active == null) return;
        }
        r = active;
        if (r.nextReceiver >= r.receivers.size()) {
          active = null;
          receiver = null;
          index = -1;
        } else {
          index = r.nextReceiver++;
          receiver = r.receivers.get(index);
        }
      }
      Object thread = thread();
      if (thread == null) {
        System.err.println("W/BroadcastQueue: [AnyAndroid] diffusion sans processus attaché : " + r.intent);
        synchronized (this) {
          active = null;
        }
        continue;
      }
      if (receiver == null) {
        if (r.resultTo != null) {
          Reflect.call(r.resultToApp != null ? r.resultToApp.thread : thread, "scheduleRegisteredReceiver", r.resultTo, r.intent, r.resultCode, r.resultData,
              r.resultExtras, false, r.initialSticky, true, 0, PROCESS_STATE_TOP, INVALID_UID, null);
        }
        continue;
      }
      String skip = skipReason(r, receiver);
      if (skip != null) {
        System.err.println("W/BroadcastQueue: " + skip);
        continue;
      }
      boolean assumeDelivered = r.isAssumedDelivered(index);
      final long number;
      final String process = processOf(receiver);
      synchronized (this) {
        number = ++delivery;
        if (!assumeDelivered) {
          awaitingFinish = true;
          awaitingProcess = process;
        }
      }
      final BroadcastRecord record = r;
      Intent receiverIntent = new Intent(r.intent);
      if (receiver instanceof BroadcastFilter) {
        ReceiverList rl = ((BroadcastFilter) receiver).receiverList;
        if (!assumeDelivered) startDeliveryTimeout(record, number, process);
        Reflect.call(rl.app != null ? rl.app.thread : thread, "scheduleRegisteredReceiver", rl.receiver,
            receiverIntent, r.resultCode, r.resultData, r.resultExtras, r.ordered, r.initialSticky, assumeDelivered, 0,
            PROCESS_STATE_TOP, INVALID_UID, null);
      } else {
        ActivityInfo info = ((ResolveInfo) receiver).activityInfo;
        receiverIntent.setComponent(new ComponentName(info.packageName, info.name));
        if (inOwnProcess(info)) {
          // processCurBroadcastLocked in the receiver's own process, started first if needed
          // (BroadcastQueueImpl's startProcessLocked, then the delivery once attached).
          processes.whenAttached(info.processName, info.packageName, () -> {
            startDeliveryTimeout(record, number, process);
            Reflect.call(processes.thread(info.processName, info.packageName), "scheduleReceiver", receiverIntent, info, null,
                record.resultCode, record.resultData, record.resultExtras, record.ordered, false, 0, PROCESS_STATE_TOP,
                INVALID_UID, null);
          }, () -> deliveryFailed(record, number, "startProcessLocked failed"));
        } else {
          startDeliveryTimeout(record, number, process);
          Reflect.call(thread, "scheduleReceiver", receiverIntent, info, null, r.resultCode, r.resultData,
              r.resultExtras, r.ordered, false, 0, PROCESS_STATE_TOP, INVALID_UID, null);
        }
      }
      if (!assumeDelivered) return;
    }
  }
}
