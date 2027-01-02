package aa.host.services;

import android.app.ActivityManager;
import android.app.ApplicationErrorReport;
import android.app.ContentProviderHolder;
import android.app.IActivityManager;
import android.app.IApplicationThread;
import android.content.ComponentName;
import android.content.IIntentSender;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.ProviderInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;

/**
 * The "activity" service (ADR-006 J4): the activity manager, as far as the application needs
 * it. Content providers of the system come from here: "settings" is {@link SettingsProvider};
 * any other authority is unknown (null, as for a provider that is not installed).
 */
public final class ActivityService extends IActivityManager.Stub {
  /** Process.SYSTEM_UID: the providers of the system run as system. */
  private static final int SYSTEM_UID = 1000;

  /**
   * What zygote and the activity manager do once a process attaches (ADR-006 J5): bind the
   * application and launch its activity. Set by the host's launcher before ActivityThread.main.
   */
  public interface AttachHandler {
    void attached(IApplicationThread thread);
  }

  private static AttachHandler attachHandler;

  private final PackageService packages;
  private final PendingIntentController intentSenders;
  private final ActiveServices services;
  private final BroadcastQueue broadcasts;
  private ContentProviderHolder settings;

  public static void onAttach(AttachHandler handler) {
    attachHandler = handler;
  }

  /**
   * Log.wtf ("what a terrible failure") reported to the system: shown on stderr, and the
   * process is never killed for it (false), as for a non-system application by default.
   */
  @Override
  public boolean handleApplicationWtf(
      android.os.IBinder app, String tag, boolean system, ApplicationErrorReport.ParcelableCrashInfo crashInfo,
      int immediateCallerPid) {
    System.err.println("WTF/" + tag + ": " + (crashInfo == null ? "" : crashInfo.exceptionClassName + ": "
        + crashInfo.exceptionMessage + "\n" + crashInfo.stackTrace));
    return false;
  }

  /**
   * AppErrors.crashApplication, told by RuntimeInit's KillApplicationHandler before it kills the
   * process: the activity in front goes if it is of that process (handleAppCrashLSPB,
   * finishTopCrashedActivities), so that it is not started again to crash again. A first crash
   * shows no dialog (Settings.Global.SHOW_FIRST_CRASH_DIALOG is 0). Not here: the dialog of an
   * application that keeps crashing, and "bad" processes, which broadcasts no longer start.
   */
  @Override
  public void handleApplicationCrash(android.os.IBinder app, ApplicationErrorReport.ParcelableCrashInfo crashInfo) {
    int pid = Binder.getCallingPid();
    String name = pid != android.os.Process.myPid() ? aa.host.Processes.nameOf(pid) : null;
    aa.host.Launcher.log("plantage : " + (name == null ? "premier processus" : name)
        + (crashInfo == null ? "" : " : " + crashInfo.exceptionClassName
            + (crashInfo.exceptionMessage == null ? "" : " : " + crashInfo.exceptionMessage)));
    if (name != null) ActivityTaskService.finishTopCrashedActivities(ProcessList.key(name, Binder.getCallingUid()));
  }

  /** The compiler filter of the application's code, kept by the system for dumps: nothing to keep. */
  @Override
  public void reportOptimizationInfo(android.os.IBinder app, String compilerFilter, String compilationReason) {}

  /**
   * finishAttachApplication: the application finished binding (bindApplication's end);
   * ActivityManagerService records the timestamp of the start. Nothing waits on it here.
   */
  public void finishAttachApplication(long startSeq, long timestamp) {}

  /**
   * getHistoricalProcessExitReasons (AppExitInfoTracker): the caller's own package only, and what
   * ended since the device started ({@link ProcessExits}); nothing of earlier runs.
   */
  public android.content.pm.ParceledListSlice getHistoricalProcessExitReasons(String packageName, int pid,
      int maxNum, int userId) {
    int uid = android.os.Binder.getCallingUid();
    if (packageName != null && uid != 1000 && packages.getPackageUid(packageName, 0, userId) != uid) {
      throw new SecurityException("Calling uid " + uid + " doesn't own package " + packageName);
    }
    if (packageName != null && !packageName.isEmpty()) {
      return new android.content.pm.ParceledListSlice<>(exits.of(packageName, pid, maxNum));
    }
    java.util.List<Object> all = new java.util.ArrayList<>();
    String[] own = packages.getPackagesForUid(uid);
    if (own != null) for (String p : own) all.addAll(exits.of(p, pid, maxNum));
    return new android.content.pm.ParceledListSlice<>(all);
  }

  /** ApplicationExitInfo of the processes that ended, with their state summaries. */
  private final ProcessExits exits = new ProcessExits();
  /** ActivityManagerService.MAX_STATE_DATA_SIZE. */
  private static final int MAX_STATE_DATA_SIZE = 128;

  /** setProcessStateSummary: kept for the ApplicationExitInfo of the calling process's end. */
  @Override
  public void setProcessStateSummary(byte[] state) {
    if (state != null && state.length > MAX_STATE_DATA_SIZE) throw new IllegalArgumentException("Data size is too large");
    exits.setSummary(Binder.getCallingPid(), state);
  }

  /** ProcessRecord.mPkgDeps, by pid: the packages whose code a process loaded (addPackageDependency). */
  private final java.util.Map<Integer, java.util.Set<String>> packageDependencies = new java.util.HashMap<>();

  /**
   * addPackageDependency (LoadedApk, for a package a process loads the code of): kept while the
   * process lives, as forceStopPackage ends those that depend on a package. Nothing for
   * system_server itself.
   */
  @Override
  public void addPackageDependency(String packageName) {
    int pid = Binder.getCallingPid();
    if (pid == android.os.Process.myPid()) return;
    if (!"android".equals(packageName) && packages.parsedPackage(packageName) == null) {
      System.err.println("W/ActivityManager: Failed trying to add dependency on non-existing package: " + packageName);
      return;
    }
    synchronized (packageDependencies) {
      packageDependencies.computeIfAbsent(pid, k -> new java.util.HashSet<>()).add(packageName);
    }
  }

  /**
   * forceStopPackageInternalLocked, of a package that leaves or is replaced: its activities, its processes with those that
   * loaded its code, its services. `names`: the processes of its components; `shared`: its uid is other packages' too.
   * Without processes (launched with --single-process) its code stays loaded in this one.
   */
  void forceStop(String packageName, int uid, java.util.Set<String> names, boolean shared, String reason) {
    System.err.println("I/ActivityManager: Force stopping " + packageName + " appid=" + uid + " user=0: " + reason);
    ActivityTaskService.finishPackage(packageName);
    java.util.List<Integer> dependents = new java.util.ArrayList<>();
    synchronized (packageDependencies) {
      packageDependencies.forEach((pid, of) -> {
        if (of.contains(packageName)) dependents.add(pid);
      });
    }
    processes.kill(packageName, uid, names, shared, dependents);
    services.stopPackage(packageName);
  }

