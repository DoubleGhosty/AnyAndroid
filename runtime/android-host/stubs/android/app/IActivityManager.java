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

  ActivityManager.PendingIntentInfo getInfoForIntentSender(android.content.IIntentSender sender);
}
