package aa.host.services;

import aa.host.Reflect;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ParceledListSlice;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import android.os.IBinder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Started services of the application: com.android.server.am.ActiveServices of
 * android-17.0.0_r1, for the one process AnyAndroid runs.
 *
 * <p>What is reproduced: startServiceLocked for an explicit intent of the application
 * (retrieveServiceLocked through the package manager; a service not found gives null), the
 * creation of the ServiceRecord and of its token, IApplicationThread.scheduleCreateService the
 * first time (realStartServiceLocked), then scheduleServiceArgs with a new start id each time
 * (sendServiceArgsLocked); stopServiceToken, which only stops when the start id is the last one
 * delivered (or negative), and stopService; both end with scheduleStopService
 * (bringDownServiceLocked). serviceDoneExecuting is accepted (no ANR timeouts here).
 *
 * <p>Foreground (setServiceForegroundInnerLocked): startForeground needs a notification and,
 * from target SDK 28, FOREGROUND_SERVICE; the type must be a subset of the manifest's and pass
 * the framework's ForegroundServiceTypePolicy (a missing type from target SDK 34 is refused);
 * the notification is posted by the notification service with FLAG_FOREGROUND_SERVICE
 * (applyForegroundServiceNotificationLocked). stopForeground removes it (STOP_FOREGROUND_REMOVE)
 * or leaves it without the flag; stopping the service cancels it.
 *
 * <p>Bound services (bindServiceLocked, publishServiceLocked, removeConnectionLocked): a binding
 * (IntentBindRecord, one per distinct intent, its token passed to scheduleBindService and back
 * to publishService as Android 17 does) asks the service for its binder once, onBind's answer is
 * given to every connection of that intent (IServiceConnection.connected), later connections
 * get it at once; BIND_AUTO_CREATE creates the service, which then lives while a started
 * request or an auto-create connection remains (bringDownServiceIfNeededLocked); the last
 * unbind of an intent calls onUnbind (scheduleUnbindService), and onRebind follows when it
 * asked for it (unbindFinished). A service brought down tells its connections they are dead.
 *
 * <p>A service of a system package runs here too, its package prepared first (preparePackage).
 * Not done: their own process (they share this one),
 * restarts of sticky services (the process never dies under them), the foreground-service
 * deadlines (startForegroundService without startForeground, short services), the deferral of
 * the notification, the background start restrictions, implicit intents (refused by
 * ContextImpl.validateServiceIntent since Android 5 anyway).
 */
final class ActiveServices {
  /** ActivityManager.PROCESS_STATE_TOP: the application's process is the one in front. */
  private static final int PROCESS_STATE_TOP = 2;
  /** ActivityManagerService.STOCK_PM_FLAGS: GET_SHARED_LIBRARY_FILES. */
  private static final long STOCK_PM_FLAGS = 0x400;

  /** Context.BIND_AUTO_CREATE. */
  private static final long BIND_AUTO_CREATE = 0x1;

  /** IntentBindRecord: the binding of one intent of a service; its token is the record itself. */
  static final class IntentBindRecord extends Binder {
    final ServiceRecord service;
    final Intent intent;
    final List<ConnectionRecord> connections = new ArrayList<>();
    IBinder binder;
    boolean requested;
    boolean received;
    boolean hasBound;
    boolean doRebind;

    IntentBindRecord(ServiceRecord service, Intent intent) {
      this.service = service;
      this.intent = intent;
    }
  }

  /** ConnectionRecord: one bindService call of a client. */
  static final class ConnectionRecord {
    final IntentBindRecord binding;
    final android.app.IServiceConnection conn;
    final long flags;

    ConnectionRecord(IntentBindRecord binding, android.app.IServiceConnection conn, long flags) {
      this.binding = binding;
      this.conn = conn;
      this.flags = flags;
    }
  }

