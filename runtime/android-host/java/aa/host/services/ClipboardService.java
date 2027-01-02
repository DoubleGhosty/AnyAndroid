package aa.host.services;

import android.content.ClipData;
import android.content.ClipDescription;
import android.content.Intent;
import android.content.IOnPrimaryClipChangedListener;
import android.os.Binder;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.PersistableBundle;
import android.os.RemoteCallbackList;
import android.os.RemoteException;
import java.util.HashSet;
import java.util.Set;

/**
 * The "clipboard" service (ClipboardService of android-17.0.0_r1, its ClipboardImpl): the primary
 * clip of the device's only user and display (user 0, DEVICE_ID_DEFAULT), the package and uid
 * that set it, and the listeners of its changes.
 *
 * <p>Reproduced from AOSP:
 * <ul>
 *   <li>setPrimaryClip: IllegalArgumentException("No items") for a clip without item; the
 *       description gets the time of the change (setTimestamp); the listeners are called
 *       (dispatchPrimaryClipChanged through a RemoteCallbackList, the dead ones dropped) when
 *       their package may read the clipboard; setting nothing over nothing calls no one;
 *   <li>setPrimaryClipAsPackage and getPrimaryClipSource need SET_CLIP_SOURCE (signature):
 *       the source package is the one given, else the caller's;
 *   <li>clipboardAccessAllowed: the package must be the caller's (AppOpsManager.checkPackage:
 *       SecurityException otherwise); writing is always allowed; reading (getPrimaryClip,
 *       getPrimaryClipDescription, hasPrimaryClip, hasClipboardText, getPrimaryClipSource, and
 *       the listeners' calls) only with READ_CLIPBOARD_IN_BACKGROUND or when the caller's uid
 *       owns the focused window, here the application of the top activity (WindowManagerInternal
 *       .isUidFocused); otherwise null or false, as on a device;
 *   <li>the auto-clear after DEFAULT_CLIPBOARD_TIMEOUT_MILLIS (one hour, auto_clear_enabled is
 *       true by default), rescheduled by every write and every read of the clip;
 *   <li>the content URIs of a clip (checkDataOwner, addActiveOwnerLocked, revokeUris): only who may
 *       give them copies them (SecurityException otherwise); a package that reads the clip may read
 *       them while it is the clip, granted by who copied it; when that fails the clip is cleared;
 *   <li>areClipboardAccessNotificationsEnabledForUser and its setter need
 *       MANAGE_CLIPBOARD_ACCESS_NOTIFICATION; the default is
 *       ClipboardManager.DEVICE_CONFIG_DEFAULT_SHOW_ACCESS_NOTIFICATIONS (true).
 * </ul>
 *
 * <p>Not done: the default IME's access (no IME here), content capture and augmented autofill
 * services, virtual devices and related profiles (none here), the "pasted from your clipboard"
 * toast, the text classification of the clip, its statistics, and the keyguard (no lock screen: never locked).
 * The access-notification setting is kept in memory, not in Settings.Secure.
 *
 * <p>The PC's clipboard (bridge.h, HostClipboard), when there is one, is the device's, as the emulator's is
 * (EmulatorClipboardMonitor: a "host clipboard" clip set by the system): what is copied on one side is pasted on the
 * other. Unlike there, it is read only once an application that may read the clipboard asks, and only while the
 * window has the keyboard; with its formatting (HTML), and whether it is a secret (EXTRA_IS_SENSITIVE). Without a text,
 * the files and the picture copied on the PC are URIs of {@link HostFiles}; a picture that an application copies is
 * read as its reader would, and goes to the PC. No auto-clear then: the clip is the PC's.
 */
public final class ClipboardService extends android.content.IClipboard.Stub {
  /** ClipboardService.DEFAULT_CLIPBOARD_TIMEOUT_MILLIS. */
  private static final long DEFAULT_CLIPBOARD_TIMEOUT_MILLIS = 3600000;
  private static final int PER_USER_RANGE = 100000;  // UserHandle.PER_USER_RANGE
  private static final int NOBODY_UID = 9999;        // Process.NOBODY_UID
  private static final int SYSTEM_UID = 1000;        // Process.SYSTEM_UID
  private static final String EXTRA_IS_SENSITIVE = "android.content.extra.IS_SENSITIVE";  // ClipDescription
  private static final int PERMISSION_GRANTED = 0;
  private static final int FLAG_GRANT_READ_URI_PERMISSION = 1;  // Intent
  private static final int MAX_PICTURE_BYTES = 128 << 20;  // EmulatorClipboardMonitor.MAX_CLIPBOARD_BYTES
  /** ClipboardService.ACCESS_NOTIFICATION_SUPPRESSION_TIMEOUT_MILLIS. */
  private static final long ACCESS_NOTIFICATION_SUPPRESSION_TIMEOUT_MILLIS = 1000;

