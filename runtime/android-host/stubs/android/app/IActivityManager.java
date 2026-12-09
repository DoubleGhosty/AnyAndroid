package android.app;

import android.os.Binder;

public interface IActivityManager {
  abstract class Stub extends Binder implements IActivityManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}

    public static IActivityManager asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }
  }

  void attachApplication(IApplicationThread app, long startSeq);

  void reportOptimizationInfo(android.os.IBinder app, String compilerFilter, String compilationReason);

  boolean handleApplicationWtf(
      android.os.IBinder app, String tag, boolean system, ApplicationErrorReport.ParcelableCrashInfo crashInfo,
      int immediateCallerPid);

  int checkPermissionForDevice(String permission, int pid, int uid, int deviceId);

  ContentProviderHolder getContentProvider(
      IApplicationThread caller, String callingPackage, String name, int userId, boolean stable);

  android.content.IIntentSender getIntentSenderWithFeature(int type, String packageName, String featureId,
      android.os.IBinder token, String resultWho, int requestCode, android.content.Intent[] intents,
      String[] resolvedTypes, int flags, android.os.Bundle bOptions, int userId);

  void cancelIntentSender(android.content.IIntentSender sender);

  int sendIntentSender(IApplicationThread caller, android.content.IIntentSender target, android.os.IBinder allowlistToken,
      int code, android.content.Intent intent, String resolvedType, android.content.IIntentReceiver finishedReceiver,
      String requiredPermission, android.os.Bundle options);

  android.content.ComponentName startService(IApplicationThread caller, android.content.Intent service,
      String resolvedType, boolean requireForeground, String callingPackage, String callingFeatureId, int userId);

  int stopService(IApplicationThread caller, android.content.Intent service, String resolvedType, int userId);

  boolean stopServiceToken(android.content.ComponentName className, android.os.IBinder token, int startId);

  void serviceDoneExecuting(android.os.IBinder token, int type, int startId, int res);

  void setServiceForeground(android.content.ComponentName className, android.os.IBinder token, int id,
      Notification notification, int flags, int foregroundServiceType);

  ActivityManager.PendingIntentInfo getInfoForIntentSender(android.content.IIntentSender sender);
}