  /** ServiceRecord, as far as a started or bound service needs it. */
  static final class ServiceRecord {
    final ComponentName name;
    final ServiceInfo serviceInfo;
    final IBinder token = new Binder();
    final List<IntentBindRecord> bindings = new ArrayList<>();
    boolean created;
    boolean startRequested;
    int lastStartId;
    boolean isForeground;
    int foregroundId;
    android.app.Notification foregroundNoti;
    int foregroundServiceType;
    /** ServiceRecord.pendingStarts: the starts not yet delivered. */
    final List<Object> pendingStarts = new ArrayList<>();

    /** ServiceRecord.createRealTime: when it was created (SystemClock.elapsedRealtime). */
    final long createRealTime = android.os.SystemClock.elapsedRealtime();

    ServiceRecord(ComponentName name, ServiceInfo serviceInfo) {
      this.name = name;
      this.serviceInfo = serviceInfo;
    }
  }

  /**
   * getRunningServiceInfoLocked for a caller without INTERACT_ACROSS_USERS: the services of its
   * uid that run (makeRunningServiceInfoLocked: started, foreground, clients), at most maxNum.
   */
  synchronized List<android.app.ActivityManager.RunningServiceInfo> runningServices(int maxNum, int callingUid) {
    List<android.app.ActivityManager.RunningServiceInfo> out = new ArrayList<>();
    for (ServiceRecord r : byName.values()) {
      if (out.size() >= maxNum) break;
      if (!r.created || r.serviceInfo.applicationInfo == null || r.serviceInfo.applicationInfo.uid != callingUid) continue;
      android.app.ActivityManager.RunningServiceInfo info = new android.app.ActivityManager.RunningServiceInfo();
      info.service = r.name;
      info.pid = android.os.Process.myPid();
      info.uid = r.serviceInfo.applicationInfo.uid;
      info.process = r.serviceInfo.processName;
      info.foreground = r.isForeground;
      info.activeSince = r.createRealTime;
      info.started = r.startRequested;
      int clients = 0;
      for (IntentBindRecord b : r.bindings) clients += b.connections.size();
      info.clientCount = clients;
      info.lastActivityTime = r.createRealTime;
      info.flags = (r.startRequested ? 1 : 0) | (r.isForeground ? 2 : 0);  // FLAG_STARTED, FLAG_FOREGROUND
      out.add(info);
    }
    return out;
  }

  /** Notification.FLAG_FOREGROUND_SERVICE; Service.STOP_FOREGROUND_REMOVE, STOP_FOREGROUND_DETACH. */
  private static final int FLAG_FOREGROUND_SERVICE = 0x40;
  private static final int STOP_FOREGROUND_REMOVE = 1;
  private static final int STOP_FOREGROUND_DETACH = 2;
  /** ServiceInfo.FOREGROUND_SERVICE_TYPE_MANIFEST, FOREGROUND_SERVICE_TYPE_SHORT_SERVICE. */
  private static final int FOREGROUND_SERVICE_TYPE_MANIFEST = -1;
  private static final int FOREGROUND_SERVICE_TYPE_SHORT_SERVICE = 0x800;
  /** ForegroundServiceTypePolicy.FGS_TYPE_POLICY_CHECK_*. */
  private static final int FGS_TYPE_POLICY_CHECK_DEPRECATED = 2;
  private static final int FGS_TYPE_POLICY_CHECK_DISABLED = 3;
  private static final int FGS_TYPE_POLICY_CHECK_PERMISSION_DENIED_PERMISSIVE = 4;
  private static final int FGS_TYPE_POLICY_CHECK_PERMISSION_DENIED_ENFORCED = 5;

  private final PackageService packages;
  private boolean systemExemptedReady;
  private final NotificationService notifications;
  private final Map<ComponentName, ServiceRecord> byName = new HashMap<>();
  /** mServiceConnections: the connections of each client's IServiceConnection binder. */
  private final Map<IBinder, List<ConnectionRecord>> connections = new HashMap<>();
  private long bindSeq;