  private final PackageService packages;
  private final UriGrants grants;
  private final Object lock = new Object();

  /** ClipboardService.Clipboard of user 0 on the default device. */
  private final RemoteCallbackList<IOnPrimaryClipChangedListener> listeners = new RemoteCallbackList<>();
  private ClipData primaryClip;
  private int primaryClipUid = NOBODY_UID;
  private String primaryClipPackage;
  /** mPermissionOwner: holds what the readers of primaryClip may read, and those readers. */
  private final UriGrants.Owner permissionOwner;
  private final Set<String> activePermissionOwners = new HashSet<>();

  private boolean showAccessNotifications = true;
  /** mUserAuthorizedClipAccesses: uid -> end of the suppression (elapsedRealtime). */
  private final java.util.Map<Integer, Long> authorizedAccesses = new java.util.HashMap<>();

  /** mWorkerHandler, started on the first clip; its clear runnable (ClipboardClearHandler.MSG_CLEAR). */
  private Handler worker;
  private final Runnable autoClear = this::autoClear;

  /** The service, for hostClipboardChanged. */
  private static volatile ClipboardService instance;
  /** The number of the PC's clipboard that primaryClip matches. */
  private int hostSequence;

  /** ListenerInfo: who registered a listener. */
  private static final class ListenerInfo {
    final int uid;
    final String packageName;

    ListenerInfo(int uid, String packageName) {
      this.uid = uid;
      this.packageName = packageName;
    }
  }

