package aa.host.services;

import android.app.ActivityManager;
import android.app.ApplicationErrorReport;
import android.app.ContentProviderHolder;
import android.app.IActivityManager;
import android.app.IApplicationThread;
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

  public ActivityService(PackageService packages, AlarmService alarms) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.intentSenders = new PendingIntentController(packages, alarms);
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