  /**
   * Prepares the package of another application's service before ActivityThread creates it
   * (ActivityService.preparePackage: its data directories, its uid, its place in the process).
   */
  private java.util.function.Consumer<android.content.pm.ApplicationInfo> packagePreparer;

  private ProcessList processes;

  /** The application's other processes (ADR-011): where a service of another android:process runs. */
  void setProcessList(ProcessList processes) {
    this.processes = processes;
    processes.addDeathListener(this::processDied);
    processes.addDeathListener(name -> removeDeadConnections());
  }

  /**
   * IServiceConnection.connected for one connection. As publishServiceLocked and
   * killServicesLocked do, a failure (the client's process has died) is logged and does not
   * reach the service's process: a dead client would otherwise make every publication fail.
   */
  private static void connected(android.app.IServiceConnection conn, ComponentName name, IBinder service, boolean dead) {
    try {
      Reflect.call(conn, "connected", name, service, null, dead);
    } catch (RuntimeException e) {
      System.err.println("W/ActivityManager: Failure sending service " + name.flattenToShortString() + " to connection "
          + conn.asBinder() + ": " + e);
    }
  }

  /**
   * cleanUpApplicationRecordLocked for the connections of a process that died: each connection
   * whose client is gone is removed, as its process would have unbound it (onUnbind, then the
   * service brought down if nothing else keeps it).
   */
  private void removeDeadConnections() {
    List<android.app.IServiceConnection> dead = new ArrayList<>();
    synchronized (byName) {
      for (Map.Entry<IBinder, List<ConnectionRecord>> e : connections.entrySet()) {
        if (!e.getValue().isEmpty() && !e.getKey().isBinderAlive()) dead.add(e.getValue().get(0).conn);
      }
    }
    for (android.app.IServiceConnection conn : dead) unbindService(conn);
  }

  /** Whether the service runs in a process of the application other than its first (ADR-011). */
  private boolean inOwnProcess(ServiceRecord r) {
    ServiceInfo si = r.serviceInfo;
    if (processes == null || !aa.host.Processes.enabled() || si.processName == null || si.applicationInfo == null) {
      return false;
    }
    // Another package's service runs in that package's process (ADR-012).
    // With a system_server of its own (ADR-012 M2e), the main process is a child like the others.
    return !packages.ours(si.packageName) || aa.host.Processes.systemServer()
        || !si.processName.equals(si.applicationInfo.processName);
  }

  /** The IApplicationThread of the service's process (null: that process is not attached yet). */
  private Object threadOf(ServiceRecord r) {
    return inOwnProcess(r) ? processes.thread(r.serviceInfo.processName, r.serviceInfo.packageName) : thread();
  }

  /** appDiedLocked for services: those of the dead process are no longer created; clients are told. */
  private void processDied(String key) {
    List<ServiceRecord> dead = new ArrayList<>();
    synchronized (byName) {
      for (ServiceRecord r : byName.values()) {
        if (r.created && inOwnProcess(r)
            && key.equals(ProcessList.key(r.serviceInfo.processName, r.serviceInfo.applicationInfo.uid))) {
          dead.add(r);
        }
      }
    }
    for (ServiceRecord r : dead) {
      List<ConnectionRecord> conns = new ArrayList<>();
      synchronized (byName) {
        r.created = false;
        for (IntentBindRecord b : r.bindings) {
          conns.addAll(b.connections);
          b.requested = false;
          b.received = false;
          b.hasBound = false;
          b.binder = null;
        }
      }
      for (ConnectionRecord c : conns) {
        connected(c.conn, r.name, null, true);  // dead: the binder is gone
      }
      // scheduleServiceRestartLocked: a service its auto-create connections still hold comes
      // back after SERVICE_RESTART_DURATION (1 s), its process started again; its bindings are
      // asked again and its clients connected anew.
      boolean restart;
      synchronized (byName) {
        restart = hasAutoCreateConnections(r);
      }
      if (restart) {
        System.err.println("W/ActivityManager: Scheduling restart of crashed service " + r.name.flattenToShortString()
            + " in 1000ms");
        restarts.schedule(() -> bringUp(r), 1000, java.util.concurrent.TimeUnit.MILLISECONDS);
      }
    }
  }

