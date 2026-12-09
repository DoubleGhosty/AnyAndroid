package aa.host.services;

import aa.host.Launcher;
import android.app.ActivityThread;
import android.app.INotificationManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;
import android.app.ITransientNotification;
import android.app.ITransientNotificationCallback;
import android.content.Context;
import android.content.pm.ParceledListSlice;
import android.content.res.Resources;
import android.os.Binder;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.UserHandle;
import android.service.notification.StatusBarNotification;
import android.os.ServiceManager;
import android.view.accessibility.IAccessibilityManager;
import android.widget.ToastPresenter;
import java.util.ArrayList;

/**
 * The "notification" service, its toasts (NotificationManagerService): one toast at a time, in
 * queue order, at most {@link #MAX_PACKAGE_TOASTS} per package, shown for LENGTH_SHORT 2 s or
 * LENGTH_LONG 3.5 s (a text toast 333 ms more for its "in" animation, 250 ms more after a text
 * toast for its "out" one), then hidden and the next one shown.
 *
 * <p>Text toasts are shown as SystemUI's ToastUI does, with the framework's ToastPresenter, here
 * in the application's process and on its main thread, with the framework's transient_notification
 * view (SystemUI's own layout, with the application's icon, is not loaded). Custom toasts are shown
 * by the application's Toast.TN, as on a phone. Not done: rate limiting, toasts of background or
 * suspended packages, accessibility timeouts, registering the window token with the window manager.
 */
public final class NotificationService extends INotificationManager.Stub {
  static final int SHORT_DELAY = 2000, LONG_DELAY = 3500, MAX_PACKAGE_TOASTS = 5;
  private static final int LENGTH_LONG = 1;

  /** ToastRecord: a text toast (TextToastRecord) or a custom one (CustomToastRecord). */
  private final class ToastRecord {
    final String pkg;
    final IBinder token;
    final CharSequence text;
    final ITransientNotification callback;
    final ITransientNotificationCallback textCallback;
    final IBinder windowToken = new Binder();
    int duration;
    final Runnable durationReached = () -> handleDurationReached(this);

    ToastRecord(String pkg, IBinder token, CharSequence text, ITransientNotification callback,
        ITransientNotificationCallback textCallback, int duration) {
      this.pkg = pkg;
      this.token = token;
      this.text = text;
      this.callback = callback;
      this.textCallback = textCallback;
      this.duration = duration;
    }
  }

  private final ArrayList<ToastRecord> queue = new ArrayList<>();  // guarded by itself
  private boolean currentShown;
  private Handler handler;

  // SystemUI's side (ToastUI), on the main thread: the text toast shown.
  private ToastPresenter presenter;
  private ToastRecord presented;

  private final PackageService packages;
  private final NotificationChannels channels;

