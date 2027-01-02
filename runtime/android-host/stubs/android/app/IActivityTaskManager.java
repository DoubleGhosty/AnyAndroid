package android.app;

import android.content.Intent;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;

public interface IActivityTaskManager {
  abstract class Stub extends Binder implements IActivityTaskManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}

    public static IActivityTaskManager asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }
  }

  IActivityClientController getActivityClientController();

  java.util.List<ActivityManager.RunningTaskInfo> getTasks(int maxNum, boolean filterOnlyVisibleRecents,
      boolean keepIntentExtra, int displayId);

  void moveTaskToFront(IApplicationThread caller, String callingPackage, int taskId, int flags, Bundle options);

  int startActivityAsCaller(IApplicationThread caller, String callingPackage, Intent intent, String resolvedType,
      IBinder resultTo, String resultWho, int requestCode, int flags, ProfilerInfo profilerInfo, Bundle options,
      boolean ignoreTargetSecurity, int userId);

  int startActivities(IApplicationThread caller, String callingPackage, String callingFeatureId, Intent[] intents,
      String[] resolvedTypes, IBinder resultTo, Bundle options, int userId);

  int startActivity(
      IApplicationThread caller,
      String callingPackage,
      String callingFeatureId,
      Intent intent,
      String resolvedType,
      IBinder resultTo,
      String resultWho,
      int requestCode,
      int flags,
      ProfilerInfo profilerInfo,
      Bundle options);

  int startActivityIntentSender(IApplicationThread caller, android.content.IIntentSender target, IBinder allowlistToken,
      Intent fillInIntent, String resolvedType, IBinder resultTo, String resultWho, int requestCode, int flagsMask,
      int flagsValues, Bundle bOptions);

  void registerScreenCaptureObserver(IBinder activityToken, IScreenCaptureObserver observer);

  void unregisterScreenCaptureObserver(IBinder activityToken, IScreenCaptureObserver observer);
}