  private static final java.util.concurrent.ScheduledExecutorService restarts =
      java.util.concurrent.Executors.newSingleThreadScheduledExecutor(task -> {
        Thread t = new Thread(task, "ServiceRestart");
        t.setDaemon(true);
        return t;
      });

  void setPackagePreparer(java.util.function.Consumer<android.content.pm.ApplicationInfo> preparer) {
    this.packagePreparer = preparer;
  }

  ActiveServices(PackageService packages, NotificationService notifications) {
    this.packages = packages;
    this.notifications = notifications;
    if (notifications != null) notifications.setActiveServices(this);
  }

  /** The process's ApplicationThread, set when the application attaches. */
  private static Object thread() {
    Object thread = ActivityTaskService.sApplicationThread;
    if (thread == null) throw new IllegalStateException("[AnyAndroid] service démarré avant l'attachement du processus");
    return thread;
  }

  /** startServiceLocked: the component started, or null when no such service exists. */
  ComponentName startService(Intent service, String resolvedType, boolean fgRequired, String callingPackage) {
    ServiceRecord r = retrieveService(service, resolvedType);
    if (r == null) {
      System.err.println("W/ActivityManager: Unable to start service " + service + " U=0: not found");
      return null;
    }
    ComponentName name = r.name;
    int startId;
    synchronized (byName) {
      r.startRequested = true;
      startId = ++r.lastStartId;
    }
    // ServiceRecord.StartItem: taskRemoved false, the start id, no flags (first delivery); sent
    // once the service is created (sendServiceArgsLocked after realStartServiceLocked).
    Object args = Reflect.newInstance(Reflect.type("android.app.ServiceStartArgs"), false, startId, 0, service);
    synchronized (byName) {
      r.pendingStarts.add(args);
    }
    bringUp(r);
    sendServiceArgs(r);
    return name;
  }

  /** sendServiceArgsLocked: the starts waiting for the created service. */
  private void sendServiceArgs(ServiceRecord r) {
    List<Object> list;
    Object thread;
    synchronized (byName) {
      thread = r.created ? threadOf(r) : null;
      if (thread == null || r.pendingStarts.isEmpty()) return;
      list = new ArrayList<>(r.pendingStarts);
      r.pendingStarts.clear();
    }
    Reflect.call(thread, "scheduleServiceArgs", r.token, new ParceledListSlice<>(list));
  }

  /** retrieveServiceLocked: the record of the service the intent names, created when needed. */
  private ServiceRecord retrieveService(Intent service, String resolvedType) {
    ServiceInfo info = packages.resolveService(service, resolvedType, STOCK_PM_FLAGS);
    if (info == null) return null;
    ComponentName name = new ComponentName(info.packageName, info.name);
    synchronized (byName) {
      ServiceRecord r = byName.get(name);
      if (r == null) {
        r = new ServiceRecord(name, info);
        byName.put(name, r);
      }
      return r;
    }
  }

  /**
   * bringUpServiceLocked and realStartServiceLocked: scheduleCreateService the first time, then
   * the bindings already asked for (requestServiceBindingsLocked).
   */
  private void bringUp(ServiceRecord r) {
    // A service of another process of the application: that process first (startProcessLocked),
    // then this again once it is attached.
    if (inOwnProcess(r) && processes.thread(r.serviceInfo.processName, r.serviceInfo.packageName) == null) {
      processes.whenAttached(r.serviceInfo.processName, r.serviceInfo.packageName, () -> {
        bringUp(r);
        sendServiceArgs(r);
      }, null);
      return;
    }
    List<IntentBindRecord> toRequest = new ArrayList<>();
    synchronized (byName) {
      if (r.created) return;
      r.created = true;
      for (IntentBindRecord b : r.bindings) {
        if (!b.requested && !b.connections.isEmpty()) toRequest.add(b);
      }
    }
    // A system package's service runs here (one process): its package is prepared as for its
    // activities, else its Application would find no data directory and an unknown uid.
    if (packagePreparer != null && !packages.ours(r.serviceInfo.packageName)) {
      packagePreparer.accept(r.serviceInfo.applicationInfo);
    }
    Object compat = Reflect.getStatic(Reflect.type("android.content.res.CompatibilityInfo"), "DEFAULT_COMPATIBILITY_INFO");
    Reflect.call(threadOf(r), "scheduleCreateService", r.token, r.serviceInfo, compat, PROCESS_STATE_TOP);
    for (IntentBindRecord b : toRequest) requestServiceBinding(b, false);
  }