  /** ApplicationThreadConstants. */
  static final int PACKAGE_REMOVED = 0, PACKAGE_REMOVED_DONT_KILL = 2, PACKAGE_REPLACED = 3;

  /** sendPackageBroadcastLocked: each process forgets what it read of the package, or reads the new version (its own included). */
  void dispatchPackageBroadcast(int cmd, String packageName) {
    java.util.List<Object> threads = processes.threads();
    android.app.ActivityThread own = android.app.ActivityThread.currentActivityThread();
    if (own != null) threads.add(aa.host.Reflect.call(own, "getApplicationThread"));
    for (Object thread : threads) {
      try {
        aa.host.Reflect.call(thread, "dispatchPackageBroadcast", cmd, new String[] {packageName});
      } catch (RuntimeException e) {
        // Its process is gone.
      }
    }
  }

  /** What ACTION_PACKAGE_REPLACED does here as it is sent: the activities and services left have the new version's information. */
  void packageReplaced(String packageName) {
    android.content.pm.ApplicationInfo ai = packages.getApplicationInfo(packageName, 0x400 /* STOCK_PM_FLAGS */, 0);
    if (ai == null) return;
    ActivityTaskService.packageReplaced(ai);
    services.updateApplicationInfo(ai);
    dispatchPackageBroadcast(PACKAGE_REPLACED, packageName);
  }

  /** A package was installed: the processes of its uid, those of its shared user, may use its data directories. */
  void shareData(int uid, String packageName) {
    for (int pid : processes.pidsOf(uid)) aa.host.Processes.shareData(pid, packageName);
  }

  /** A child process ended: what was kept for it goes, its uid may be gone. */
  private void processEnded(int pid, String key) {
    synchronized (packageDependencies) {
      packageDependencies.remove(pid);
    }
    int uid = ProcessList.uidOf(key);
    exits.died(pid, processes.packageOf(key), ProcessList.nameOf(key), uid);
    // Without a system_server of its own, the application's main process is this one: it lives on.
    boolean hosted = !aa.host.Processes.systemServer() && uid == aa.host.SystemServer.APP_UID;
    if (!hosted && processes.attachedOf(uid).isEmpty()) {
      uidObservers.gone(uid);
      ForegroundUids.gone(uid);
    }
  }

  // --- Observers of the uids (UidObserverController) ---------------------------------------------

  private final UidObservers uidObservers = new UidObservers();
  private static volatile AppOpsService appOps;

  /** The app operations, made after this service. */
  public static void setAppOps(AppOpsService service) {
    appOps = service;
  }

