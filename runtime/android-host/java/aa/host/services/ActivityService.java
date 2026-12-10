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

  /** The compiler filter of the application's code, kept by the system for dumps: nothing to keep. */
  @Override
  public void reportOptimizationInfo(android.os.IBinder app, String compilerFilter, String compilationReason) {}

  /**
   * finishAttachApplication: the application finished binding (bindApplication's end);
   * ActivityManagerService records the timestamp of the start. Nothing waits on it here.
   */
  public void finishAttachApplication(long startSeq, long timestamp) {}

  /**
   * getHistoricalProcessExitReasons (AppExitInfoTracker): the caller's own package only; the
   * device keeps no record of earlier runs, so the history is empty.
   */
  public android.content.pm.ParceledListSlice getHistoricalProcessExitReasons(String packageName, int pid,
      int maxNum, int userId) {
    int uid = android.os.Binder.getCallingUid();
    if (packageName != null && uid != 1000 && packages.getPackageUid(packageName, 0, userId) != uid) {
      throw new SecurityException("Calling uid " + uid + " doesn't own package " + packageName);
    }
    return new android.content.pm.ParceledListSlice<>(new java.util.ArrayList<>());
  }

  /** ActivityThread.attach: the process announces itself; the launcher takes it from there. */
  @Override
  public void attachApplication(IApplicationThread app, long startSeq) {
    if (attachHandler == null) throw new IllegalStateException("[AnyAndroid] processus attaché sans lanceur");
    attachHandler.attached(app);
  }

  public ActivityService(PackageService packages, AlarmService alarms, NotificationService notifications) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.services = new ActiveServices(packages, notifications);
    this.broadcasts = new BroadcastQueue(packages);
    this.intentSenders = new PendingIntentController(packages, alarms, services, broadcasts);
    ActivityTaskService.sIntentSenders = intentSenders;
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
    return services.startService(service, resolvedType, requireForeground, callingPackage);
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
        flags);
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
    return broadcasts.broadcastIntent(callerPackage, intent, resolvedType, resultTo, resultCode, resultData, map,
        requiredPermissions, serialized, sticky, uid, userId);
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

  /** Context.sendStickyBroadcastAsUser from system_server: kept for later registrations. */
  void sendStickySystemBroadcast(Intent intent) {
    broadcasts.broadcastIntent("android", intent, null, null, 0, null, null, null, false, true, SYSTEM_UID, 0);
  }

  @Override
  public void finishReceiver(IBinder caller, int resultCode, String resultData, Bundle resultExtras,
      boolean resultAbort, int flags) {
    broadcasts.finishReceiver(caller, resultCode, resultData, resultExtras, resultAbort);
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
  public synchronized ContentProviderHolder getContentProvider(
      IApplicationThread caller, String callingPackage, String name, int userId, boolean stable) {
    if (!SettingsProvider.AUTHORITY.equals(name)) return applicationProvider(name);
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
      // As ActivityThread.installProvider: a context, the authority, then onCreate. The provider
      // of system_server runs with the system context (ContentProvider.Transport reads its user).
      provider.attachInfo(android.app.ActivityThread.currentSystemContext(), info);
      holder.provider = provider.getIContentProvider();
      holder.noReleaseNeeded = true;  // never unbound: no reference counting with this service
      settings = holder;
    }
    return settings;
  }

  /** Providers the process has published (ContentProviderHelper.publishContentProviders), by authority. */
  private final java.util.Map<String, ContentProviderHolder> publishedProviders = new java.util.HashMap<>();

  /**
   * publishContentProviders: the providers the process installed (installContentProviders), kept
   * by authority. A provider of the application is still handed back without its object (see
   * {@link #applicationProvider}), as AMS does for a caller whose process can run it.
   */
  @Override
  public synchronized void publishContentProviders(IApplicationThread caller, java.util.List providers) {
    if (providers == null) return;
    for (Object o : providers) {
      ContentProviderHolder src = (ContentProviderHolder) o;
      if (src == null || src.info == null || src.provider == null || src.info.authority == null) continue;
      for (String a : src.info.authority.split(";")) publishedProviders.put(a, src);
    }
  }

  /**
   * ContentProviderHelper.getContentProviderImpl for a provider of the application: it can run
   * in the caller's process (ContentProviderRecord.canRunHere: multiprocess or the same process,
   * the same uid), so the holder carries its information without a provider object and
   * ActivityThread installs its own instance. A provider of another of the application's
   * processes would need that process started: not supported (one process).
   */
  private ContentProviderHolder applicationProvider(String name) {
    ProviderInfo info = packages.providerForAuthority(name, 0x400 | 0x800);  // STOCK_PM_FLAGS | GET_URI_PERMISSION_PATTERNS
    if (info == null) return null;
    String processName = info.applicationInfo == null ? null : info.applicationInfo.processName;
    if (!info.multiprocess && info.processName != null && !info.processName.equals(processName)) {
      System.err.println("W/ActivityManager: [AnyAndroid] fournisseur " + name + " du processus " + info.processName
          + " : un seul processus, non démarré");
      return null;
    }
    ContentProviderHolder holder = new ContentProviderHolder(info);
    holder.provider = null;
    aa.host.Reflect.set(holder, "mLocal", true);
    return holder;
  }
}