  /** requestServiceBindingLocked: asks the service for the binder of an intent (onBind or onRebind). */
  private void requestServiceBinding(IntentBindRecord b, boolean rebind) {
    long seq;
    synchronized (byName) {
      if (!b.service.created || (b.requested && !rebind) || b.connections.isEmpty()) return;
      b.requested = true;
      b.hasBound = true;
      b.doRebind = false;
      seq = ++bindSeq;
    }
    Reflect.call(threadOf(b.service), "scheduleBindService", b.service.token, b, b.intent, rebind, PROCESS_STATE_TOP, seq);
  }

  /** Whether a connection with BIND_AUTO_CREATE keeps the service alive (hasAutoCreateConnections). */
  private static boolean hasAutoCreateConnections(ServiceRecord r) {
    for (IntentBindRecord b : r.bindings) {
      for (ConnectionRecord c : b.connections) {
        if ((c.flags & BIND_AUTO_CREATE) != 0) return true;
      }
    }
    return false;
  }

  /** bringDownServiceIfNeededLocked: neither started nor kept by an auto-create connection. */
  private void bringDownIfNeeded(ServiceRecord r) {
    synchronized (byName) {
      if (r.startRequested || hasAutoCreateConnections(r)) return;
      if (byName.get(r.name) != r) return;
      byName.remove(r.name);
    }
    bringDown(r);
  }

  /** stopServiceToken: stops only for the last start id delivered (or a negative one). */
  boolean stopServiceToken(ComponentName className, IBinder token, int startId) {
    ServiceRecord r;
    synchronized (byName) {
      r = className == null ? null : byName.get(className);
      if (r == null || r.token != token) return false;
      if (startId >= 0 && r.lastStartId != startId) return false;
      r.startRequested = false;
    }
    bringDownIfNeeded(r);
    return true;
  }

  /**
   * bringDownServiceLocked: its connections learn it is dead (connected with dead true), its
   * bound intents are unbound, the foreground notification goes, then the service is stopped.
   */
  private void bringDown(ServiceRecord r) {
    List<ConnectionRecord> conns = new ArrayList<>();
    List<IntentBindRecord> bound = new ArrayList<>();
    boolean created;
    synchronized (byName) {
      created = r.created;
      for (IntentBindRecord b : r.bindings) {
        conns.addAll(b.connections);
        if (b.hasBound) bound.add(b);
        b.hasBound = false;
        b.requested = false;
        b.received = false;
        b.binder = null;
      }
    }
    for (ConnectionRecord c : conns) {
      connected(c.conn, r.name, null, true);
    }
    if (!created) return;
    for (IntentBindRecord b : bound) {
      Reflect.call(threadOf(r), "scheduleUnbindService", r.token, b, b.intent);
    }
    cancelForegroundNotification(r);
    Reflect.call(threadOf(r), "scheduleStopService", r.token);
  }

  // --- Bound services ------------------------------------------------------------------------

