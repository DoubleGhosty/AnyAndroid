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

  void handleApplicationCrash(android.os.IBinder app, ApplicationErrorReport.ParcelableCrashInfo crashInfo);

  int checkPermissionForDevice(String permission, int pid, int uid, int deviceId);

  ContentProviderHolder getContentProvider(
      IApplicationThread caller, String callingPackage, String name, int userId, boolean stable);

  android.content.IIntentSender getIntentSenderWithFeature(int type, String packageName, String featureId,
      android.os.IBinder token, String resultWho, int requestCode, android.content.Intent[] intents,
      String[] resolvedTypes, int flags, android.os.Bundle bOptions, int userId);

  void cancelIntentSender(android.content.IIntentSender sender);

  boolean isIntentSenderTargetedToPackage(android.content.IIntentSender sender);

  boolean registerIntentSenderCancelListenerEx(android.content.IIntentSender sender,
      com.android.internal.os.IResultReceiver receiver);

  void unregisterIntentSenderCancelListener(android.content.IIntentSender sender,
      com.android.internal.os.IResultReceiver receiver);

  int sendIntentSender(IApplicationThread caller, android.content.IIntentSender target, android.os.IBinder allowlistToken,
      int code, android.content.Intent intent, String resolvedType, android.content.IIntentReceiver finishedReceiver,
      String requiredPermission, android.os.Bundle options);

  android.content.ComponentName startService(IApplicationThread caller, android.content.Intent service,
      String resolvedType, boolean requireForeground, String callingPackage, String callingFeatureId, int userId);

  int stopService(IApplicationThread caller, android.content.Intent service, String resolvedType, int userId);

  boolean stopServiceToken(android.content.ComponentName className, android.os.IBinder token, int startId);

  void serviceDoneExecuting(android.os.IBinder token, int type, int startId, int res);

  int bindService(IApplicationThread caller, android.os.IBinder token, android.content.Intent service,
      String resolvedType, IServiceConnection connection, long flags, String callingPackage, int userId);

  int bindServiceInstance(IApplicationThread caller, android.os.IBinder token, android.content.Intent service,
      String resolvedType, IServiceConnection connection, long flags, String instanceName, String callingPackage,
      int userId);

  void publishContentProviders(IApplicationThread caller, java.util.List<ContentProviderHolder> providers);

  void publishService(android.os.IBinder token, android.os.IBinder bindToken, android.os.IBinder service);

  boolean unbindService(IServiceConnection connection);

  void unbindFinished(android.os.IBinder token, android.os.IBinder bindToken);

  android.content.Intent registerReceiverWithFeature(IApplicationThread caller, String callerPackage,
      String callingFeatureId, String receiverId, android.content.IIntentReceiver receiver,
      android.content.IntentFilter filter, String requiredPermission, int userId, int flags);

  void unregisterReceiver(android.content.IIntentReceiver receiver);

  int broadcastIntentWithFeature(IApplicationThread caller, String callingFeatureId, android.content.Intent intent,
      String resolvedType, android.content.IIntentReceiver resultTo, int resultCode, String resultData,
      android.os.Bundle map, String[] requiredPermissions, String[] excludedPermissions, String[] excludePackages,
      int appOp, android.os.Bundle bOptions, boolean serialized, boolean sticky, int userId);

  void finishReceiver(android.os.IBinder caller, int resultCode, String resultData, android.os.Bundle resultExtras,
      boolean resultAbort, int flags);

  void setServiceForeground(android.content.ComponentName className, android.os.IBinder token, int id,
      Notification notification, int flags, int foregroundServiceType);

  boolean refContentProvider(android.os.IBinder connection, int stableDelta, int unstableDelta);

  void unstableProviderDied(android.os.IBinder connection);

  void removeContentProvider(android.os.IBinder connection, boolean stable);

  int checkUriPermission(android.net.Uri uri, int pid, int uid, int mode, int userId, android.os.IBinder callerToken);

  int checkContentUriPermissionFull(android.net.Uri uri, int pid, int uid, int mode, int userId);

  int[] checkUriPermissions(java.util.List<android.net.Uri> uris, int pid, int uid, int mode, int userId,
      android.os.IBinder callerToken);

  void grantUriPermission(IApplicationThread caller, String targetPkg, android.net.Uri uri, int mode, int userId);

  void revokeUriPermission(IApplicationThread caller, String targetPkg, android.net.Uri uri, int mode, int userId);

  void registerUidObserver(IUidObserver observer, int which, int cutpoint, String callingPackage);

  android.os.IBinder registerUidObserverForUids(IUidObserver observer, int which, int cutpoint, String callingPackage,
      int[] uids);

  void unregisterUidObserver(IUidObserver observer);

  void addUidToObserver(android.os.IBinder observerToken, String callingPackage, int uid);

  void removeUidFromObserver(android.os.IBinder observerToken, String callingPackage, int uid);

  void setProcessStateSummary(byte[] state);

  void addPackageDependency(String packageName);

  ActivityManager.PendingIntentInfo getInfoForIntentSender(android.content.IIntentSender sender);
}
