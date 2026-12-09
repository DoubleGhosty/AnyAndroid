package android.app;

import android.os.Binder;
import android.os.IBinder;

public interface INotificationManager {
  abstract class Stub extends Binder implements INotificationManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}

    public static INotificationManager asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }
  }

  boolean enqueueTextToast(String pkg, IBinder token, CharSequence text, int duration, boolean isUiContext,
      int displayId, ITransientNotificationCallback callback);

  boolean enqueueToast(String pkg, IBinder token, ITransientNotification callback, int duration,
      boolean isUiContext, int displayId);

  void cancelToast(String pkg, IBinder token);

  void finishToken(String pkg, IBinder token);

  void setToastRateLimitingEnabled(boolean enable);

  void createNotificationChannelGroups(String pkg, android.content.pm.ParceledListSlice channelGroupList);

  void createNotificationChannels(String pkg, android.content.pm.ParceledListSlice channelsList);

  android.content.pm.ParceledListSlice getNotificationChannels(String callingPkg, String targetPkg, int userId);

  NotificationChannel getNotificationChannel(String callingPkg, int userId, String pkg, String channelId);

  NotificationChannel getConversationNotificationChannel(String callingPkg, int userId, String pkg, String channelId,
      boolean returnParentIfNoConversationChannel, String conversationId);

  void deleteNotificationChannel(String pkg, String channelId);

  void enqueueNotificationWithTag(String pkg, String opPkg, String tag, int id, Notification notification, int userId);

  void cancelNotificationWithTag(String pkg, String opPkg, String tag, int id, int userId);

  void cancelAllNotifications(String pkg, int userId);

  android.content.pm.ParceledListSlice getAppActiveNotifications(String pkg, int userId);
}