  /**
   * bindServiceLocked: 1 once the connection is recorded, 0 when the service does not exist.
   * The binder comes at once when the intent already has one, else after onBind.
   */
  int bindService(Intent service, String resolvedType, android.app.IServiceConnection conn, long flags) {
    if (conn == null) throw new IllegalArgumentException("connection is null");
    ServiceRecord r = retrieveService(service, resolvedType);
    if (r == null) {
      System.err.println("W/ActivityManager: Unable to start service " + service + " U=0: not found");
      return 0;
    }
    IntentBindRecord b;
    ConnectionRecord c;
    IBinder ready;
    synchronized (byName) {
      b = null;
      for (IntentBindRecord existing : r.bindings) {
        if (existing.intent.filterEquals(service)) b = existing;
      }
      if (b == null) {
        b = new IntentBindRecord(r, new Intent(service));
        r.bindings.add(b);
      }
      c = new ConnectionRecord(b, conn, flags);
      b.connections.add(c);
      connections.computeIfAbsent(conn.asBinder(), k -> new ArrayList<>()).add(c);
      ready = r.created && b.received ? b.binder : null;
    }
    if ((flags & BIND_AUTO_CREATE) != 0) bringUp(r);
    boolean received;
    synchronized (byName) {
      received = r.created && b.received;
    }
    if (received) {
      connected(conn, r.name, ready, false);
      boolean rebind;
      synchronized (byName) {
        rebind = b.connections.size() == 1 && b.doRebind;
      }
      if (rebind) requestServiceBinding(b, true);
    } else {
      requestServiceBinding(b, false);
    }
    return 1;
  }

  /** publishServiceLocked: onBind's binder, given to every connection of that intent. */
  void publishService(IBinder token, IBinder bindToken, IBinder service) {
    if (!(bindToken instanceof IntentBindRecord)) return;
    IntentBindRecord b = (IntentBindRecord) bindToken;
    List<ConnectionRecord> targets = new ArrayList<>();
    synchronized (byName) {
      if (b.service.token != token || b.received) return;
      // A service of another process (android:process): its calls as on a binder thread of
      // that process (ProcessBinder).
      String own = b.service.serviceInfo.applicationInfo.processName;
      String process = b.service.serviceInfo.processName;
      // Not for a service that runs in a process of its own (ADR-011, --processes).
      if (service != null && process != null && !process.equals(own) && !inOwnProcess(b.service)) {
        service = new ProcessBinder(service, process);
      }
      b.binder = service;
      b.requested = true;
      b.received = true;
      targets.addAll(b.connections);
    }
    for (ConnectionRecord c : targets) {
      connected(c.conn, b.service.name, service, false);
    }
  }

  /**
   * unbindServiceLocked and removeConnectionLocked: false for an unknown connection; the last
   * connection of an intent calls onUnbind; the service goes when nothing keeps it.
   */
  boolean unbindService(android.app.IServiceConnection conn) {
    List<ConnectionRecord> list;
    synchronized (byName) {
      list = conn == null ? null : connections.remove(conn.asBinder());
    }
    if (list == null) return false;
    for (ConnectionRecord c : list) {
      IntentBindRecord b = c.binding;
      boolean unbind;
      synchronized (byName) {
        b.connections.remove(c);
        unbind = b.connections.isEmpty() && b.hasBound && b.service.created;
        if (unbind) {
          b.hasBound = false;
          b.doRebind = false;
        }
      }
      if (unbind) Reflect.call(threadOf(b.service), "scheduleUnbindService", b.service.token, b, b.intent);
      if ((c.flags & BIND_AUTO_CREATE) != 0) bringDownIfNeeded(b.service);
    }
    return true;
  }

  /** unbindFinished: onUnbind asked for onRebind, given at the intent's next connection. */
  void unbindFinished(IBinder token, IBinder bindToken) {
    if (!(bindToken instanceof IntentBindRecord)) return;
    IntentBindRecord b = (IntentBindRecord) bindToken;
    boolean rebindNow;
    synchronized (byName) {
      if (b.service.token != token) return;
      rebindNow = !b.connections.isEmpty();
      if (!rebindNow) b.doRebind = true;
    }
    if (rebindNow) requestServiceBinding(b, true);
  }

