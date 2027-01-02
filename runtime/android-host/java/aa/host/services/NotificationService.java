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
    packages.changes.onRemoval(this::packageRemoved);
    packages.changes.onUpdate(this::cancelAllOf);  // mPackageIntentReceiver, PACKAGE_REMOVED with EXTRA_REPLACING
  }

  private synchronized void cancelAllOf(String packageName) {
    notifications.removeIf(n -> {
      boolean its = n.getPackageName().equals(packageName);
      if (its) nativeCancel(n.getKey());
      return its;
    });
  }

  /** cancelAllNotificationsInt then PreferencesHelper.onPackagesChanged: nothing stays of a package that left. */
  private void packageRemoved(PackageChanges.Removal removal) {
    cancelAllOf(removal.packageName);
    synchronized (queue) {
      for (int i = queue.size() - 1; i >= 0; i--) if (queue.get(i).pkg.equals(removal.packageName)) cancelToastLocked(i);
    }
    channels.forget(removal.packageName, removal.uid);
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
    enqueueNotificationInternal(pkg, opPkg, Binder.getCallingUid(), Binder.getCallingPid(), tag, id,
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
    int notificationUid = resolveNotificationUid(opPkg, pkg, callingUid, userId);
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
        + (fgs ? ", service au premier plan" : "") + ")");
    // The status bar's place: Windows shows it, unless the channel's importance hides it from the
    // shade (IMPORTANCE_MIN and below) or an update asked to alert only once.
    boolean onlyAlertOnce = index >= 0 && (notification.flags & FLAG_ONLY_ALERT_ONCE) != 0;
    if (channel.getImportance() > IMPORTANCE_MIN && !onlyAlertOnce) showOnHost(n);
    return true;
  }

  /** NotificationManager.IMPORTANCE_MIN; Notification.FLAG_ONLY_ALERT_ONCE. */
  private static final int IMPORTANCE_MIN = 1, FLAG_ONLY_ALERT_ONCE = 0x8;

  /** Shows a notification on Windows (host_notifications.cpp); false when the host does not. */
  private static native boolean nativeShow(String key, String title, String text);

  private static native void nativeCancel(String key);

  /** The key of the next notification the user clicks on Windows; null once the runtime stops. */
  private static native String nativeNextClick();

  private boolean clicksWatched;

  /**
   * Its title and text (Notification.EXTRA_TITLE, EXTRA_TEXT; the application's label when it
   * has no title) to Windows; the first one shown starts the thread that answers clicks.
   */
  private void showOnHost(StatusBarNotification n) {
    Object extras = aa.host.Reflect.get(n.getNotification(), "extras");
    Object title = extras != null ? aa.host.Reflect.call(extras, "getCharSequence", "android.title") : null;
    Object text = extras != null ? aa.host.Reflect.call(extras, "getCharSequence", "android.text") : null;
    String shownTitle = title != null ? title.toString() : n.getPackageName();
    if (title == null) {
      try {
        android.content.pm.ApplicationInfo ai = packages.getApplicationInfo(n.getPackageName(), 0L, n.getUserId());
        // PackageItemInfo.loadLabel, through the package manager of the system context.
        Object label = ai != null ? aa.host.Reflect.call(ai, "loadLabel",
            aa.host.Reflect.call(ActivityThread.currentSystemContext(), "getPackageManager")) : null;
        if (label != null) shownTitle = label.toString();
      } catch (RuntimeException ignored) {
        // the package's name stays
      }
    }
    if (!nativeShow(n.getKey(), shownTitle, text != null ? text.toString() : "")) return;
    if (!clicksWatched) {
      clicksWatched = true;
      Thread watcher = new Thread(this::answerClicks, "NotificationClicks");
      watcher.setDaemon(true);
      watcher.start();
    }
  }

  /**
   * NotificationClickHandler (SystemUI): a click sends the notification's contentIntent and, with
   * FLAG_AUTO_CANCEL, cancels it (NotificationManagerService.onNotificationClick).
   */
  private void answerClicks() {
    for (String key; (key = nativeNextClick()) != null;) {
      StatusBarNotification n;
      synchronized (this) {
        int index = indexOf(key);
        n = index >= 0 ? notifications.get(index) : null;
      }
      if (n == null) continue;
      System.err.println("I/NotificationService: [AnyAndroid] clic sur la notification " + key);
      Object intent = aa.host.Reflect.get(n.getNotification(), "contentIntent");
      if (intent != null) {
        try {
          aa.host.Reflect.call(intent, "send");
        } catch (RuntimeException e) {
          System.err.println("W/NotificationService: contentIntent of " + key + " not sent: " + e);
        }
      }
      if ((n.getNotification().flags & FLAG_AUTO_CANCEL) != 0) {
        cancelNotificationInternal(n.getPackageName(), n.getTag(), n.getId(), n.getUserId(), 0);
      }
    }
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
        nativeCancel(n.getKey());
        return true;
      }
    }
    return false;
  }

  /** An application cannot cancel the notification of its foreground service or job. */
  @Override
  public void cancelNotificationWithTag(String pkg, String opPkg, String tag, int id, int userId) {
    int uid = Binder.getCallingUid();
    int user = handleIncomingUser(userId, uid);
    if (resolveNotificationUid(opPkg, pkg, uid, user) == -1) {
      System.err.println("W/NotificationService: " + opPkg + ":" + uid + " trying to cancel notification for nonexistent pkg "
          + pkg + " in user " + userId);
      return;
    }
    if (!pkg.equals(opPkg)) {  // a delegate cancels what it posted, nothing else
      synchronized (this) {
        for (StatusBarNotification n : notifications) {
          if (n.getPackageName().equals(pkg) && n.getId() == id && n.getUserId() == user
              && java.util.Objects.equals(n.getTag(), tag) && !n.getOpPkg().equals(opPkg)) {
            throw new SecurityException(opPkg + " does not have permission to cancel a notification they did not post "
                + tag + " " + id);
          }
        }
      }
    }
    cancelNotificationInternal(pkg, tag, id, user, FLAG_FOREGROUND_SERVICE | FLAG_USER_INITIATED_JOB);
  }

  /**
   * resolveNotificationUid: an application acts for itself, the system for any package, a delegate
   * for the package that named it. -1 when the package is not installed.
   */
  private int resolveNotificationUid(String callingPkg, String targetPkg, int callingUid, int userId) {
    int targetUid = packages.getPackageUid(targetPkg, 0, userId);
    if (targetUid == -1 || callingUid == SYSTEM_UID || callingUid == 0) return targetUid;
    if (targetUid == callingUid
        && (targetPkg.equals(callingPkg) || packages.getPackageUid(callingPkg, 0, userId) == callingUid)) {
      return callingUid;
    }
    if (channels.isDelegateAllowed(targetPkg, targetUid, callingPkg, callingUid)) return targetUid;
    throw new SecurityException("Caller " + callingPkg + ":" + callingUid + " cannot post for pkg " + targetPkg
        + " in user " + userId);
  }

  @Override
  public synchronized void cancelAllNotifications(String pkg, int userId) {
    int uid = checkCallerIsSameApp(pkg);
    int user = handleIncomingUser(userId, uid);
    notifications.removeIf(n -> {
      boolean gone = n.getPackageName().equals(pkg) && n.getUserId() == user
          && (n.getNotification().flags & (FLAG_FOREGROUND_SERVICE | FLAG_USER_INITIATED_JOB)) == 0;
      if (gone) nativeCancel(n.getKey());
      return gone;
    });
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

  /** checkCallerIsSystemOrSameApp: the system and the phone (isUidSystemOrPhone) may name any package. */
  private int checkCallerIsSystemOrSameApp(String pkg) {
    int uid = Binder.getCallingUid();
    return uid == 0 || uid == SYSTEM_UID || uid == 1001 ? uid : checkCallerIsSameApp(pkg);
  }

  /** getNotificationChannels: a package that may post as the target (canNotifyAsPackage) reads its channels. */
  private int targetUid(String callingPkg, String targetPkg, int userId) {
    if (userId != 0 || !canNotifyAsPackage(callingPkg, targetPkg, userId)) {
      throw new SecurityException("Pkg " + callingPkg + " cannot read channels for " + targetPkg + " in " + userId);
    }
    return packages.getPackageUid(targetPkg, 0, userId);
  }

  // --- Delegates (NotificationManager.setNotificationDelegate, notifyAsPackage) ---------------------

  /** Null takes the delegation back; a package that is not installed is ignored. */
  @Override
  public void setNotificationDelegate(String callingPkg, String delegate) {
    int uid = checkCallerIsSameApp(callingPkg);
    if (delegate == null) {
      channels.revokeNotificationDelegate(callingPkg, uid);
      return;
    }
    int delegateUid = packages.getPackageUid(delegate, 0, 0);
    if (delegateUid != -1) channels.setNotificationDelegate(callingPkg, uid, delegate, delegateUid);
  }

  @Override
  public String getNotificationDelegate(String callingPkg) {
    checkCallerIsSystemOrSameApp(callingPkg);
    return channels.getNotificationDelegate(callingPkg, Binder.getCallingUid());
  }

  @Override
  public boolean canNotifyAsPackage(String callingPkg, String targetPkg, int userId) {
    int uid = checkCallerIsSameApp(callingPkg);
    if (userId != 0) {
      if (!holds("android.permission.INTERACT_ACROSS_USERS", uid)) {
        throw new SecurityException("canNotifyAsPackage for user " + userId + ": Neither user " + uid
            + " nor current process has android.permission.INTERACT_ACROSS_USERS.");
      }
      return false;  // no other user, no package there
    }
    if (callingPkg.equals(targetPkg)) return true;
    int targetUid = packages.getPackageUid(targetPkg, 0, userId);
    return targetUid != -1 && channels.isDelegateAllowed(targetPkg, targetUid, callingPkg, uid);
  }

  /** canBePromoted (checkPostPromotedNotificationPermission): the permission of live updates. */
  @Override
  public boolean canBePromoted(String callingPkg) {
    int uid = checkCallerIsSameApp(callingPkg);
    return packages.checkUidPermission("android.permission.POST_PROMOTED_NOTIFICATIONS", uid) == 0;
  }

  // --- Do not disturb access --------------------------------------------------------------------------

  /**
   * checkPolicyAccess: a package that holds MANAGE_NOTIFICATIONS. Nobody was given the access in
   * the settings (no approved condition provider) and there is no device or profile owner.
   */
  private boolean checkPolicyAccess(String pkg) {
    int uid = packages.getPackageUid(pkg, 0, 0);
    return uid != -1 && (uid == 0 || uid == SYSTEM_UID
        || packages.checkUidPermission("android.permission.MANAGE_NOTIFICATIONS", uid) == 0);
  }

  @Override
  public boolean isNotificationPolicyAccessGranted(String pkg) {
    return checkPolicyAccess(pkg);
  }

  @Override
  public boolean isNotificationPolicyAccessGrantedForPackage(String pkg) {
    try {
      checkCallerIsSystemOrSameApp(pkg);
    } catch (SecurityException e) {  // enforceSystemOrSystemUIOrSamePackage
      int uid = Binder.getCallingUid();
      if (!holds("android.permission.STATUS_BAR_SERVICE", uid)) {
        throw new SecurityException("request policy access status for another package: Neither user " + uid
            + " nor current process has android.permission.STATUS_BAR_SERVICE.");
      }
    }
    return checkPolicyAccess(pkg);
  }

  /**
   * requestBindProvider (ConditionProviderService.requestRebind): ManagedServices.setComponentState
   * binds again a provider that had asked to be unbound; none is approved nor bound here, so none
   * has, and Android then returns without doing anything either.
   */
  @Override
  public void requestBindProvider(android.content.ComponentName component) {
    checkCallerIsSystemOrSameApp(component.getPackageName());
  }

  // --- Channel groups -----------------------------------------------------------------------------------

  @Override
  public ParceledListSlice getNotificationChannelGroups(String pkg) {
    checkCallerIsSystemOrSameApp(pkg);
    return new ParceledListSlice<>(channels.getGroupsWithChannels(pkg, Binder.getCallingUid()));
  }

  @Override
  public ParceledListSlice getNotificationChannelGroupsWithoutChannels(String pkg) {
    checkCallerIsSystemOrSameApp(pkg);
    return new ParceledListSlice<>(channels.getGroups(pkg, Binder.getCallingUid()));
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

  /**
   * deleteNotificationChannelGroup: each channel of the group is deleted with its notifications
   * (refused while a foreground service posts on one), then the group.
   */
  public void deleteNotificationChannelGroup(String pkg, String groupId) {
    int uid = checkCallerIsSameApp(pkg);
    for (String channelId : channels.channelsOfGroup(pkg, uid, groupId)) {
      if (!NotificationChannels.DEFAULT_CHANNEL_ID.equals(channelId)) deleteNotificationChannel(pkg, channelId);
    }
    channels.deleteNotificationChannelGroup(pkg, uid, groupId);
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

  // --- Do not disturb (ZenModeHelper), read-only ------------------------------------------

  private android.service.notification.ZenModeConfig zenConfig;

  /**
   * ZenModeHelper's configuration: ZenModeConfig.getDefaultConfig(), completed as
   * ZenModeHelper.updateDefaultConfig does with the system context (default rules' policies,
   * SystemZenRules.maybeUpgradeRules, their names and trigger descriptions in the current
   * locale), never changed here.
   */
  private synchronized android.service.notification.ZenModeConfig zenConfig() {
    if (zenConfig == null) {
      Class<?> type = aa.host.Reflect.type("android.service.notification.ZenModeConfig");
      Object config = aa.host.Reflect.callStatic(type, "getDefaultConfig");
      Object context = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.app.ActivityThread"), "currentSystemContext");
      // updateDefaultAutomaticRulePolicies
      java.util.Map<?, ?> rules = (java.util.Map<?, ?>) aa.host.Reflect.get(config, "automaticRules");
      java.util.Collection<?> defaultIds = (java.util.Collection<?>) aa.host.Reflect.callStatic(type, "getDefaultRuleIds");
      Object defaultPolicy = aa.host.Reflect.call(config, "getZenPolicy");
      for (Object rule : rules.values()) {
        if (defaultIds.contains(aa.host.Reflect.get(rule, "id")) && aa.host.Reflect.get(rule, "zenPolicy") == null) {
          aa.host.Reflect.set(rule, "zenPolicy", aa.host.Reflect.call(defaultPolicy, "copy"));
        }
      }
      Class<?> systemRules = aa.host.Reflect.type("android.service.notification.SystemZenRules");
      aa.host.Reflect.callStatic(systemRules, "maybeUpgradeRules", context, config);
      // updateRuleStringsForCurrentLocale
      Object res = aa.host.Reflect.call(context, "getResources");
      String events = (String) aa.host.Reflect.getStatic(type, "EVENTS_OBSOLETE_RULE_ID");
      String night = (String) aa.host.Reflect.getStatic(type, "EVERY_NIGHT_DEFAULT_RULE_ID");
      for (Object rule : rules.values()) {
        Object id = aa.host.Reflect.get(rule, "id");
        String name = events.equals(id) ? "zen_mode_default_events_name"
            : night.equals(id) ? "zen_mode_default_every_night_name" : null;
        if (name != null) {
          int resId = (Integer) aa.host.Reflect.call(res, "getIdentifier", name, "string", "android");
          aa.host.Reflect.set(rule, "name", aa.host.Reflect.call(res, "getString", resId));
        }
        aa.host.Reflect.callStatic(systemRules, "updateTriggerDescription", context, rule);
      }
      zenConfig = (android.service.notification.ZenModeConfig) config;
    }
    return zenConfig;
  }

  private boolean holds(String permission, int uid) {
    return uid == 0 || uid == 1000 || uid == 1001 || packages.checkUidPermission(permission, uid) == 0;
  }

  /** getZenModeConfig: enforceSystemOrSystemUI (system, phone or STATUS_BAR_SERVICE). */
  public android.service.notification.ZenModeConfig getZenModeConfig() {
    int uid = android.os.Binder.getCallingUid();
    if (!holds("android.permission.STATUS_BAR_SERVICE", uid)) {
      throw new SecurityException("INotificationManager.getZenModeConfig: Neither user " + uid
          + " nor current process has android.permission.STATUS_BAR_SERVICE.");
    }
    return (android.service.notification.ZenModeConfig) aa.host.Reflect.call(zenConfig(), "copy");
  }

  /** getZenMode: ZEN_MODE_OFF, do not disturb never being turned on here. */
  public int getZenMode() {
    return 0;
  }

  /**
   * getAutomaticZenRules: enforcePolicyAccess (MANAGE_NOTIFICATIONS, which also lets the caller
   * manage every rule: canManageAutomaticZenRule), then each rule of the configuration as
   * ZenModeHelper.zenRuleToAutomaticZenRule converts it, with its id (AzrWithId).
   */
  public android.content.pm.ParceledListSlice getAutomaticZenRules() {
    int uid = android.os.Binder.getCallingUid();
    if (!holds("android.permission.MANAGE_NOTIFICATIONS", uid)) {
      throw new SecurityException("Notification policy access denied calling getAutomaticZenRules");
    }
    java.util.Map<?, ?> rules = (java.util.Map<?, ?>) aa.host.Reflect.get(zenConfig(), "automaticRules");
    java.util.List<Object> out = new java.util.ArrayList<>();
    try {
      Class<?> azr = aa.host.Reflect.type("android.app.AutomaticZenRule");
      Class<?> withId = aa.host.Reflect.type("android.app.AutomaticZenRule$AzrWithId");
      for (Object rule : rules.values()) {
        out.add(withId.getConstructor(String.class, azr).newInstance(aa.host.Reflect.get(rule, "id"), toAutomaticZenRule(rule)));
      }
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
    return new android.content.pm.ParceledListSlice<>(out);
  }

  /** ZenModeHelper.zenRuleToAutomaticZenRule. */
  private static Object toAutomaticZenRule(Object rule) throws ReflectiveOperationException {
    Class<?> builderType = aa.host.Reflect.type("android.app.AutomaticZenRule$Builder");
    Object b = builderType.getConstructor(String.class, android.net.Uri.class)
        .newInstance(aa.host.Reflect.get(rule, "name"), aa.host.Reflect.get(rule, "conditionId"));
    String pkg = (String) aa.host.Reflect.get(rule, "pkg");
    aa.host.Reflect.call(b, "setManualInvocationAllowed", (Boolean) aa.host.Reflect.get(rule, "allowManualInvocation"));
    aa.host.Reflect.call(b, "setPackage", pkg);
    aa.host.Reflect.call(b, "setCreationTime", (Long) aa.host.Reflect.get(rule, "creationTime"));
    aa.host.Reflect.call(b, "setIconResId", iconResId(pkg, (String) aa.host.Reflect.get(rule, "iconResName")));
    aa.host.Reflect.call(b, "setType", (Integer) aa.host.Reflect.get(rule, "type"));
    Object policy = aa.host.Reflect.get(rule, "zenPolicy");
    if (policy != null) aa.host.Reflect.call(b, "setZenPolicy", policy);
    Object effects = aa.host.Reflect.get(rule, "zenDeviceEffects");
    if (effects != null) aa.host.Reflect.call(b, "setDeviceEffects", effects);
    aa.host.Reflect.call(b, "setEnabled", (Boolean) aa.host.Reflect.get(rule, "enabled"));
    aa.host.Reflect.call(b, "setInterruptionFilter", (Integer) aa.host.Reflect.callStatic(
        aa.host.Reflect.type("android.app.NotificationManager"), "zenModeToInterruptionFilter",
        (Integer) aa.host.Reflect.get(rule, "zenMode")));
    Object owner = aa.host.Reflect.get(rule, "component");
    if (owner != null) aa.host.Reflect.call(b, "setOwner", owner);
    Object config = aa.host.Reflect.get(rule, "configurationActivity");
    if (config != null) aa.host.Reflect.call(b, "setConfigurationActivity", config);
    Object trigger = aa.host.Reflect.get(rule, "triggerDescription");
    if (trigger != null) aa.host.Reflect.call(b, "setTriggerDescription", trigger);
    return aa.host.Reflect.call(b, "build");
  }

  /** drawableResNameToResId: the platform's resources for "android" (the default rules' package). */
  private static int iconResId(String pkg, String name) {
    if (name == null || name.isEmpty() || !"android".equals(pkg)) return 0;
    Object res = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.content.res.Resources"), "getSystem");
    return (Integer) aa.host.Reflect.call(res, "getIdentifier", name, null, null);
  }

  /** The policy of the configuration (ZenModeConfig.toNotificationPolicy). */
  public android.app.NotificationManager.Policy getConsolidatedNotificationPolicy() {
    return (android.app.NotificationManager.Policy) aa.host.Reflect.call(zenConfig(), "toNotificationPolicy");
  }

  public android.app.NotificationManager.Policy getNotificationPolicy(String pkg) {
    return getConsolidatedNotificationPolicy();
  }

  /** No effects suppressor (no condition provider runs). */
  public android.content.ComponentName getEffectsSuppressor() {
    return null;
  }
}