  public ClipboardService(PackageService packages, ActivityService activity) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.grants = activity.uriGrants();
    this.permissionOwner = grants.newOwner();
    instance = this;
  }

  // --- The PC's clipboard --------------------------------------------------------------------

  /** Whether the window has the keyboard (true without a window). */
  private static native boolean nativeHostFocused();

  /** Another number after each change of the PC's clipboard; 0 without one. */
  private static native int nativeHostSequence();

  /**
   * Its text ("" without one), its HTML or null, "" when it is a secret or null, then the files it has when it has no
   * text, four strings each (HostFiles.clip); null while a program keeps it.
   */
  private static native String[] nativeReadHostClip();

  /** The clipboard's number after this change, 0 when the PC refused it. */
  private static native int nativeWriteHostClip(String text, String html, boolean sensitive);

  /** The same with a picture, in a format that Android reads. */
  private static native int nativeWriteHostPicture(byte[] picture, boolean sensitive);

  /** From the host: another program changed the PC's clipboard, or the window got the keyboard back. */
  private static void hostClipboardChanged() {
    ClipboardService service = instance;
    if (service == null) return;
    synchronized (service.lock) {
      if (service.listeners.getRegisteredCallbackCount() > 0) service.syncFromHostLocked();
    }
  }

  /** The device's clip is the PC's, when it changed since. */
  private void syncFromHostLocked() {
    int sequence = nativeHostSequence();
    if (sequence == 0 || sequence == hostSequence || !nativeHostFocused()) return;
    String[] host = nativeReadHostClip();
    if (host == null) return;
    hostSequence = sequence;
    ClipData clip = null;
    if (!host[0].isEmpty()) {
      clip = host[1] == null ? new ClipData("host clipboard", new String[] {"text/plain"}, new ClipData.Item(host[0]))
          : new ClipData("host clipboard", new String[] {"text/html"}, new ClipData.Item(host[0], host[1]));
    } else if (host.length > 3) {
      clip = HostFiles.clip("host clipboard", host, 3);
    }
    if (clip != null) {
      PersistableBundle extras = new PersistableBundle();
      extras.putBoolean("com.android.systemui.SUPPRESS_CLIPBOARD_OVERLAY", true);
      if (host[2] != null) extras.putBoolean(EXTRA_IS_SENSITIVE, true);
      clip.getDescription().setExtras(extras);
    }
    // The system may not give a URI permission, the owner of the files does.
    setPrimaryClipLocked(clip, host.length > 3 ? HostFiles.UID : SYSTEM_UID, null);
  }

  /** EmulatorClipboardMonitor.accept: the text of the first item, "" without one; here, a picture too. */
  private void writeToHostLocked(ClipData clip) {
    int sequence = nativeHostSequence();
    if (sequence == 0) return;
    // What was copied on the PC since is not the application's to clear.
    if (clip == null && sequence != hostSequence) return;
    ClipData.Item item = clip == null ? null : clip.getItemAt(0);
    CharSequence text = item == null ? null : item.getText();
    ClipDescription description = clip == null ? null : clip.getDescription();
    PersistableBundle extras = description == null ? null : description.getExtras();
    boolean sensitive = extras != null && extras.getBoolean(EXTRA_IS_SENSITIVE);
    if (text == null && description != null && item.getUri() != null && description.hasMimeType("image/*")) {
      // Its provider answers, whenever it does: the PC keeps what it has meanwhile.
      hostSequence = sequence;
      new Thread(() -> copyPicture(clip, item.getUri(), sequence, sensitive), "ClipboardPicture").start();
      return;
    }
    int written = nativeWriteHostClip(text == null ? "" : text.toString(), item == null ? null : item.getHtmlText(), sensitive);
    // Refused (another program keeps the clipboard): the device's clip stays until the PC's next change.
    hostSequence = written != 0 ? written : sequence;
  }

  /** The picture of a clip goes to the PC, unless one of the two has changed meanwhile. */
  private void copyPicture(ClipData clip, android.net.Uri uri, int sequence, boolean sensitive) {
    byte[] picture;
    try (java.io.InputStream in = android.app.ActivityThread.currentSystemContext().getContentResolver().openInputStream(uri)) {
      picture = in.readNBytes(MAX_PICTURE_BYTES + 1);
    } catch (Exception e) {
      System.err.println("W/ClipboardService: [AnyAndroid] image non copiée sur le PC : " + e);
      return;
    }
    if (picture.length > MAX_PICTURE_BYTES) return;
    synchronized (lock) {
      if (primaryClip != clip || nativeHostSequence() != sequence) return;
      int written = nativeWriteHostPicture(picture, sensitive);
      if (written != 0) hostSequence = written;
    }
  }

  /**
   * getIntendingUid: the caller's uid in the user it runs as. UserManager.supportsMultipleUsers()
   * is false here (one user), so the userId given is not checked further, as in AOSP.
   */
  private static int intendingUid() {
    return Binder.getCallingUid();
  }

  // --- IClipboard --------------------------------------------------------------------------

  public void setPrimaryClip(ClipData clip, String callingPackage, String attributionTag, int userId, int deviceId) {
    checkAndSetPrimaryClip(clip, callingPackage, callingPackage);
  }

  public void setPrimaryClipAsPackage(ClipData clip, String callingPackage, String attributionTag, int userId,
      int deviceId, String sourcePackage) {
    enforceSetClipSource();
    checkAndSetPrimaryClip(clip, callingPackage, sourcePackage);
  }

  public void clearPrimaryClip(String callingPackage, String attributionTag, int userId, int deviceId) {
    int uid = intendingUid();
    if (!accessAllowed(false, callingPackage, uid)) return;
    synchronized (lock) {
      if (worker != null) worker.removeCallbacks(autoClear);
      writeToHostLocked(null);
      setPrimaryClipLocked(null, uid, callingPackage);
    }
  }

  public ClipData getPrimaryClip(String pkg, String attributionTag, int userId, int deviceId) {
    int uid = intendingUid();
    if (!accessAllowed(true, pkg, uid)) return null;
    synchronized (lock) {
      syncFromHostLocked();
      try {
        addActiveOwnerLocked(pkg);
      } catch (SecurityException e) {
        System.err.println("I/ClipboardService: Could not grant permission to primary clip. Clearing clipboard.");
        setPrimaryClipLocked(null, uid, pkg);
        return null;
      }
      if (primaryClip != null) scheduleAutoClearLocked();
      return primaryClip;
    }
  }

  public ClipDescription getPrimaryClipDescription(String callingPackage, String attributionTag, int userId,
      int deviceId) {
    if (!accessAllowed(true, callingPackage, intendingUid())) return null;
    synchronized (lock) {
      syncFromHostLocked();
      return primaryClip != null ? primaryClip.getDescription() : null;
    }
  }

  public boolean hasPrimaryClip(String callingPackage, String attributionTag, int userId, int deviceId) {
    if (!accessAllowed(true, callingPackage, intendingUid())) return false;
    synchronized (lock) {
      syncFromHostLocked();
      return primaryClip != null;
    }
  }

  public void addPrimaryClipChangedListener(IOnPrimaryClipChangedListener listener, String callingPackage,
      String attributionTag, int userId, int deviceId) {
    int uid = intendingUid();
    synchronized (lock) {
      listeners.register(listener, new ListenerInfo(uid, callingPackage));
    }
  }

  public void removePrimaryClipChangedListener(IOnPrimaryClipChangedListener listener, String callingPackage,
      String attributionTag, int userId, int deviceId) {
    synchronized (lock) {
      listeners.unregister(listener);
    }
  }

  public boolean hasClipboardText(String callingPackage, String attributionTag, int userId, int deviceId) {
    if (!accessAllowed(true, callingPackage, intendingUid())) return false;
    synchronized (lock) {
      syncFromHostLocked();
      if (primaryClip == null) return false;
      CharSequence text = primaryClip.getItemAt(0).getText();
      return text != null && text.length() > 0;
    }
  }

  public String getPrimaryClipSource(String callingPackage, String attributionTag, int userId, int deviceId) {
    enforceSetClipSource();
    if (!accessAllowed(true, callingPackage, intendingUid())) return null;
    synchronized (lock) {
      syncFromHostLocked();
      return primaryClip != null ? primaryClipPackage : null;
    }
  }

  public boolean areClipboardAccessNotificationsEnabledForUser(int userId) {
    enforceManageAccessNotification();
    synchronized (lock) {
      return showAccessNotifications;
    }
  }

  public void setClipboardAccessNotificationsEnabledForUser(boolean enable, int userId) {
    enforceManageAccessNotification();
    synchronized (lock) {
      showAccessNotifications = enable;
    }
  }

  /**
   * notifyUserAuthorizedClipAccess (ClipboardManagerInternal's at the AOSP tag, an AIDL method in
   * the image's framework.jar, whose stub enforces MANAGE_CLIPBOARD_ACCESS_NOTIFICATION): the
   * uid's reads show no access notification for a second. No notification is ever shown here;
   * the suppression is only kept.
   */
  public void notifyUserAuthorizedClipAccess(int uid) {
    enforce("android.permission.MANAGE_CLIPBOARD_ACCESS_NOTIFICATION", null);
    long now = android.os.SystemClock.elapsedRealtime();
    synchronized (lock) {
      authorizedAccesses.values().removeIf(end -> end < now);
      authorizedAccesses.put(uid, now + ACCESS_NOTIFICATION_SUPPRESSION_TIMEOUT_MILLIS);
    }
  }

  // --- ClipboardService's internals --------------------------------------------------------

  private void checkAndSetPrimaryClip(ClipData clip, String callingPackage, String sourcePackage) {
    if (clip == null || clip.getItemCount() <= 0) throw new IllegalArgumentException("No items");
    int uid = intendingUid();
    if (!accessAllowed(false, callingPackage, uid)) return;
    forEachUri(clip, uri -> grants.checkMayGrant(uid, uri, FLAG_GRANT_READ_URI_PERMISSION));  // checkDataOwner
    synchronized (lock) {
      scheduleAutoClearLocked();
      writeToHostLocked(clip);
      setPrimaryClipLocked(clip, uid, sourcePackage);
    }
  }

  /** setPrimaryClipInternalNoClassifyLocked. */
  private void setPrimaryClipLocked(ClipData clip, int uid, String sourcePackage) {
    permissionOwner.removeUriPermissions();  // revokeUris
    activePermissionOwners.clear();
    if (clip == null && primaryClip == null) return;
    primaryClip = clip;
    if (clip != null) {
      primaryClipUid = uid;
      primaryClipPackage = sourcePackage;
      ClipDescription description = clip.getDescription();
      if (description != null) description.setTimestamp(System.currentTimeMillis());
    } else {
      primaryClipUid = NOBODY_UID;
      primaryClipPackage = null;
    }
    sendClipChangedBroadcastLocked();
  }

  /** The content URIs that an item of the clip names, or its intent. */
  private static void forEachUri(ClipData clip, java.util.function.Consumer<android.net.Uri> action) {
    for (int i = 0; i < clip.getItemCount(); i++) {
      ClipData.Item item = clip.getItemAt(i);
      Intent intent = item.getIntent();
      for (android.net.Uri uri : new android.net.Uri[] {item.getUri(), intent == null ? null : intent.getData()}) {
        if (uri != null && "content".equals(uri.getScheme())) action.accept(uri);
      }
    }
  }

  /** addActiveOwnerLocked: the package that reads the clip may read what it names, on behalf of who copied it. */
  private void addActiveOwnerLocked(String pkg) {
    if (primaryClip == null || activePermissionOwners.contains(pkg)) return;
    forEachUri(primaryClip, uri -> grants.grantFromOwner(permissionOwner, primaryClipUid, pkg, uri, FLAG_GRANT_READ_URI_PERMISSION));
    activePermissionOwners.add(pkg);
  }

  /** sendClipChangedBroadcast: each listener whose package may read the clipboard. */
  private void sendClipChangedBroadcastLocked() {
    int n = listeners.beginBroadcast();
    try {
      for (int i = 0; i < n; i++) {
        try {
          ListenerInfo li = (ListenerInfo) listeners.getBroadcastCookie(i);
          if (accessAllowed(true, li.packageName, li.uid)) listeners.getBroadcastItem(i).dispatchPrimaryClipChanged();
        } catch (RemoteException | SecurityException e) {
          // RemoteCallbackList drops the dead listeners itself.
        }
      }
    } finally {
      listeners.finishBroadcast();
    }
  }

  /** scheduleAutoClear: the clip is cleared an hour after its last write or read. */
  private void scheduleAutoClearLocked() {
    if (nativeHostSequence() != 0) return;
    if (worker == null) {
      HandlerThread thread = new HandlerThread("ClipboardService");
      thread.start();
      worker = new Handler(thread.getLooper());
    }
    worker.removeCallbacks(autoClear);
    worker.postDelayed(autoClear, DEFAULT_CLIPBOARD_TIMEOUT_MILLIS);
  }

  /** ClipboardClearHandler.MSG_CLEAR. */
  private void autoClear() {
    synchronized (lock) {
      if (primaryClip != null) setPrimaryClipLocked(null, primaryClipUid, null);
    }
  }

  /**
   * clipboardAccessAllowed (OP_READ_CLIPBOARD and OP_WRITE_CLIPBOARD keep their default mode,
   * allowed, AppOpsService): the package must be the uid's; writing is allowed; reading needs
   * READ_CLIPBOARD_IN_BACKGROUND or the focus.
   */
  private boolean accessAllowed(boolean read, String callingPackage, int uid) {
    checkPackage(uid, callingPackage);
    if (!read) return true;
    if (packages.checkUidPermission("android.permission.READ_CLIPBOARD_IN_BACKGROUND", uid) == PERMISSION_GRANTED) return true;
    if (uid == focusedUid()) return true;
    System.err.println("E/ClipboardService: Denying clipboard access to " + callingPackage
        + ", application is not in focus nor is it a system service for user " + (uid / PER_USER_RANGE));
    return false;
  }

  /** AppOpsManager.checkPackage. */
  private void checkPackage(int uid, String packageName) {
    if (packageName != null) {
      if ((uid == 1000 || uid == 0) && "android".equals(packageName)) return;
      if (packages.getPackageUid(packageName, 0, uid / PER_USER_RANGE) == uid) return;
    }
    throw new SecurityException("Package " + packageName + " does not belong to " + uid);
  }

  /**
   * WindowManagerInternal.isUidFocused: the uid of the top activity's application (its process
   * name up to ':' names its package), -1 with no activity.
   */
  private int focusedUid() {
    String process = ActivityTaskService.topProcessName();
    if (process == null) return -1;
    int colon = process.indexOf(':');
    return packages.getPackageUid(colon < 0 ? process : process.substring(0, colon), 0, 0);
  }

  /** @EnforcePermission(SET_CLIP_SOURCE), signature|privileged: the system only here. */
  private void enforceSetClipSource() {
    enforce("android.permission.SET_CLIP_SOURCE", null);
  }

  private void enforceManageAccessNotification() {
    enforce("android.permission.MANAGE_CLIPBOARD_ACCESS_NOTIFICATION",
        "areClipboardAccessNotificationsEnable requires permission MANAGE_CLIPBOARD_ACCESS_NOTIFICATION");
  }

  private void enforce(String permission, String message) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED) return;
    throw new SecurityException(message != null ? message
        : "Access denied, requires: " + permission);
  }
}