  /** cancelForegroundNotificationLocked: unless another foreground service shares its id. */
  private void cancelForegroundNotification(ServiceRecord r) {
    android.app.Notification noti;
    int id;
    synchronized (byName) {
      noti = r.foregroundNoti;
      id = r.foregroundId;
      for (ServiceRecord other : byName.values()) {
        if (other != r && other.isForeground && other.foregroundId == id) return;
      }
      r.isForeground = false;
    }
    if (noti != null && notifications != null) {
      notifications.cancelNotificationInternal(r.name.getPackageName(), null, id, 0, 0);
    }
  }

  /**
   * applyForegroundServiceNotificationLocked: a notification without tag whose id is a
   * foreground service's of the package becomes that service's (FLAG_FOREGROUND_SERVICE).
   */
  boolean applyForegroundServiceNotification(android.app.Notification notification, String tag, int id, String pkg) {
    if (tag != null) return false;
    synchronized (byName) {
      for (ServiceRecord r : byName.values()) {
        if (r.isForeground && r.foregroundId == id && pkg.equals(r.name.getPackageName())) {
          notification.flags |= FLAG_FOREGROUND_SERVICE;
          r.foregroundNoti = notification;
          return true;
        }
      }
    }
    return false;
  }

  /** setServiceForegroundLocked then setServiceForegroundInnerLocked (startForeground, stopForeground). */
  void setServiceForeground(ComponentName className, IBinder token, int id, android.app.Notification notification,
      int flags, int foregroundServiceType) {
    ServiceRecord r;
    synchronized (byName) {
      r = className == null ? null : byName.get(className);
    }
    if (r == null || r.token != token) return;  // findServiceLocked: not this service
    String pkg = r.name.getPackageName();
    int uid = r.serviceInfo.applicationInfo.uid;
    int targetSdk = r.serviceInfo.applicationInfo.targetSdkVersion;
    if (id != 0) {
      if (notification == null) throw new IllegalArgumentException("null notification");
      if (targetSdk >= 28 && packages.checkUidPermission("android.permission.FOREGROUND_SERVICE", uid) != 0) {
        throw new SecurityException("Permission Denial: startForeground from pid=" + android.os.Process.myPid() + ", uid="
            + uid + " requires android.permission.FOREGROUND_SERVICE");
      }
      int manifestType = r.serviceInfo.getForegroundServiceType();
      int startType = foregroundServiceType;
      if (foregroundServiceType == FOREGROUND_SERVICE_TYPE_MANIFEST) foregroundServiceType = manifestType;
      if ((foregroundServiceType & manifestType) != foregroundServiceType) {
        throw new IllegalArgumentException("foregroundServiceType " + String.format("0x%08X", foregroundServiceType)
            + " is not a subset of foregroundServiceType attribute " + String.format("0x%08X", manifestType)
            + " in service element of manifest file");
      }
      if ((foregroundServiceType & FOREGROUND_SERVICE_TYPE_SHORT_SERVICE) != 0
          && foregroundServiceType != FOREGROUND_SERVICE_TYPE_SHORT_SERVICE) {
        System.err.println("W/ActiveServices: startForeground(): FOREGROUND_SERVICE_TYPE_SHORT_SERVICE is combined with "
            + "other types. SHORT_SERVICE will be ignored.");
        foregroundServiceType &= ~FOREGROUND_SERVICE_TYPE_SHORT_SERVICE;
      }
      validateForegroundServiceType(r, foregroundServiceType, startType, uid, targetSdk);
      synchronized (byName) {
        r.isForeground = true;
        r.foregroundId = id;
        r.foregroundNoti = notification;
        r.foregroundServiceType = foregroundServiceType;
      }
      // ServiceRecord.postNotification: posted as the application, by its foreground service.
      if (notifications != null) {
        notifications.enqueueNotificationInternal(pkg, pkg, uid, android.os.Process.myPid(), null, id, notification, 0,
            true);
      }
    } else {
      boolean wasForeground;
      int oldId;
      synchronized (byName) {
        wasForeground = r.isForeground;
        oldId = r.foregroundId;
        if (wasForeground) r.isForeground = false;
      }
      if (!wasForeground) return;
      if ((flags & STOP_FOREGROUND_REMOVE) != 0) {
        if (notifications != null) notifications.cancelNotificationInternal(pkg, null, oldId, 0, 0);
        synchronized (byName) {
          r.foregroundId = 0;
          r.foregroundNoti = null;
        }
      } else if (targetSdk >= 21) {
        if (notifications != null) notifications.removeForegroundServiceFlag(pkg, oldId, 0);
        if ((flags & STOP_FOREGROUND_DETACH) != 0) {
          synchronized (byName) {
            r.foregroundId = 0;
            r.foregroundNoti = null;
          }
        }
      }
    }
  }