  public IBinder refreshIntentCreatorToken(Intent intent) {
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != SYSTEM_UID && packages.checkUidPermission("android.permission.INTERACT_ACROSS_USERS_FULL", uid) != 0) {
      throw new SecurityException("Access denied, requires: android.permission.INTERACT_ACROSS_USERS_FULL");
    }
    return null;  // what AOSP answers for an intent without a token: addCreatorToken is not done here, no intent has one
  }

  /** hasUsageStatsPermission, else enforceCallingPermission(PACKAGE_USAGE_STATS). */
  private void enforceUsageStats(String callingPackage) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == SYSTEM_UID) return;
    boolean holds = packages.checkUidPermission("android.permission.PACKAGE_USAGE_STATS", uid) == 0;
    int mode = appOps.noteMode(43, uid, callingPackage);  // AppOpsManager.OP_GET_USAGE_STATS
    if (mode == 0 || holds) return;  // MODE_ALLOWED
    throw new SecurityException("Permission Denial: registerUidObserver from pid=" + Binder.getCallingPid() + ", uid="
        + uid + " requires android.permission.PACKAGE_USAGE_STATS");
  }

  @Override
  public void registerUidObserver(android.app.IUidObserver observer, int which, int cutpoint, String callingPackage) {
    registerUidObserverForUids(observer, which, cutpoint, callingPackage, null);
  }

  @Override
  public IBinder registerUidObserverForUids(android.app.IUidObserver observer, int which, int cutpoint,
      String callingPackage, int[] uids) {
    enforceUsageStats(callingPackage);
    return uidObservers.register(observer, which, cutpoint, callingPackage, uids);
  }

  @Override
  public void unregisterUidObserver(android.app.IUidObserver observer) {
    uidObservers.unregister(observer);
  }

  @Override
  public void addUidToObserver(IBinder observerToken, String callingPackage, int uid) {
    enforceUsageStats(callingPackage);
    uidObservers.addUid(observerToken, uid);
  }

  @Override
  public void removeUidFromObserver(IBinder observerToken, String callingPackage, int uid) {
    enforceUsageStats(callingPackage);
    uidObservers.removeUid(observerToken, uid);
  }

  // --- URI permissions (UriGrantsManagerService): see {@link UriGrants} ----------------------------

  private final UriGrants uriGrants;

  UriGrants uriGrants() {
    return uriGrants;
  }

  /** The uid of the caller's process (getRecordForAppLOSP); a caller without one is refused. */
  private static int callerUid(IApplicationThread caller, String doing, Object uri) {
    if (caller == null) {
      throw new SecurityException("Unable to find app for caller " + caller + " when " + doing + " permission to uri " + uri);
    }
    return Binder.getCallingUid();
  }

  private boolean isGranted(android.net.Uri uri, int pid, int uid, int modeFlags, int userId, boolean full) {
    if (pid == android.os.Process.myPid()) return true;  // "Our own process gets to do everything."
    UriGrants.GrantUri grantUri = new UriGrants.GrantUri(userId, uri, modeFlags);
    return full ? uriGrants.checkFull(grantUri, uid, modeFlags) : uriGrants.check(grantUri, uid, modeFlags);
  }

  /** checkUriPermission: only what was granted; the caller checks the provider's permissions itself. */
  @Override
  public int checkUriPermission(android.net.Uri uri, int pid, int uid, int modeFlags, int userId, IBinder callerToken) {
    return isGranted(uri, pid, uid, modeFlags, userId, false) ? 0 : -1;  // PERMISSION_GRANTED, PERMISSION_DENIED
  }

  @Override
  public int checkContentUriPermissionFull(android.net.Uri uri, int pid, int uid, int modeFlags, int userId) {
    return isGranted(uri, pid, uid, modeFlags, userId, true) ? 0 : -1;
  }

  @Override
  public int[] checkUriPermissions(java.util.List<android.net.Uri> uris, int pid, int uid, int modeFlags, int userId,
      IBinder callerToken) {
    int[] res = new int[uris.size()];
    for (int i = 0; i < res.length; i++) {
      android.net.Uri uri = uris.get(i);
      res[i] = checkUriPermission(android.content.ContentProvider.getUriWithoutUserId(uri), pid, uid, modeFlags,
          android.content.ContentProvider.getUserIdFromUri(uri, userId), callerToken);
    }
    return res;
  }

  /** grantUriPermission: a global permission, until it is revoked. */
  @Override
  public void grantUriPermission(IApplicationThread caller, String targetPkg, android.net.Uri uri, int modeFlags,
      int userId) {
    int uid = callerUid(caller, "granting", new UriGrants.GrantUri(userId, uri, modeFlags));
    if (targetPkg == null) throw new IllegalArgumentException("null target");
    if ((modeFlags & ~UriGrants.ALL_FLAGS) != 0) {  // Preconditions.checkFlagsArgument
      throw new IllegalArgumentException("Requested flags 0x" + Integer.toHexString(modeFlags) + ", but only 0x"
          + Integer.toHexString(UriGrants.ALL_FLAGS) + " are allowed");
    }
    Intent intent = new Intent();
    intent.setData(android.content.ContentProvider.maybeAddUserId(uri, userId));
    intent.setFlags(modeFlags);
    uriGrants.grant(uriGrants.checkGrantFromIntent(intent, uid, targetPkg), null);
  }

  @Override
  public void revokeUriPermission(IApplicationThread caller, String targetPackage, android.net.Uri uri, int modeFlags,
      int userId) {
    int uid = callerUid(caller, "revoking", uri);
    if (uri == null) {
      System.err.println("W/ActivityManager: revokeUriPermission: null uri");
      return;
    }
    if (!Intent.isAccessUriMode(modeFlags)) return;
    uriGrants.revoke(targetPackage, uid, new UriGrants.GrantUri(userId, uri, modeFlags), modeFlags);
  }

  /**
   * ContentProviderHelper.checkContentProviderUriPermission: the provider's own answer
   * (ContentProvider.checkUriPermission), asked as the system; refused if it cannot answer.
   */
  private boolean providerAllows(android.net.Uri uri, int uid, int modeFlags) {
    if (Thread.holdsLock(ActivityTaskService.getInstance())) {
      System.err.println("WTF/ContentProviderHelper: Unable to check Uri permission because caller is holding WM lock;"
          + " assuming permission denied");
      return false;
    }
    long ident = Binder.clearCallingIdentity();
    IBinder connection = null;
    try {
      ContentProviderHolder holder = applicationProvider(uri.getAuthority(), false);
      if (holder == null || holder.provider == null) return false;
      connection = holder.connection;
      return holder.provider.checkUriPermission(new android.content.AttributionSource(uid, "android", null), uri, uid,
          modeFlags) == 0;
    } catch (Exception e) {
      System.err.println("W/ContentProviderHelper: Exception while determining type of " + uri + " : " + e);
      return false;
    } finally {
      if (connection != null) providers.remove(connection, false);
      Binder.restoreCallingIdentity(ident);
    }
  }

  // --- References on the providers (ContentProviderHelper): see {@link ProviderRecords} ------------

  private final ProviderRecords providers;

  @Override
  public boolean refContentProvider(IBinder connection, int stable, int unstable) {
    return providers.ref(connection, stable, unstable);
  }

  @Override
  public void removeContentProvider(IBinder connection, boolean stable) {
    providers.remove(connection, stable);
  }

  @Override
  public void unstableProviderDied(IBinder connection) {
    providers.unstableDied(connection);
  }

  /** ActivityThread.attach: the process announces itself; the launcher takes it from there. */
  @Override
  public void attachApplication(IApplicationThread app, long startSeq) {
    // A child process of the application (ADR-011): bound with its own process name.
    int pid = Binder.getCallingPid();
    String child = pid != android.os.Process.myPid() ? aa.host.Processes.nameOf(pid) : null;
    if (child != null) {
      // Known by its name and uid (ADR-012 M1 bis).
      String key = ProcessList.key(child, Binder.getCallingUid());
      try {
        // Its package's (ADR-012: another package's process is bound with that package).
        android.content.pm.ApplicationInfo ai = packages.getApplicationInfo(processes.packageOf(key), 0, 0);
        aa.host.ProcessLauncher.bindApplication(app, ai, child, android.app.ActivityThread.getPackageManager(), false);
      } catch (android.os.RemoteException e) {
        throw new IllegalStateException(e);
      }
      aa.host.Launcher.log("processus attaché : " + child + " (un autre processus Windows : "
          + (pid != android.os.Process.myPid()) + ")");
      processes.attached(pid, key, app);
      return;
    }
    if (attachHandler == null) throw new IllegalStateException("[AnyAndroid] processus attaché sans lanceur");
    attachHandler.attached(app);
    // Each AnyAndroid process is a device that has just booted: its user's boot completes now
    // that a process can receive it (a broadcast without an attached process is dropped).
    if (!bootCompleted) {
      bootCompleted = true;
      SystemBroadcasts.sendBootCompleted(this);
      AudioService.systemReady();
    }
  }

  private boolean bootCompleted;
  private final ProcessList processes;

  public ActivityService(PackageService packages, AlarmService alarms, NotificationService notifications) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.processes = new ProcessList(packages);
    this.providers = new ProviderRecords(packages, processes);
    this.uriGrants = new UriGrants(packages, this::providerAllows);
    this.processes.addPidDeathListener(this::processEnded);
    this.processes.setUidAttachListener(uidObservers::started);
    this.services = new ActiveServices(packages, notifications);
    this.services.setUriGrants(uriGrants);
    this.services.setPackagePreparer(this::preparePackage);
    this.services.setProcessList(processes);
    this.broadcasts = new BroadcastQueue(packages);
    this.broadcasts.setProcessList(processes);
    this.intentSenders = new PendingIntentController(packages, alarms, services, broadcasts);
    ActivityTaskService.sIntentSenders = intentSenders;
    // MediaProvider scans the shared storage once its process is there (StorageSessionController).
    this.processes.setAttachListener(new StorageSessions(packages, services)::processAttached);
    // The activities of a process that dies leave the history (ADR-012 M2c).
    this.processes.addDeathListener(ActivityTaskService::processDied);
    packages.changes.onRemoval(r -> exits.forget(r.packageName));
  }

  /** The processes of the application and of the packages it uses (ADR-011, ADR-012). */
  ProcessList processes() {
    return processes;
  }

  /** Whether the package is the application's own (PackageService.ours). */
  boolean ownsPackage(String packageName) {
    return packages.ours(packageName);
  }

  /** ActivityManagerService.startService: the checks, then {@link ActiveServices}. */
  @Override
  public ComponentName startService(IApplicationThread caller, Intent service, String resolvedType,
      boolean requireForeground, String callingPackage, String callingFeatureId, int userId) {
    if (service != null && service.hasFileDescriptors()) {
      throw new IllegalArgumentException("File descriptors passed in Intent");
    }
    if (callingPackage == null) throw new IllegalArgumentException("callingPackage cannot be null");
    if (userId != 0 && userId != -2) {
      throw new SecurityException("Permission Denial: startService asks to run as user " + userId
          + " but is calling from uid " + Binder.getCallingUid());
    }
    return services.startService(service, resolvedType, requireForeground, callingPackage, Binder.getCallingUid());
  }

  @Override
  public int stopService(IApplicationThread caller, Intent service, String resolvedType, int userId) {
    if (service != null && service.hasFileDescriptors()) {
      throw new IllegalArgumentException("File descriptors passed in Intent");
    }
    return services.stopService(service);
  }

  @Override
  public boolean stopServiceToken(ComponentName className, IBinder token, int startId) {
    return services.stopServiceToken(className, token, startId);
  }

  /** ActivityManagerService.bindService: as bindServiceInstance without an instance name. */
  @Override
  public int bindService(IApplicationThread caller, IBinder token, Intent service, String resolvedType,
      android.app.IServiceConnection connection, long flags, String callingPackage, int userId) {
    return bindServiceInstance(caller, token, service, resolvedType, connection, flags, null, callingPackage, userId);
  }

  /**
   * ActivityManagerService.bindServiceInstance (what ContextImpl.bindServiceCommon calls): the
   * checks of AMS, then {@link ActiveServices}. Isolated and SDK sandbox instances are not
   * supported (one process).
   */
  @Override
  public int bindServiceInstance(IApplicationThread caller, IBinder token, Intent service, String resolvedType,
      android.app.IServiceConnection connection, long flags, String instanceName, String callingPackage, int userId) {
    if (service != null && service.hasFileDescriptors()) {
      throw new IllegalArgumentException("File descriptors passed in Intent");
    }
    if (callingPackage == null) throw new IllegalArgumentException("callingPackage cannot be null");
    if (userId != 0 && userId != -2) {
      throw new SecurityException("Permission Denial: bindService asks to run as user " + userId
          + " but is calling from uid " + Binder.getCallingUid());
    }
    return services.bindService(service, resolvedType, connection, flags);
  }

  @Override
  public void publishService(IBinder token, IBinder bindToken, IBinder service) {
    services.publishService(token, bindToken, service);
  }

  @Override
  public boolean unbindService(android.app.IServiceConnection connection) {
    return services.unbindService(connection);
  }

  @Override
  public void unbindFinished(IBinder token, IBinder bindToken) {
    services.unbindFinished(token, bindToken);
  }

  // --- Broadcasts (BroadcastController, BroadcastQueueImpl): see {@link BroadcastQueue} ----

  @Override
  public Intent registerReceiverWithFeature(IApplicationThread caller, String callerPackage, String callingFeatureId,
      String receiverId, android.content.IIntentReceiver receiver, android.content.IntentFilter filter,
      String requiredPermission, int userId, int flags) {
    return broadcasts.registerReceiver(callerPackage, receiver, filter, requiredPermission, Binder.getCallingUid(),
        flags, childCaller(caller));
  }

  @Override
  public void unregisterReceiver(android.content.IIntentReceiver receiver) {
    if (receiver != null) broadcasts.unregisterReceiver(receiver);
  }

  @Override
  public int broadcastIntentWithFeature(IApplicationThread caller, String callingFeatureId, Intent intent,
      String resolvedType, android.content.IIntentReceiver resultTo, int resultCode, String resultData, Bundle map,
      String[] requiredPermissions, String[] excludedPermissions, String[] excludePackages, int appOp, Bundle bOptions,
      boolean serialized, boolean sticky, int userId) {
    int uid = Binder.getCallingUid();
    String[] own = packages.getPackagesForUid(uid);
    String callerPackage = own != null && own.length > 0 ? own[0] : null;
    if (own != null && own.length > 1) {  // callerApp.info.packageName
      String key = processes.keyOf(Binder.getCallingPid());
      if (key != null) callerPackage = processes.packageOf(key);
    }
    return broadcasts.broadcastIntent(callerPackage, intent, resolvedType, resultTo, resultCode, resultData, map,
        requiredPermissions, serialized, sticky, uid, userId, childCaller(caller));
  }

  /**
   * getRecordForAppLOSP(caller) for a caller in one of the application's other processes
   * (ADR-011): its name and IApplicationThread; null for the first process.
   */
  private BroadcastQueue.Caller childCaller(IApplicationThread caller) {
    int pid = Binder.getCallingPid();
    if (caller == null || pid == android.os.Process.myPid()) return null;
    String child = aa.host.Processes.nameOf(pid);
    return child != null ? new BroadcastQueue.Caller(child, caller) : null;
  }

  /**
   * Context.sendBroadcastAsUser from system_server, for the other system services: sent as the
   * system (uid 1000, package "android"), unordered, to user 0.
   */
  /** The services of the application, for the other system services (AccountManagerService's sessions). */
  ActiveServices activeServices() {
    return services;
  }

  void sendSystemBroadcast(Intent intent) {
    broadcasts.broadcastIntent("android", intent, null, null, 0, null, null, null, false, false, SYSTEM_UID, 0);
  }

  /** An ordered broadcast from system_server that only holders of `permissions` receive. */
  void sendOrderedSystemBroadcast(Intent intent, String[] permissions) {
    broadcasts.broadcastIntent("android", intent, null, null, 0, null, null, permissions, true, false, SYSTEM_UID, 0);
  }

  /** Context.sendStickyBroadcastAsUser from system_server: kept for later registrations. */
  void sendStickySystemBroadcast(Intent intent) {
    broadcasts.broadcastIntent("android", intent, null, null, 0, null, null, null, false, true, SYSTEM_UID, 0);
  }

  /** The same, with BroadcastOptions.setMaxManifestReceiverApiLevel: 0 reaches registered receivers only. */
  void sendStickySystemBroadcast(Intent intent, int maxManifestReceiverApiLevel) {
    broadcasts.broadcastIntent("android", intent, null, null, 0, null, null, null, false, true, SYSTEM_UID, 0, null,
        maxManifestReceiverApiLevel);
  }

  @Override
  public void finishReceiver(IBinder caller, int resultCode, String resultData, Bundle resultExtras,
      boolean resultAbort, int flags) {
    broadcasts.finishReceiver(caller, callerProcess(), resultCode, resultData, resultExtras, resultAbort);
  }

  /** Service.startForeground and stopForeground: see {@link ActiveServices}. */
  @Override
  public void setServiceForeground(ComponentName className, IBinder token, int id, android.app.Notification notification,
      int flags, int foregroundServiceType) {
    services.setServiceForeground(className, token, id, notification, flags, foregroundServiceType);
  }

  /** The service finished a start, a bind or its destruction: no ANR timeouts to clear here. */
  @Override
  public void serviceDoneExecuting(IBinder token, int type, int startId, int res) {}

  /** ActivityManagerService.sendIntentSender: a pending intent of this service is sent. */
  @Override
  public int sendIntentSender(IApplicationThread caller, IIntentSender target, IBinder allowlistToken, int code,
      Intent intent, String resolvedType, android.content.IIntentReceiver finishedReceiver, String requiredPermission,
      Bundle options) {
    if (target instanceof PendingIntentController.Record) {
      return intentSenders.send((PendingIntentController.Record) target, code, intent, resolvedType);
    }
    throw new IllegalArgumentException("[AnyAndroid] intention différée inconnue : " + target);
  }

  /** PendingIntent.getActivity, getService, getBroadcast…: see {@link PendingIntentController}. */
  @Override
  public IIntentSender getIntentSenderWithFeature(int type, String packageName, String featureId, IBinder token,
      String resultWho, int requestCode, Intent[] intents, String[] resolvedTypes, int flags, Bundle bOptions,
      int userId) {
    return intentSenders.getIntentSenderAsApp(type, packageName, featureId, token, resultWho, requestCode, intents,
        resolvedTypes, flags, bOptions, userId, Binder.getCallingUid());
  }

  @Override
  public void cancelIntentSender(IIntentSender sender) {
    intentSenders.cancelIntentSender(sender, Binder.getCallingUid());
  }

  @Override
  public boolean isIntentSenderTargetedToPackage(IIntentSender sender) {
    return PendingIntentController.isTargetedToPackage(sender);
  }

  /** PendingIntent.addCancelListener. */
  @Override
  public boolean registerIntentSenderCancelListenerEx(IIntentSender sender,
      com.android.internal.os.IResultReceiver receiver) {
    return intentSenders.registerCancelListener(sender, receiver);
  }

  @Override
  public void unregisterIntentSenderCancelListener(IIntentSender sender,
      com.android.internal.os.IResultReceiver receiver) {
    intentSenders.unregisterCancelListener(sender, receiver);
  }

  @Override
  public ActivityManager.PendingIntentInfo getInfoForIntentSender(IIntentSender sender) {
    return intentSenders.getInfoForIntentSender(sender);
  }

  /** ActivityManagerService.checkComponentPermission: root and system hold every permission. */
  @Override
  public int checkPermissionForDevice(String permission, int pid, int uid, int deviceId) {
    if (uid == 0 || uid == SYSTEM_UID) return 0;  // PERMISSION_GRANTED
    // An account authenticator's Transport checks its caller, system_server on a phone.
    if ("android.permission.ACCOUNT_MANAGER".equals(permission) && AccountService.isCallingAuthenticator()) return 0;
    return packages.checkUidPermission(permission, uid);
  }

  @Override
  public ContentProviderHolder getContentProvider(
      IApplicationThread caller, String callingPackage, String name, int userId, boolean stable) {
    // Not under the service's monitor: a provider's onCreate may start threads that acquire
    // other providers while it runs (ContactsProvider2), as AMS waits for a publication
    // without holding its lock.
    if (!SettingsProvider.AUTHORITY.equals(name)) return applicationProvider(name, stable);
    return settingsProvider();
  }

  /** The recognizer of the setting, or null. */
  ComponentName chosenRecognizer() {
    settingsProvider();
    return settingsProvider.recognizer();
  }

  private synchronized ContentProviderHolder settingsProvider() {
    if (settings == null) {
      ProviderInfo info = new ProviderInfo();
      info.authority = SettingsProvider.AUTHORITY;
      info.packageName = "com.android.providers.settings";
      info.name = info.packageName + ".SettingsProvider";
      info.exported = true;
      info.applicationInfo = new ApplicationInfo();
      info.applicationInfo.packageName = info.packageName;
      info.applicationInfo.uid = SYSTEM_UID;
      ContentProviderHolder holder = new ContentProviderHolder(info);
      SettingsProvider provider = new SettingsProvider();
      settingsProvider = provider;
      // As ActivityThread.installProvider: a context, the authority, then onCreate. The provider
      // of system_server runs with the system context (ContentProvider.Transport reads its user).
      provider.attachInfo(android.app.ActivityThread.currentSystemContext(), info);
      long identity = Binder.clearCallingIdentity();
      try {
        provider.chooseRecognizer(packages);
      } finally {
        Binder.restoreCallingIdentity(identity);
      }
      holder.provider = provider.getIContentProvider();
      holder.noReleaseNeeded = true;  // never unbound: no reference counting with this service
      settings = holder;
    }
    return settings;
  }

  /** Providers of system packages created in this process, by authority. */
  private final java.util.Map<String, ContentProviderHolder> systemProviders = new java.util.HashMap<>();

  /**
   * A provider of a package of the system image (ContactsProvider, CalendarProvider...). On a
   * phone it runs in its own process; AnyAndroid has one process, so it runs in the
   * application's, in a context of its package (createPackageContext with its code: its own
   * class loader, resources and data directory), as ActivityThread.installProvider would build
   * it. ContentProvider.attachInfo takes the process's uid as the provider's (mMyUid): it is set
   * back to the package's own uid, so that ContentProvider.Transport checks the application's
   * permissions on each call as it does across processes. Before that, AMS's
   * checkContentProviderPermission at acquisition: the provider must be exported and the
   * application must hold its read or write permission (or a path permission's).
   */
  private ContentProviderHolder systemProvider(ProviderInfo info) {
    String first = info.authority.split(";")[0];
    synchronized (systemProviders) {
      ContentProviderHolder cached = systemProviders.get(first);
      if (cached != null) return cached;
    }
    // Created on its package's main thread (locks included): the caller only waits for it.
    return onPackageThread(info.packageName, () -> systemProviderOnMain(info, first));
  }

  private ContentProviderHolder systemProviderOnMain(ProviderInfo info, String first) {
    Object lock;
    synchronized (systemProviders) {
      ContentProviderHolder cached = systemProviders.get(first);
      if (cached != null) return cached;
      lock = providerLocks.computeIfAbsent(first, k -> new Object());
    }
    // One creation per provider; other providers are created meanwhile.
    synchronized (lock) {
      synchronized (systemProviders) {
        ContentProviderHolder cached = systemProviders.get(first);
        if (cached != null) return cached;
      }
      ContentProviderHolder created = createSystemProvider(info);
      callPendingOnCreate();
      if (created != null) {
        synchronized (systemProviders) {
          for (String a : info.authority.split(";")) systemProviders.put(a, created);
        }
      }
      return created;
    }
  }

  private final java.util.Map<String, Object> providerLocks = new java.util.HashMap<>();

  /** Makes the current thread's Looper the main Looper of its process, for this thread. */
  private static native void nativeSetProcessMainLooper(android.os.Looper looper);

  /** The main thread of each system package whose providers run here, by package. */
  private final java.util.Map<String, android.os.Handler> packageThreads = new java.util.HashMap<>();

  /**
   * A system package's providers are created on its process's main thread (handleBindApplication
   * installs them, then calls Application.onCreate; a provider's onCreate may make Handlers on
   * the current Looper). Here each such package has a thread of its own with a Looper, "main" of
   * its process; the caller waits for the creation as AMS waits for the publication. Never the
   * application's main thread: the caller may hold a lock that thread waits for (DocumentsUI's
   * ProvidersCache), which separate processes never share.
   */
  private <T> T onPackageThread(String packageName, java.util.concurrent.Callable<T> work) {
    android.os.Handler handler;
    synchronized (packageThreads) {
      handler = packageThreads.get(packageName);
      if (handler == null) {
        android.os.HandlerThread thread = new android.os.HandlerThread(packageName + ":main");
        thread.start();
        handler = new android.os.Handler(thread.getLooper());
        // Its Looper is the main Looper of the package's process (Looper.getMainLooper there).
        android.os.Looper looper = thread.getLooper();
        handler.post(() -> nativeSetProcessMainLooper(looper));  // its first message
        packageThreads.put(packageName, handler);
      }
    }
    try {
      if (android.os.Looper.myLooper() == handler.getLooper()) return work.call();
      java.util.concurrent.FutureTask<T> task = new java.util.concurrent.FutureTask<>(work);
      handler.post(task);
      return task.get();
    } catch (java.util.concurrent.ExecutionException e) {
      Throwable cause = e.getCause();
      if (cause instanceof RuntimeException) throw (RuntimeException) cause;
      throw new IllegalStateException(cause);
    } catch (RuntimeException e) {
      throw e;
    } catch (Exception e) {
      throw new IllegalStateException(e);
    }
  }


  private ContentProviderHolder createSystemProvider(ProviderInfo info) {
    checkProviderPermission(info);
    Object app = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.app.ActivityThread"), "currentApplication");
    if (app == null) return null;
    PackageService.nativeMountPackageData(info.packageName);
    android.content.ContentProvider provider;
    try {
      Object context = packageApplication(info);
      ClassLoader loader = (ClassLoader) aa.host.Reflect.call(context, "getClassLoader");
      provider = (android.content.ContentProvider) loader.loadClass(info.name).getDeclaredConstructor().newInstance();
      provider.attachInfo((android.content.Context) context, info);
    } catch (ReflectiveOperationException e) {
      System.err.println("W/ActivityManager: [AnyAndroid] fournisseur " + info.name + " de " + info.packageName
          + " impossible à créer : " + e);
      return null;
    }
    aa.host.Reflect.set(provider, "mMyUid", info.applicationInfo.uid);
    ContentProviderHolder holder = new ContentProviderHolder(info);
    holder.provider = provider.getIContentProvider();
    holder.noReleaseNeeded = true;
    return holder;
  }

  /** The Application of each system package whose providers run here, by package. */
  private final java.util.Map<String, Object> packageApplications = new java.util.HashMap<>();

  /**
   * The Application of a system package, as its own process would make it
   * (ActivityThread.handleBindApplication): its LoadedApk (ActivityThread.getPackageInfo with
   * its code; CONTEXT_IGNORE_SECURITY since its uid is not the application's), then
   * LoadedApk.makeApplicationInner, whose context carries the package's own name (a context of
   * createPackageContext keeps the application's as its op package). Its code calls the
   * services with its uid (framework_natives.cpp) and is in the process's package list.
   * Application.onCreate is called when its first provider has been created, as
   * handleBindApplication calls it after installContentProviders.
   */
  private synchronized Object packageApplication(ProviderInfo info) throws ReflectiveOperationException {
    Object app = packageApplications.get(info.packageName);
    if (app != null) return app;
    Class<?> threadType = aa.host.Reflect.type("android.app.ActivityThread");
    Object thread = aa.host.Reflect.callStatic(threadType, "currentActivityThread");
    Class<?> compatType = aa.host.Reflect.type("android.content.res.CompatibilityInfo");
    Object compat = aa.host.Reflect.getStatic(compatType, "DEFAULT_COMPATIBILITY_INFO");
    Object loadedApk = threadType.getMethod("getPackageInfo", android.content.pm.ApplicationInfo.class, compatType, int.class)
        .invoke(thread, info.applicationInfo, compat, 1 | 2);  // CONTEXT_INCLUDE_CODE | CONTEXT_IGNORE_SECURITY
    unshareIdentityCaches();
    ClassLoader loader = (ClassLoader) aa.host.Reflect.call(loadedApk, "getClassLoader");
    // Its code calls the services with its own uid (Binder.getCallingUid, framework_natives.cpp).
    PackageService.nativeRegisterCodeUid(loader, info.applicationInfo.uid);
    packages.markRunning(info.packageName);
    app = loadedApk.getClass().getMethod("makeApplicationInner", boolean.class, aa.host.Reflect.type("android.app.Instrumentation"))
        .invoke(loadedApk, false, null);
    packageApplications.put(info.packageName, app);
    pendingOnCreate.add(app);
    return app;
  }

  /**
   * The package of another application's activity, before ActivityThread launches it
   * (LaunchActivityItem takes its LoadedApk through getPackageInfoNoCheck, then
   * performLaunchActivity makes its Application): its data directories, its LoadedApk with its
   * code, whose class loader calls the services with the package's uid. Nothing for the
   * application's own package.
   */
  synchronized void preparePackage(android.content.pm.ApplicationInfo ai) {
    if (ai == null || packages.ours(ai.packageName) || preparedPackages.contains(ai.packageName)) return;
    if (packageApplications.containsKey(ai.packageName)) {
      preparedPackages.add(ai.packageName);
      return;
    }
    PackageService.nativeMountPackageData(ai.packageName);
    try {
      Class<?> threadType = aa.host.Reflect.type("android.app.ActivityThread");
      Object thread = aa.host.Reflect.callStatic(threadType, "currentActivityThread");
      Class<?> compatType = aa.host.Reflect.type("android.content.res.CompatibilityInfo");
      Object compat = aa.host.Reflect.getStatic(compatType, "DEFAULT_COMPATIBILITY_INFO");
      Object loadedApk = threadType.getMethod("getPackageInfo", android.content.pm.ApplicationInfo.class, compatType, int.class)
          .invoke(thread, ai, compat, 1 | 2);  // CONTEXT_INCLUDE_CODE | CONTEXT_IGNORE_SECURITY
      unshareIdentityCaches();
      ClassLoader loader = (ClassLoader) aa.host.Reflect.call(loadedApk, "getClassLoader");
      PackageService.nativeRegisterCodeUid(loader, ai.uid);
      packages.markRunning(ai.packageName);
      preparedPackages.add(ai.packageName);
      synchronized (runningPackages) {
        runningPackages.put(ai.packageName, ai);
      }
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

  private final java.util.Set<String> preparedPackages = new java.util.HashSet<>();
  /** The system packages whose code runs here (preparePackage), for getRunningAppProcesses. */
  private final java.util.Map<String, android.content.pm.ApplicationInfo> runningPackages = new java.util.LinkedHashMap<>();

  /** Applications of system packages whose onCreate is due once their first provider exists. */
  private final java.util.List<Object> pendingOnCreate = new java.util.ArrayList<>();

  private void callPendingOnCreate() {
    Object[] due;
    synchronized (this) {
      due = pendingOnCreate.toArray();
      pendingOnCreate.clear();
    }
    for (Object app : due) aa.host.Reflect.call(app, "onCreate");
  }

  private static boolean identityCachesUnshared;

  /**
   * Caches of the framework that a process keeps for its own identity, keyed by the Binder
   * caller (UserManager's UserProperties, by calling uid): with a system package's code running
   * here too, two identities would share one process's cache, so it is turned off (each lookup
   * asks the service), as IpcDataCache.disableForCurrentProcess does.
   */
  private static synchronized void unshareIdentityCaches() {
    if (identityCachesUnshared) return;
    identityCachesUnshared = true;
    // By name: the caches made later (UserManagerCache creates them on first use) are disabled too.
    // The cache's name: IpcDataCache.Config(32, "system_server", "user_manager_user_properties_from_query",
    // "UserPropertiesFromQuery") in UserManagerCache.
    aa.host.Reflect.callStatic(aa.host.Reflect.type("android.app.PropertyInvalidatedCache"), "disableForCurrentProcess",
        "UserPropertiesFromQuery");
    Object cache = aa.host.Reflect.getStatic(aa.host.Reflect.type("android.os.UserManagerCache"), "sUserPropertiesFromQuery");
    if (cache != null) aa.host.Reflect.call(cache, "disableForCurrentProcess");
  }

  /** ContentProviderHelper.checkContentProviderPermission, for the application's uid. */
  private void checkProviderPermission(ProviderInfo info) {
    int uid = aa.host.SystemServer.APP_UID;
    if (!info.exported) {
      throw new SecurityException("Permission Denial: opening provider " + info.name + " from (uid=" + uid
          + ") that is not exported from UID " + info.applicationInfo.uid);
    }
    String read = info.readPermission, write = info.writePermission;
    if (read == null && write == null) return;
    if (read != null && packages.checkUidPermission(read, uid) == 0) return;
    if (write != null && packages.checkUidPermission(write, uid) == 0) return;
    if (info.pathPermissions != null) {
      for (android.content.pm.PathPermission pp : info.pathPermissions) {
        if (pp.getReadPermission() != null && packages.checkUidPermission(pp.getReadPermission(), uid) == 0) return;
        if (pp.getWritePermission() != null && packages.checkUidPermission(pp.getWritePermission(), uid) == 0) return;
      }
    }
    throw new SecurityException("Permission Denial: opening provider " + info.name + " from (uid=" + uid
        + ") requires " + read + " or " + write);
  }

  /** The object of the settings provider, once created by getContentProvider. */
  private SettingsProvider settingsProvider;

  /**
   * ContentProviderHelper.getMimeTypeFilterAsync, for ContentResolver.getType on a provider the
   * process has not installed: the settings provider answers its type (key "result",
   * ContentResolver.REMOTE_CALLBACK_RESULT); a provider of another package does not run here,
   * so the caller gets Bundle.EMPTY, as AMS sends when the provider is not visible to it (the
   * type is then null, without waiting for ContentResolver's 20 s timeout).
   */
  public void getMimeTypeFilterAsync(android.net.Uri uri, int userId, android.os.RemoteCallback resultCallback) {
    android.os.Bundle result = new android.os.Bundle();
    if (uri != null && SettingsProvider.AUTHORITY.equals(uri.getAuthority())) {
      getContentProvider(null, null, SettingsProvider.AUTHORITY, userId, true);
      result.putString("result", settingsProvider.getType(uri));
    }
    resultCallback.sendResult(result);
  }

  /** publishContentProviders: the providers the process installed (installContentProviders). */
  @Override
  public void publishContentProviders(IApplicationThread caller, java.util.List providers) {
    if (providers != null) this.providers.publish(providers, Binder.getCallingUid(), Binder.getCallingPid());
  }

  /** The process of the caller of a transaction: one of the application's children, or its first. */
  private String callerProcess() {
    int pid = Binder.getCallingPid();
    String child = pid != android.os.Process.myPid() ? aa.host.Processes.nameOf(pid) : null;
    if (child != null) return child;
    // This process: system_server alone with --system-server (ADR-012 M2e), else also the
    // application's main process.
    return aa.host.Processes.systemServer() ? "system" : packages.processName();
  }

  /**
   * ContentProviderHelper.getContentProviderImpl for a provider of the application: it can run
   * in the caller's process (ContentProviderRecord.canRunHere: multiprocess or the same process,
   * the same uid), so the holder carries its information without a provider object and
   * ActivityThread installs its own instance. A provider of another of the application's
   * processes (android:process) runs there (ADR-011): see {@link #remoteProvider}.
   */
  /**
   * A provider of another of the application's processes (ADR-011): that process is started if
   * needed (startProcessLocked), installs its providers when bound and publishes them; the
   * caller gets the published provider's binder, as from ContentProviderHelper once published.
   */
  private ContentProviderHolder remoteProvider(String name, ProviderInfo info, String process, String first,
      boolean stable) {
    // Another package's provider (ADR-012): its process, even its first one, is started here.
    boolean foreign = !info.packageName.equals(packages.packageName());
    boolean start = foreign || !process.equals(first) || aa.host.Processes.systemServer();
    return providers.acquire(name, info, process, start, Binder.getCallingPid(), stable);
  }

  private ContentProviderHolder applicationProvider(String name, boolean stable) {
    if (HostFiles.AUTHORITY.equals(name)) return HostFiles.holder();
    ProviderInfo info = packages.providerForAuthority(name, 0x400 | 0x800);  // STOCK_PM_FLAGS | GET_URI_PERMISSION_PATTERNS
    if (info == null) return null;
    String first = info.applicationInfo == null ? packages.processName() : info.applicationInfo.processName;
    String process = info.processName != null ? info.processName : first;
    if (!info.packageName.equals(packages.packageName())) {
      // Another package's provider (ADR-012 M1 bis): published by that package's process,
      // started if needed (processes are known by name and uid), unless the caller is that
      // process (ContentProviderRecord.canRunHere: same process and uid). With --single-process,
      // hosted here.
      if (!aa.host.Processes.enabled()) return systemProvider(info);
      int callerUid = Binder.getCallingUid();
      if (process.equals(callerProcess()) && info.applicationInfo != null
          && info.applicationInfo.uid % 100000 == callerUid % 100000) {
        ContentProviderHolder holder = new ContentProviderHolder(info);
        holder.provider = null;
        aa.host.Reflect.set(holder, "mLocal", true);
        return holder;
      }
      return remoteProvider(name, info, process, first, stable);
    }
    if (aa.host.Processes.enabled()) {
      if (!info.multiprocess && !process.equals(callerProcess())) return remoteProvider(name, info, process, first, stable);
    } else if (!info.multiprocess && !process.equals(first)
        && aa.host.Reflect.callStatic(aa.host.Reflect.type("android.app.ActivityThread"), "currentApplication") == null) {
      // One process for all (without --processes): before the application exists (its
      // attachBaseContext), the instance of that other process cannot be built here: its
      // component factory needs the Application.
      System.err.println("W/ActivityManager: [AnyAndroid] fournisseur " + name + " du processus " + process
          + " : demandé avant l'application, non installé");
      return null;
    }
    ContentProviderHolder holder = new ContentProviderHolder(info);
    holder.provider = null;
    aa.host.Reflect.set(holder, "mLocal", true);
    return holder;
  }

  /** getCurrentUserId: user 0, the only one. */
  public int getCurrentUserId() {
    return 0;
  }

  /** getLockTaskModeState: LOCK_TASK_MODE_NONE (no task is pinned or locked). */
  public int getLockTaskModeState() {
    return 0;
  }

  /**
   * getRunningAppProcesses (ActivityManagerService): the processes of the caller's uid, each with
   * its pid. For the code of a system package that runs in this process (its provider, see
   * systemProvider), that package's process. All of them are told in the foreground (an activity
   * of the application is on screen while it runs).
   */
  public java.util.List<android.app.ActivityManager.RunningAppProcessInfo> getRunningAppProcesses() {
    java.util.List<android.app.ActivityManager.RunningAppProcessInfo> out = new java.util.ArrayList<>();
    int uid = Binder.getCallingUid(), pid = Binder.getCallingPid(), own = android.os.Process.myPid();
    if (uid == aa.host.SystemServer.APP_UID && !aa.host.Processes.systemServer()) {
      out.add(processInfo(packages.processName(), own, uid, packages.packageName()));
    }
    java.util.Map<Integer, String> children = processes.attachedOf(uid);
    // The caller, which may ask while it is being bound (Application.onCreate): not attached yet here.
    String callerName = pid != own && !children.containsKey(pid) ? aa.host.Processes.nameOf(pid) : null;
    if (callerName != null) children.put(pid, ProcessList.key(callerName, uid));
    for (java.util.Map.Entry<Integer, String> e : children.entrySet()) {
      out.add(processInfo(ProcessList.nameOf(e.getValue()), e.getKey(), uid, processes.packageOf(e.getValue())));
    }
    synchronized (runningPackages) {
      for (android.content.pm.ApplicationInfo ai : runningPackages.values()) {
        if (ai.uid == uid) out.add(processInfo(ai.processName != null ? ai.processName : ai.packageName, own, uid, ai.packageName));
      }
    }
    return out;
  }

  private static android.app.ActivityManager.RunningAppProcessInfo processInfo(String processName, int pid, int uid,
      String pkg) {
    android.app.ActivityManager.RunningAppProcessInfo info =
        new android.app.ActivityManager.RunningAppProcessInfo(processName, pid, new String[] {pkg});
    info.uid = uid;
    info.importance = android.app.ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND;
    return info;
  }

  /** getServices (ActivityManager.getRunningServices): the running services of the caller's uid. */
  public java.util.List<android.app.ActivityManager.RunningServiceInfo> getServices(int maxNum, int flags) {
    return activeServices().runningServices(maxNum, android.os.Binder.getCallingUid());
  }

  /** isUserAMonkey: no UI exerciser (monkey) drives this device. */
  public boolean isUserAMonkey() {
    return false;
  }

  /** isUserRunning (ActivityManagerService): only user 0 runs, unlocked. */
  public boolean isUserRunning(int userId, int flags) {
    return userId == 0;
  }

  /**
   * getMyMemoryState (ActivityManagerService.fillInProcMemInfoLOSP): the caller's process, in the
   * foreground, never asked to trim its memory.
   */
  public void getMyMemoryState(android.app.ActivityManager.RunningAppProcessInfo outState) {
    getMyMemoryStateInto(outState);
  }

  /**
   * getMemoryInfo (ActivityManagerService): the free and total memory Process reports, and
   * ProcessList's out-of-memory levels of a device with plenty of memory (its mOomMinFreeHigh:
   * 72, 90, 108 and 144 MB for the foreground, visible, service/home and cached levels).
   */
  public void getMemoryInfo(android.app.ActivityManager.MemoryInfo outInfo) {
    long mb = 1024L * 1024L;
    long home = 108 * mb, cached = 144 * mb;
    outInfo.availMem = (Long) aa.host.Reflect.callStatic(android.os.Process.class, "getFreeMemory");
    outInfo.totalMem = (Long) aa.host.Reflect.callStatic(android.os.Process.class, "getTotalMemory");
    outInfo.advertisedMem = outInfo.totalMem;
    outInfo.threshold = home;
    outInfo.lowMemory = outInfo.availMem < home + (cached - home) / 2;
    outInfo.hiddenAppThreshold = cached;
    outInfo.secondaryServerThreshold = home;
    outInfo.visibleAppThreshold = 90 * mb;
    outInfo.foregroundAppThreshold = 72 * mb;
  }

  /**
   * getUidProcessState (ActivityManager.PROCESS_STATE_*): the application's uid and those of the
   * packages with a process, or whose code runs here, are on top (no process is told in the
   * background); any other uid has no process.
   */
  public int getUidProcessState(int uid, String callingPackage) {
    if (uid == aa.host.SystemServer.APP_UID || !processes.attachedOf(uid).isEmpty()) return 2;  // PROCESS_STATE_TOP
    synchronized (runningPackages) {
      for (android.content.pm.ApplicationInfo ai : runningPackages.values()) {
        if (ai.uid == uid) return 2;
      }
    }
    return 20;  // PROCESS_STATE_NONEXISTENT
  }

  private void getMyMemoryStateInto(android.app.ActivityManager.RunningAppProcessInfo outState) {
    outState.pid = Binder.getCallingPid();
    outState.uid = android.os.Binder.getCallingUid();
    outState.importance = android.app.ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND;
    outState.importanceReasonCode = 0;
    outState.lastTrimLevel = 0;
    outState.lru = 0;
  }
}