  public NotificationService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.channels = new NotificationChannels(packages);
  }

  // --- Notifications (NotificationManagerService: enqueue, cancel, active list) -------------

  /** Notification.FLAG_FOREGROUND_SERVICE, FLAG_AUTO_CANCEL, FLAG_USER_INITIATED_JOB. */
  private static final int FLAG_FOREGROUND_SERVICE = 0x40;
  private static final int FLAG_AUTO_CANCEL = 0x10;
  private static final int FLAG_USER_INITIATED_JOB = 0x8000;
  /** NotificationManagerService.MAX_PACKAGE_NOTIFICATIONS. */
  static final int MAX_PACKAGE_NOTIFICATIONS = 50;
  /** Process.SYSTEM_UID; UserHandle.USER_CURRENT, USER_CURRENT_OR_SELF. */
  private static final int SYSTEM_UID = 1000;
  private static final int USER_CURRENT = -2;
  private static final int USER_CURRENT_OR_SELF = -3;

  /** The posted notifications (mNotificationList), in posting order. */
  private final ArrayList<StatusBarNotification> notifications = new ArrayList<>();
  /** Who decides that a notification is a foreground service's (ActivityManagerInternal). */
  private ActiveServices services;

  void setActiveServices(ActiveServices services) {
    this.services = services;
  }

  /** UserController.handleIncomingUser for user 0, the only one. */
  private static int handleIncomingUser(int userId, int callingUid) {
    if (userId == 0 || userId == USER_CURRENT || userId == USER_CURRENT_OR_SELF) return 0;
    throw new SecurityException("Permission Denial: enqueueNotification asks to run as user " + userId
        + " but is calling from uid " + callingUid
        + "; this requires android.permission.INTERACT_ACROSS_USERS_FULL or android.permission.INTERACT_ACROSS_USERS");
  }

  @Override
  public void enqueueNotificationWithTag(String pkg, String opPkg, String tag, int id, Notification notification,
      int userId) {
    enqueueNotificationInternal(pkg, opPkg, Binder.getCallingUid(), android.os.Process.myPid(), tag, id,
        notification, userId, false);
  }

  /**
   * enqueueNotificationInternal, then EnqueueNotificationRunnable and PostNotificationRunnable
   * done at once (no listeners, no ranking, no status bar): true when posted.
   */
  synchronized boolean enqueueNotificationInternal(String pkg, String opPkg, int callingUid, int callingPid,
      String tag, int id, Notification notification, int incomingUserId, boolean byForegroundService) {
    if (pkg == null || notification == null) {
      throw new IllegalArgumentException("null not allowed: pkg=" + pkg + " id=" + id + " notification=" + notification);
    }
    int userId = handleIncomingUser(incomingUserId, callingUid);
    // resolveNotificationUid: the system posts for any package, an application for its own.
    int pkgUid = packages.getPackageUid(pkg, 0, userId);
    int notificationUid = callingUid == SYSTEM_UID || callingUid == 0 || pkgUid == callingUid ? pkgUid : -1;
    if (notificationUid == -1) {
      throw new SecurityException("Caller " + opPkg + ":" + callingUid + " trying to post for invalid pkg " + pkg
          + " in user " + incomingUserId);
    }
    // ActivityManagerInternal.applyForegroundServiceNotification, then fixNotification.
    boolean fgs = services != null && services.applyForegroundServiceNotification(notification, tag, id, pkg);
    if ((notification.flags & FLAG_FOREGROUND_SERVICE) != 0 && !fgs) notification.flags &= ~FLAG_FOREGROUND_SERVICE;
    notification.flags &= ~FLAG_USER_INITIATED_JOB;  // no job scheduler, no user-initiated job
    if ((notification.flags & FLAG_FOREGROUND_SERVICE) != 0) notification.flags &= ~FLAG_AUTO_CANCEL;
    StatusBarNotification n = new StatusBarNotification(pkg, opPkg, id, tag, notificationUid, callingPid, notification,
        UserHandle.of(userId), null, System.currentTimeMillis());
    String channelId = notification.getChannelId();
    NotificationChannel channel = channels.getConversationNotificationChannel(pkg, notificationUid, channelId, null,
        true, false);
    if (channel == null) {
      System.err.println("E/NotificationService: No Channel found for pkg=" + pkg + ", channelId=" + channelId + ", id="
          + id + ", tag=" + tag + ", opPkg=" + opPkg + ", callingUid=" + callingUid + ", userId=" + userId
          + ", incomingUserId=" + incomingUserId + ", notificationUid=" + notificationUid + ", notification="
          + notification);
      return false;
    }
    // checkDisqualifyingFeatures: the per-package limit (updates and foreground services pass).
    int index = indexOf(n.getKey());
    if (index < 0 && !fgs) {
      int count = 0;
      for (StatusBarNotification other : notifications) {
        if (other.getPackageName().equals(pkg) && other.getUserId() == userId) count++;
      }
      if (count >= MAX_PACKAGE_NOTIFICATIONS) {
        System.err.println("E/NotificationService: Package has already posted or enqueued " + count
            + " notifications.  Not showing more.  package=" + pkg);
        return false;
      }
    }
    if (index >= 0) {
      notifications.set(index, n);
    } else {
      notifications.add(n);
    }
    System.err.println("I/NotificationService: [AnyAndroid] notification publiée " + n.getKey() + " (canal " + channelId
        + (fgs ? ", service au premier plan" : "") + "), non affichée : pas de barre d'état");
    return true;
  }

  private int indexOf(String key) {
    for (int i = 0; i < notifications.size(); i++) {
      if (notifications.get(i).getKey().equals(key)) return i;
    }
    return -1;
  }

  /** cancelNotification: the matching notification without any of mustNotHaveFlags. */
  synchronized boolean cancelNotificationInternal(String pkg, String tag, int id, int userId, int mustNotHaveFlags) {
    for (int i = 0; i < notifications.size(); i++) {
      StatusBarNotification n = notifications.get(i);
      if (n.getPackageName().equals(pkg) && n.getId() == id && java.util.Objects.equals(n.getTag(), tag)
          && n.getUserId() == userId) {
        if ((n.getNotification().flags & mustNotHaveFlags) != 0) return false;
        notifications.remove(i);
        return true;
      }
    }
    return false;
  }

  /** An application cannot cancel the notification of its foreground service or job. */
  @Override
  public void cancelNotificationWithTag(String pkg, String opPkg, String tag, int id, int userId) {
    int uid = checkCallerIsSameApp(pkg);
    int user = handleIncomingUser(userId, uid);
    cancelNotificationInternal(pkg, tag, id, user, FLAG_FOREGROUND_SERVICE | FLAG_USER_INITIATED_JOB);
  }

  @Override
  public synchronized void cancelAllNotifications(String pkg, int userId) {
    int uid = checkCallerIsSameApp(pkg);
    int user = handleIncomingUser(userId, uid);
    notifications.removeIf(n -> n.getPackageName().equals(pkg) && n.getUserId() == user
        && (n.getNotification().flags & (FLAG_FOREGROUND_SERVICE | FLAG_USER_INITIATED_JOB)) == 0);
  }

  /** getAppActiveNotifications: copies of the package's posted notifications. */
  @Override
  public synchronized ParceledListSlice getAppActiveNotifications(String pkg, int incomingUserId) {
    int uid = checkCallerIsSameApp(pkg);
    int user = handleIncomingUser(incomingUserId, uid);
    ArrayList<StatusBarNotification> list = new ArrayList<>();
    for (StatusBarNotification n : notifications) {
      if (n.getPackageName().equals(pkg) && n.getUserId() == user) list.add(n.clone());
    }
    return new ParceledListSlice<>(list);
  }

  /** removeForegroundServiceFlagFromNotification: the service left the foreground. */
  synchronized void removeForegroundServiceFlag(String pkg, int id, int userId) {
    for (StatusBarNotification n : notifications) {
      if (n.getPackageName().equals(pkg) && n.getId() == id && n.getTag() == null && n.getUserId() == userId) {
        n.getNotification().flags &= ~FLAG_FOREGROUND_SERVICE;
      }
    }
  }

  // --- Channels (NotificationManagerService, its PreferencesHelper in NotificationChannels) ---

  /** checkCallerIsSystemOrSameApp: the package must belong to the caller. */
  private int checkCallerIsSameApp(String pkg) {
    int uid = Binder.getCallingUid();
    if (packages.getPackageUid(pkg, 0, 0) != uid) {
      throw new SecurityException("Package " + pkg + " is not owned by uid " + uid);
    }
    return uid;
  }

  /** canNotifyAsPackage, without notification delegates: the caller's own package only. */
  private int targetUid(String callingPkg, String targetPkg, int userId) {
    int uid = Binder.getCallingUid();
    if (userId != 0 || !callingPkg.equals(targetPkg) || packages.getPackageUid(targetPkg, 0, userId) != uid) {
      throw new SecurityException("Pkg " + callingPkg + " cannot read channels for " + targetPkg + " in " + userId);
    }
    return uid;
  }

  @Override
  public void createNotificationChannelGroups(String pkg, ParceledListSlice channelGroupList) {
    int uid = checkCallerIsSameApp(pkg);
    for (Object group : channelGroupList.getList()) {
      channels.createNotificationChannelGroup(pkg, uid, (NotificationChannelGroup) group);
    }
  }

  @Override
  public void createNotificationChannels(String pkg, ParceledListSlice channelsList) {
    int uid = checkCallerIsSameApp(pkg);
    for (Object channel : channelsList.getList()) {
      java.util.Objects.requireNonNull(channel, "channel in list is null");
      channels.createNotificationChannel(pkg, uid, (NotificationChannel) channel);
    }
  }

  @Override
  public ParceledListSlice getNotificationChannels(String callingPkg, String targetPkg, int userId) {
    return new ParceledListSlice<>(channels.getNotificationChannels(targetPkg, targetUid(callingPkg, targetPkg, userId),
        false));
  }

  @Override
  public NotificationChannel getNotificationChannel(String callingPkg, int userId, String pkg, String channelId) {
    return getConversationNotificationChannel(callingPkg, userId, pkg, channelId, true, null);
  }

  @Override
  public NotificationChannel getConversationNotificationChannel(String callingPkg, int userId, String pkg,
      String channelId, boolean returnParentIfNoConversationChannel, String conversationId) {
    return channels.getConversationNotificationChannel(pkg, targetUid(callingPkg, pkg, userId), channelId,
        conversationId, returnParentIfNoConversationChannel, false);
  }

  /**
   * deleteNotificationChannel: refused while a foreground service shows a notification on it;
   * the channel's notifications are canceled with it (REASON_CHANNEL_REMOVED).
   */
  @Override
  public void deleteNotificationChannel(String pkg, String channelId) {
    int uid = checkCallerIsSameApp(pkg);
    if (NotificationChannels.DEFAULT_CHANNEL_ID.equals(channelId)) {
      throw new IllegalArgumentException("Cannot delete default channel");
    }
    synchronized (this) {
      for (StatusBarNotification n : notifications) {
        if (n.getPackageName().equals(pkg) && channelId.equals(n.getNotification().getChannelId())
            && (n.getNotification().flags & FLAG_FOREGROUND_SERVICE) != 0) {
          throw new SecurityException("Not allowed to delete channel " + channelId + " with a foreground service");
        }
      }
      notifications.removeIf(n -> n.getPackageName().equals(pkg) && channelId.equals(n.getNotification().getChannelId()));
    }
    channels.deleteNotificationChannel(pkg, uid, channelId);
  }

  @Override
  public boolean enqueueTextToast(String pkg, IBinder token, CharSequence text, int duration, boolean isUiContext,
      int displayId, ITransientNotificationCallback callback) {
    return enqueueToast(pkg, token, text, null, duration, callback);
  }

  @Override
  public boolean enqueueToast(String pkg, IBinder token, ITransientNotification callback, int duration,
      boolean isUiContext, int displayId) {
    return enqueueToast(pkg, token, null, callback, duration, null);
  }

  private boolean enqueueToast(String pkg, IBinder token, CharSequence text, ITransientNotification callback,
      int duration, ITransientNotificationCallback textCallback) {
    if (pkg == null || (text == null && callback == null) || (text != null && callback != null) || token == null) {
      return false;
    }
    synchronized (queue) {
      int index = indexOfToastLocked(pkg, token);
      if (index >= 0) {
        queue.get(index).duration = duration;
      } else {
        int count = 0;
        for (ToastRecord r : queue) {
          if (r.pkg.equals(pkg) && ++count >= MAX_PACKAGE_TOASTS) return false;
        }
        queue.add(new ToastRecord(pkg, token, text, callback, textCallback, duration));
        index = queue.size() - 1;
      }
      if (index == 0) showNextToastLocked(false);
    }
    return true;
  }

  @Override
  public void cancelToast(String pkg, IBinder token) {
    if (pkg == null || token == null) return;
    synchronized (queue) {
      int index = indexOfToastLocked(pkg, token);
      if (index >= 0) cancelToastLocked(index);
    }
  }

  /** The window token is not registered with the window manager: nothing to remove. */
  @Override
  public void finishToken(String pkg, IBinder token) {}

  @Override
  public void setToastRateLimitingEnabled(boolean enable) {}

  private int indexOfToastLocked(String pkg, IBinder token) {
    for (int i = 0; i < queue.size(); i++) {
      ToastRecord r = queue.get(i);
      if (r.pkg.equals(pkg) && r.token == token) return i;
    }
    return -1;
  }

  private Handler handler() {
    if (handler == null) handler = new Handler(Looper.getMainLooper());
    return handler;
  }

  private void showNextToastLocked(boolean lastToastWasText) {
    if (currentShown) return;
    while (!queue.isEmpty()) {
      ToastRecord record = queue.get(0);
      if (show(record)) {
        scheduleDurationReachedLocked(record, lastToastWasText);
        currentShown = true;
        return;
      }
      queue.remove(0);
    }
  }

  private boolean show(ToastRecord record) {
    if (record.text != null) {
      handler().post(() -> showTextToast(record));  // StatusBarManagerInternal.showToast
      return true;
    }
    try {
      record.callback.show(record.windowToken);
      return true;
    } catch (RuntimeException e) {
      return false;
    }
  }

  private void hide(ToastRecord record) {
    if (record.text != null) {
      handler().post(() -> hideTextToast(record));
    } else {
      try {
        record.callback.hide();
      } catch (RuntimeException ignored) {
        // As NotificationManagerService: the application is gone, the window too.
      }
    }
  }

  private void scheduleDurationReachedLocked(ToastRecord record, boolean lastToastWasText) {
    handler().removeCallbacks(record.durationReached);
    int delay = record.duration == LENGTH_LONG ? LONG_DELAY : SHORT_DELAY;
    if (lastToastWasText) delay += 250;  // the previous toast's "out" animation
    if (record.text != null) delay += 333;  // this toast's "in" animation
    handler().postDelayed(record.durationReached, delay);
  }

  private void handleDurationReached(ToastRecord record) {
    synchronized (queue) {
      int index = indexOfToastLocked(record.pkg, record.token);
      if (index >= 0) cancelToastLocked(index);
    }
  }

  private void cancelToastLocked(int index) {
    ToastRecord record = queue.get(index);
    handler().removeCallbacks(record.durationReached);
    hide(record);
    if (index == 0) currentShown = false;
    queue.remove(index);
    if (!queue.isEmpty()) showNextToastLocked(record.text != null);
  }

  // --- SystemUI's ToastUI, on the main thread ---

  /** ToastUI.showToast: the default SystemUIToast's gravity and offset, from the framework. */
  private void showTextToast(ToastRecord record) {
    if (presenter != null) hideTextToast(presented);
    Context context = ActivityThread.currentApplication();
    Resources res = Resources.getSystem();
    int gravity = res.getInteger(res.getIdentifier("config_toastDefaultGravity", "integer", "android"));
    int yOffset = res.getDimensionPixelSize(res.getIdentifier("toast_y_offset", "dimen", "android"));
    IAccessibilityManager accessibility = (IAccessibilityManager) ServiceManager.getService("accessibility");
    presenter = new ToastPresenter(context, accessibility, this, record.pkg);
    presented = record;
    presenter.show(ToastPresenter.getTextToastView(context, record.text), record.token, record.windowToken,
        record.duration, gravity, 0, yOffset, 0, 0, record.textCallback, false);
    Launcher.log("toast : « " + record.text + " » montré");
  }

  /** ToastUI.hideToast: only the toast shown. */
  private void hideTextToast(ToastRecord record) {
    if (presenter == null || presented != record) return;
    presenter.hide(record.textCallback);
    presenter = null;
    presented = null;
    Launcher.log("toast : « " + record.text + " » masqué");
  }
}
