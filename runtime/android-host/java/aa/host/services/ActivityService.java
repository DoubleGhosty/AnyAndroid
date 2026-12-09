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
    this.intentSenders = new PendingIntentController(packages, alarms, services);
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
    return packages.checkUidPermission(permission, uid);
  }

  @Override
  public synchronized ContentProviderHolder getContentProvider(
      IApplicationThread caller, String callingPackage, String name, int userId, boolean stable) {
    if (!SettingsProvider.AUTHORITY.equals(name)) return null;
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
}