  /**
   * validateForegroundServiceType with the framework's ForegroundServiceTypePolicy (its
   * permissions, its compatibility changes for the application's target SDK), with the exemptions
   * that ActiveServices adds to it for the type systemExempted.
   */
  private void validateForegroundServiceType(ServiceRecord r, int type, int startType, int uid, int targetSdk) {
    android.content.Context context = android.app.ActivityThread.currentSystemContext();
    if (context == null) return;  // no ActivityThread (host self-tests): no policy to ask
    synchronized (byName) {
      if (!systemExemptedReady) {  // systemServicesReady
        SystemExemptedFgsTypePermission.init(packages);
        systemExemptedReady = true;
      }
    }
    Class<?> policyClass = Reflect.type("android.app.ForegroundServiceTypePolicy");
    Object policy = Reflect.callStatic(policyClass, "getDefaultPolicy");
    Object info = Reflect.call(policy, "getForegroundServiceTypePolicyInfo", type, 0);
    int code = (Integer) Reflect.call(policy, "checkForegroundServiceTypePolicy", context, r.name.getPackageName(), uid,
        android.os.Process.myPid(), true, info);
    String label = (String) Reflect.callStatic(Reflect.type("android.content.pm.ServiceInfo"),
        "foregroundServiceTypeToLabel", type);
    String caller = " callerApp=ProcessRecord{" + r.serviceInfo.processName + "} targetSDK=" + targetSdk;
    switch (code) {
      case FGS_TYPE_POLICY_CHECK_DEPRECATED:
      case FGS_TYPE_POLICY_CHECK_PERMISSION_DENIED_PERMISSIVE:
        System.err.println("W/ActiveServices: Starting FGS with type " + label + " code=" + code + caller);
        break;
      case FGS_TYPE_POLICY_CHECK_DISABLED:
        if (startType == FOREGROUND_SERVICE_TYPE_MANIFEST && type == 0) {
          throw (RuntimeException) Reflect.newInstance(Reflect.type("android.app.MissingForegroundServiceTypeException"),
              "Starting FGS without a type " + caller);
        }
        throw (RuntimeException) Reflect.newInstance(Reflect.type("android.app.InvalidForegroundServiceTypeException"),
            "Starting FGS with type " + label + caller + " has been prohibited");
      case FGS_TYPE_POLICY_CHECK_PERMISSION_DENIED_ENFORCED:
        throw new SecurityException("Starting FGS with type " + label + caller + " requires permissions: "
            + Reflect.call(info, "toPermissionString"));
      default:
        break;
    }
  }

  /** stopServiceLocked: 1 when a started service was stopped, 0 otherwise. */
  int stopService(Intent service) {
    ServiceInfo info = packages.resolveService(service, null, STOCK_PM_FLAGS);
    ComponentName name = info == null ? null : new ComponentName(info.packageName, info.name);
    ServiceRecord r;
    synchronized (byName) {
      r = name == null ? null : byName.get(name);
      if (r == null || !r.startRequested) return 0;
      r.startRequested = false;
    }
    bringDownIfNeeded(r);
    return 1;
  }
}
