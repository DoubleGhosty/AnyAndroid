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
 * <p>Order (the lock of ActivityManagerService, held by AOSP from the start of each operation to
 * its end): what an operation decides and what it sends to the service's process are done under
 * one lock, {@link #byName}, so that a process never receives a binding before the creation of
 * its service, nor for a service another thread has just stopped (ActivityThread ignores both,
 * and the client would wait for ever). The clients are told once the lock is released, each one
 * in order ({@link Client}): a connection of this process runs its code at once, which may take
 * the lock of another service or wait for another thread.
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
  /** Context.BIND_INCLUDE_CAPABILITIES: the service may do what its client may. */
  private static final long BIND_INCLUDE_CAPABILITIES = 0x1000;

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
    final Client client;
    final long flags;
    /** The client's. */
    final int uid = Binder.getCallingUid();

    ConnectionRecord(IntentBindRecord binding, Client client, long flags) {
      this.binding = binding;
      this.client = client;
      this.flags = flags;
    }
  }

  /**
   * The IServiceConnection of a client, for all its connections, and what it has not been told
   * yet, in order. Its notices are decided under the lock and delivered after it, by one thread
   * at a time.
   */
  static final class Client {
    final android.app.IServiceConnection conn;
    final List<ConnectionRecord> connections = new ArrayList<>();
    final java.util.ArrayDeque<Notice> notices = new java.util.ArrayDeque<>();
    boolean delivering;

    Client(android.app.IServiceConnection conn) {
      this.conn = conn;
    }
  }

  /** The arguments of one IServiceConnection.connected. */
  static final class Notice {
    final ComponentName name;
    final IBinder service;
    final boolean dead;

    Notice(ComponentName name, IBinder service, boolean dead) {
      this.name = name;
      this.service = service;
      this.dead = dead;
    }
  }

  /** What an operation leaves to do once the lock is released. */
  private static final class After {
    final java.util.Set<Client> clients = new java.util.LinkedHashSet<>();
    final List<ServiceRecord> foreground = new ArrayList<>();

    void tell(ConnectionRecord c, IBinder service, boolean dead) {
      c.client.notices.add(new Notice(c.binding.service.name, service, dead));
      clients.add(c.client);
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
    /** ServiceRecord.mStartForegroundCount, fgRequired. */
    int startForegroundCount;
    boolean fgRequired;
    /** isFgsAllowedWiu_forCapabilities: in the foreground, it may use the location, the camera and the microphone. */
    boolean whileInUse;
    /** ServiceRecord.pendingStarts: the starts not yet delivered. */
    final List<Object> pendingStarts = new ArrayList<>();
    /** The URI permissions its starts hold, by start id. */
    final java.util.TreeMap<Integer, UriGrants.Owner> startGrants = new java.util.TreeMap<>();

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
  List<android.app.ActivityManager.RunningServiceInfo> runningServices(int maxNum, int callingUid) {
    synchronized (byName) {
      return runningServicesLocked(maxNum, callingUid);
    }
  }

  private List<android.app.ActivityManager.RunningServiceInfo> runningServicesLocked(int maxNum, int callingUid) {
    List<android.app.ActivityManager.RunningServiceInfo> out = new ArrayList<>();
    for (ServiceRecord r : byName.values()) {
      if (out.size() >= maxNum) break;
      if (!r.created || r.serviceInfo.applicationInfo == null || r.serviceInfo.applicationInfo.uid != callingUid) continue;
      android.app.ActivityManager.RunningServiceInfo info = new android.app.ActivityManager.RunningServiceInfo();
      info.service = r.name;
      info.pid = inOwnProcess(r)
          ? processes.pidOf(ProcessList.key(r.serviceInfo.processName, r.serviceInfo.applicationInfo.uid))
          : android.os.Process.myPid();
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
  /** The services by name; the lock of this class (the order above). */
  private final Map<ComponentName, ServiceRecord> byName = new HashMap<>();
  /** mServiceConnections: the client of each IServiceConnection binder, with its connections. */
  private final Map<IBinder, Client> clients = new HashMap<>();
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
   * Does what an operation left, the lock released: a client another thread is telling something
   * gets its next notices from that thread, after the one it is giving.
   */
  private void finish(After after) {
    for (Client client : after.clients) {
      while (true) {
        Notice n;
        synchronized (byName) {
          if (client.delivering) break;
          n = client.notices.poll();
          if (n == null) break;
          client.delivering = true;
        }
        try {
          connected(client.conn, n.name, n.service, n.dead);
        } finally {
          synchronized (byName) {
            client.delivering = false;
          }
        }
      }
    }
    for (ServiceRecord r : after.foreground) cancelForegroundNotification(r);
  }

  /**
   * An IApplicationThread call to the service's process (one-way), under the lock. A process that
   * has just died does not receive it: its death, told next (processDied), settles its services.
   */
  private void send(ServiceRecord r, String method, Object... args) {
    Object thread = threadOf(r);
    if (thread == null) return;
    try {
      Reflect.call(thread, method, args);
    } catch (RuntimeException e) {
      if (!(e.getCause() instanceof android.os.RemoteException)) throw e;
      System.err.println("W/ActivityManager: " + method + " " + r.name.flattenToShortString() + ": " + e.getCause());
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
      for (Map.Entry<IBinder, Client> e : clients.entrySet()) {
        if (!e.getKey().isBinderAlive()) dead.add(e.getValue().conn);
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
    After after = new After();
    List<ServiceRecord> restart = new ArrayList<>();
    synchronized (byName) {
      for (ServiceRecord r : byName.values()) {
        if (!r.created || !inOwnProcess(r)
            || !key.equals(ProcessList.key(r.serviceInfo.processName, r.serviceInfo.applicationInfo.uid))) {
          continue;
        }
        r.created = false;
        for (IntentBindRecord b : r.bindings) {
          for (ConnectionRecord c : b.connections) after.tell(c, null, true);  // dead: the binder is gone
          b.requested = false;
          b.received = false;
          b.hasBound = false;
          b.binder = null;
        }
        if (hasAutoCreateConnections(r)) restart.add(r);
      }
    }
    finish(after);
    // scheduleServiceRestartLocked: a service its auto-create connections still hold comes back
    // after SERVICE_RESTART_DURATION (1 s), its process started again; its bindings are asked
    // again and its clients connected anew.
    for (ServiceRecord r : restart) {
      System.err.println("W/ActivityManager: Scheduling restart of crashed service " + r.name.flattenToShortString()
          + " in 1000ms");
      restarts.schedule(() -> bringUp(r), 1000, java.util.concurrent.TimeUnit.MILLISECONDS);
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
    instance = this;
  }

  /** The process's ApplicationThread, set when the application attaches. */
  private static Object thread() {
    Object thread = ActivityTaskService.sApplicationThread;
    if (thread == null) throw new IllegalStateException("[AnyAndroid] service démarré avant l'attachement du processus");
    return thread;
  }

  /** The URI permissions the intents of the starts give. */
  private UriGrants uriGrants;

  void setUriGrants(UriGrants grants) {
    uriGrants = grants;
  }

  /**
   * ServiceRecord.StartItem's uriPermissions, by start id: what a start's intent gave the service,
   * until that start is stopped (stopServiceToken, clearDeliveredStartsLocked).
   */
  private static void endStarts(ServiceRecord r, int upTo) {
    java.util.Iterator<java.util.Map.Entry<Integer, UriGrants.Owner>> it = r.startGrants.entrySet().iterator();
    while (it.hasNext()) {
      java.util.Map.Entry<Integer, UriGrants.Owner> e = it.next();
      if (e.getKey() > upTo) break;
      e.getValue().removeUriPermissions();
      it.remove();
    }
  }

  /** startServiceLocked: the component started, or null when no such service exists. */
  ComponentName startService(Intent service, String resolvedType, boolean fgRequired, String callingPackage,
      int callingUid) {
    ServiceInfo info = packages.resolveService(service, resolvedType, STOCK_PM_FLAGS);
    if (info == null) {
      System.err.println("W/ActivityManager: Unable to start service " + service + " U=0: not found");
      return null;
    }
    // Before the lock: a provider may have to be asked.
    UriGrants.Needed needed =
        uriGrants == null ? null : uriGrants.checkGrantFromIntent(service, callingUid, info.packageName);
    boolean inFront = ForegroundUids.top(callingUid);  // ActivityTaskService has its own lock
    ServiceRecord r;
    synchronized (byName) {
      r = record(info);
      if (needed != null) {
        UriGrants.Owner owner = uriGrants.newOwner();
        uriGrants.grant(needed, owner);
        r.startGrants.put(r.lastStartId + 1, owner);
      }
      r.startRequested = true;
      r.fgRequired = fgRequired;
      r.whileInUse |= inFront;
      // ServiceRecord.StartItem: taskRemoved false, the start id, no flags (first delivery); sent
      // once the service is created (sendServiceArgsLocked after realStartServiceLocked).
      r.pendingStarts.add(Reflect.newInstance(Reflect.type("android.app.ServiceStartArgs"), false, ++r.lastStartId, 0,
          service));
      sendServiceArgs(r);
    }
    bringUp(r);
    return r.name;
  }

  /** sendServiceArgsLocked: the starts waiting for the created service. */
  private void sendServiceArgs(ServiceRecord r) {
    if (!r.created || r.pendingStarts.isEmpty()) return;
    List<Object> list = new ArrayList<>(r.pendingStarts);
    r.pendingStarts.clear();
    send(r, "scheduleServiceArgs", r.token, new ParceledListSlice<>(list));
  }

  /** retrieveServiceLocked: the record of the service, created when needed; under the lock. */
  private ServiceRecord record(ServiceInfo info) {
    return byName.computeIfAbsent(new ComponentName(info.packageName, info.name), name -> new ServiceRecord(name, info));
  }

  /**
   * bringUpServiceLocked: the service's process first (startProcessLocked), then this again once
   * it is attached. Called without the lock: a process, a package take time to prepare. A record
   * brought down meanwhile is left alone (attachApplicationLocked: isServiceNeededLocked).
   */
  private void bringUp(ServiceRecord r) {
    while (true) {
      synchronized (byName) {
        if (r.created || byName.get(r.name) != r) return;
      }
      if (inOwnProcess(r) && threadOf(r) == null) {
        processes.whenAttached(r.serviceInfo.processName, r.serviceInfo.packageName, () -> bringUp(r), null);
        return;
      }
      // A system package's service runs here (one process): its package is prepared as for its
      // activities, else its Application would find no data directory and an unknown uid.
      if (packagePreparer != null && !packages.ours(r.serviceInfo.packageName)) {
        packagePreparer.accept(r.serviceInfo.applicationInfo);
      }
      synchronized (byName) {
        if (r.created || byName.get(r.name) != r) return;
        if (threadOf(r) != null) {
          realStart(r);
          return;
        }
      }
      // Its process has died meanwhile: another one.
    }
  }

  /**
   * realStartServiceLocked, under the lock: scheduleCreateService, then the bindings already
   * asked for (requestServiceBindingsLocked) and the starts (sendServiceArgsLocked).
   */
  private void realStart(ServiceRecord r) {
    r.created = true;
    Object compat = Reflect.getStatic(Reflect.type("android.content.res.CompatibilityInfo"), "DEFAULT_COMPATIBILITY_INFO");
    send(r, "scheduleCreateService", r.token, r.serviceInfo, compat, PROCESS_STATE_TOP);
    for (IntentBindRecord b : r.bindings) requestServiceBinding(b, false);
    sendServiceArgs(r);
  }

  /**
   * requestServiceBindingLocked, under the lock: asks the service for the binder of an intent
   * (onBind or onRebind).
   */
  private void requestServiceBinding(IntentBindRecord b, boolean rebind) {
    if (!b.service.created || (b.requested && !rebind) || b.connections.isEmpty()) return;
    b.requested = true;
    b.hasBound = true;
    b.doRebind = false;
    send(b.service, "scheduleBindService", b.service.token, b, b.intent, rebind, PROCESS_STATE_TOP, ++bindSeq);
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
  private void bringDownIfNeeded(ServiceRecord r, After after) {
    if (r.startRequested || hasAutoCreateConnections(r)) return;
    if (byName.get(r.name) != r) return;
    byName.remove(r.name);
    if (r.isForeground) ForegroundUids.changed();
    bringDown(r, after);
  }

  /** updateServiceApplicationInfoLocked. */
  void updateApplicationInfo(android.content.pm.ApplicationInfo ai) {
    synchronized (byName) {
      for (ServiceRecord r : byName.values()) if (ai.packageName.equals(r.name.getPackageName())) r.serviceInfo.applicationInfo = ai;
    }
  }

  /** bringDownDisabledPackageServicesLocked: the services of a package that leaves, whoever started or holds them. */
  void stopPackage(String packageName) {
    After after = new After();
    synchronized (byName) {
      for (ServiceRecord r : new ArrayList<>(byName.values())) {
        if (!packageName.equals(r.name.getPackageName())) continue;
        byName.remove(r.name);
        if (r.isForeground) ForegroundUids.changed();
        bringDown(r, after);
      }
    }
    finish(after);
  }

  /** stopServiceToken: stops only for the last start id delivered (or a negative one). */
  boolean stopServiceToken(ComponentName className, IBinder token, int startId) {
    After after = new After();
    synchronized (byName) {
      ServiceRecord r = className == null ? null : byName.get(className);
      if (r == null || r.token != token) return false;
      if (startId >= 0) endStarts(r, startId);
      if (startId >= 0 && r.lastStartId != startId) return false;
      r.startRequested = false;
      bringDownIfNeeded(r, after);
    }
    finish(after);
    return true;
  }

  /**
   * bringDownServiceLocked: its connections learn it is dead (connected with dead true), its
   * bound intents are unbound, the service is stopped, then its foreground notification goes.
   */
  private void bringDown(ServiceRecord r, After after) {
    endStarts(r, Integer.MAX_VALUE);
    for (IntentBindRecord b : r.bindings) {
      for (ConnectionRecord c : b.connections) after.tell(c, null, true);
      if (b.hasBound) send(r, "scheduleUnbindService", r.token, b, b.intent);
      b.hasBound = false;
      b.requested = false;
      b.received = false;
      b.binder = null;
    }
    if (!r.created) return;
    send(r, "scheduleStopService", r.token);
    r.created = false;
    after.foreground.add(r);
  }

  // --- Bound services ------------------------------------------------------------------------

  /**
   * bindServiceLocked: 1 once the connection is recorded, 0 when the service does not exist.
   * The binder comes at once when the intent already has one, else after onBind.
   */
  int bindService(Intent service, String resolvedType, android.app.IServiceConnection conn, long flags) {
    if (conn == null) throw new IllegalArgumentException("connection is null");
    ServiceInfo info = packages.resolveService(service, resolvedType, STOCK_PM_FLAGS);
    if (info == null) {
      System.err.println("W/ActivityManager: Unable to start service " + service + " U=0: not found");
      return 0;
    }
    After after = new After();
    ServiceRecord r;
    synchronized (byName) {
      r = record(info);
      IntentBindRecord b = null;
      for (IntentBindRecord existing : r.bindings) {
        if (existing.intent.filterEquals(service)) b = existing;
      }
      if (b == null) {
        b = new IntentBindRecord(r, new Intent(service));
        r.bindings.add(b);
      }
      Client client = clients.computeIfAbsent(conn.asBinder(), k -> new Client(conn));
      ConnectionRecord c = new ConnectionRecord(b, client, flags);
      b.connections.add(c);
      client.connections.add(c);
      if ((flags & BIND_INCLUDE_CAPABILITIES) != 0) ForegroundUids.changed();
      if (r.created && b.received) {
        after.tell(c, b.binder, false);
        if (b.connections.size() == 1 && b.doRebind) requestServiceBinding(b, true);
      } else {
        requestServiceBinding(b, false);  // once created: realStart asks for the others
      }
    }
    finish(after);
    if ((flags & BIND_AUTO_CREATE) != 0) bringUp(r);
    return 1;
  }

  /** publishServiceLocked: onBind's binder, given to every connection of that intent. */
  void publishService(IBinder token, IBinder bindToken, IBinder service) {
    if (!(bindToken instanceof IntentBindRecord)) return;
    IntentBindRecord b = (IntentBindRecord) bindToken;
    After after = new After();
    synchronized (byName) {
      // A service stopped before its onBind ended: nobody waits for it any more.
      if (b.service.token != token || !b.service.created || b.received) return;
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
      for (ConnectionRecord c : b.connections) after.tell(c, service, false);
    }
    finish(after);
  }

  /**
   * unbindServiceLocked and removeConnectionLocked: false for an unknown connection; the last
   * connection of an intent calls onUnbind; the service goes when nothing keeps it. The client is
   * told nothing more (LoadedApk.ServiceDispatcher.doForget).
   */
  boolean unbindService(android.app.IServiceConnection conn) {
    if (conn == null) return false;
    After after = new After();
    synchronized (byName) {
      Client client = clients.remove(conn.asBinder());
      if (client == null) return false;
      client.notices.clear();
      for (ConnectionRecord c : client.connections) {
        IntentBindRecord b = c.binding;
        b.connections.remove(c);
        if ((c.flags & BIND_INCLUDE_CAPABILITIES) != 0) ForegroundUids.changed();
        if (b.connections.isEmpty() && b.hasBound && b.service.created) {
          b.hasBound = false;
          b.doRebind = false;
          send(b.service, "scheduleUnbindService", b.service.token, b, b.intent);
        }
        if ((c.flags & BIND_AUTO_CREATE) != 0) bringDownIfNeeded(b.service, after);
      }
    }
    finish(after);
    return true;
  }

  /** unbindFinished: onUnbind asked for onRebind, given at the intent's next connection. */
  void unbindFinished(IBinder token, IBinder bindToken) {
    if (!(bindToken instanceof IntentBindRecord)) return;
    IntentBindRecord b = (IntentBindRecord) bindToken;
    synchronized (byName) {
      if (b.service.token != token) return;
      if (b.connections.isEmpty()) {
        b.doRebind = true;
      } else {
        requestServiceBinding(b, true);
      }
    }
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

  /** ActivityManagerConstants.mFgsStartForegroundTimeoutMs. */
  private static final long START_FOREGROUND_TIMEOUT_MS = 10_000;

  /**
   * setFgsRestrictionLocked at startForeground, under the lock: a service started long before, one that was in the
   * foreground already or one only bound is judged by its application at that moment (whether it is in front).
   * Not done: the clients in front of its application's other services, the activity left less than 10 seconds before.
   */
  private static void restrictWhileInUse(ServiceRecord r, boolean inFront) {
    boolean late = !r.fgRequired
        && android.os.SystemClock.elapsedRealtime() - r.createRealTime > START_FOREGROUND_TIMEOUT_MS;
    if (r.startForegroundCount++ == 0 && r.startRequested) {
      if (late) r.whileInUse = inFront;
    } else {
      r.whileInUse |= inFront;
    }
  }

  /** ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION, _CAMERA, _MICROPHONE. */
  private static final int TYPE_LOCATION = 8, TYPE_CAMERA = 0x40, TYPE_MICROPHONE = 0x80;

  private static volatile ActiveServices instance;

  /** OomAdjusterImpl.computeOomAdjLSP, getForegroundServiceCapability: what the uid's foreground services let it do. */
  static int foregroundCapabilities(int uid) {
    ActiveServices services = instance;
    if (services == null) return 0;
    int out = 0;
    synchronized (services.byName) {
      for (ServiceRecord r : services.byName.values()) {
        if (!r.isForeground || r.serviceInfo.applicationInfo.uid != uid) continue;
        out |= ForegroundUids.FOREGROUND;
        if (!r.whileInUse) continue;
        out |= ForegroundUids.AUDIO_CONTROL;
        if ((r.foregroundServiceType & TYPE_LOCATION) != 0) out |= ForegroundUids.LOCATION;
        // CAMERA_MICROPHONE_CAPABILITY_CHANGE_ID: the type counts since Android 11.
        boolean typed = r.serviceInfo.applicationInfo.targetSdkVersion >= 30;
        if (!typed || (r.foregroundServiceType & TYPE_CAMERA) != 0) out |= ForegroundUids.CAMERA;
        if (!typed || (r.foregroundServiceType & TYPE_MICROPHONE) != 0) out |= ForegroundUids.MICROPHONE;
      }
    }
    return out;
  }

  /**
   * The uids bound to the services of `uid` with BIND_INCLUDE_CAPABILITIES, which also have what these may do
   * (OomAdjusterImpl.computeServiceHostOomAdjLSP).
   */
  static java.util.Set<Integer> sharingClients(int uid) {
    java.util.Set<Integer> out = new java.util.HashSet<>();
    ActiveServices services = instance;
    if (services == null) return out;
    synchronized (services.byName) {
      for (ServiceRecord r : services.byName.values()) {
        if (r.serviceInfo.applicationInfo.uid != uid) continue;
        for (IntentBindRecord b : r.bindings) {
          for (ConnectionRecord c : b.connections) {
            if ((c.flags & BIND_INCLUDE_CAPABILITIES) != 0 && c.uid != uid) out.add(c.uid);
          }
        }
      }
    }
    return out;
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
      // Before the lock (ActivityTaskService has its own).
      boolean inFront = ForegroundUids.top(uid);
      synchronized (byName) {
        restrictWhileInUse(r, inFront);
        r.isForeground = true;
        r.foregroundId = id;
        r.foregroundNoti = notification;
        r.foregroundServiceType = foregroundServiceType;
      }
      ForegroundUids.changed();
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
        if (wasForeground) {
          r.isForeground = false;
          r.whileInUse = false;  // resetFgsRestrictionLocked
        }
      }
      if (!wasForeground) return;
      ForegroundUids.changed();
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
    if (info == null) return 0;
    After after = new After();
    synchronized (byName) {
      ServiceRecord r = byName.get(new ComponentName(info.packageName, info.name));
      if (r == null || !r.startRequested) return 0;
      r.startRequested = false;
      bringDownIfNeeded(r, after);
    }
    finish(after);
    return 1;
  }
}
