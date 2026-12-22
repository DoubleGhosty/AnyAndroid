package aa.host.services;

import android.content.Intent;
import android.content.IntentSender;
import android.content.pm.IPackageInstaller;
import android.content.pm.IPackageInstallerCallback;
import android.content.pm.IPackageInstallerSession;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageParser;
import android.content.pm.ParceledListSlice;
import android.os.Binder;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/**
 * PackageManager.getPackageInstaller's service (PackageInstallerService and
 * PackageInstallerSession of Android 17), for single-package sessions installing an APK:
 *
 *  - createSession gives a session staged in /data/app/vmdl&lt;id&gt;.tmp, owned by the caller's uid
 *    ("Caller has no access to session" for another uid, as assertCallerIsOwnerOrRoot);
 *  - openWrite gives a descriptor of the staged file, written directly by the application: the
 *    device sets fw.revocable_fd (the property that makes PackageInstaller.Session write into the
 *    returned descriptor instead of through a FileBridge socket, which the processes of this
 *    device do not pass to each other);
 *  - commit parses and installs the APK (PackageService.install), then reports the status to
 *    the session's IntentSender with the extras of PackageInstallerSession.sendOnPackageInstalled
 *    (EXTRA_PACKAGE_NAME, EXTRA_SESSION_ID, EXTRA_STATUS, EXTRA_STATUS_MESSAGE, EXTRA_LEGACY_STATUS)
 *    and broadcasts ACTION_PACKAGE_ADDED. An installer without INSTALL_PACKAGES gets
 *    STATUS_PENDING_USER_ACTION and the intent of ACTION_CONFIRM_INSTALL, as on a phone; the
 *    installation then waits for setPermissionsResult (the PackageInstaller application's answer).
 *
 * Not done: multi-package and staged sessions, splits (one APK per session), updates of the
 * image's packages, signature checks on update, uninstall, archiving, callbacks.
 */
public final class PackageInstallerService extends IPackageInstaller.Stub {
  // PackageInstaller's statuses and extras (values of Android 17's framework.jar).
  private static final int STATUS_PENDING_USER_ACTION = -1, STATUS_SUCCESS = 0, STATUS_FAILURE = 1,
      STATUS_FAILURE_INVALID = 4, STATUS_FAILURE_CONFLICT = 5;
  private static final String EXTRA_STATUS = "android.content.pm.extra.STATUS";
  private static final String EXTRA_STATUS_MESSAGE = "android.content.pm.extra.STATUS_MESSAGE";
  private static final String EXTRA_PACKAGE_NAME = "android.content.pm.extra.PACKAGE_NAME";
  private static final String EXTRA_SESSION_ID = "android.content.pm.extra.SESSION_ID";
  private static final String EXTRA_LEGACY_STATUS = "android.content.pm.extra.LEGACY_STATUS";
  private static final String ACTION_CONFIRM_INSTALL = "android.content.pm.action.CONFIRM_INSTALL";
  // PackageManager.INSTALL_SUCCEEDED, INSTALL_FAILED_INVALID_APK, INSTALL_FAILED_ABORTED.
  private static final int INSTALL_SUCCEEDED = 1, INSTALL_FAILED_INVALID_APK = -2, INSTALL_FAILED_ABORTED = -115;
  // ParcelFileDescriptor.MODE_READ_WRITE | MODE_CREATE, MODE_READ_ONLY.
  private static final int MODE_READ_WRITE_CREATE = 0x30000000 | 0x08000000, MODE_READ_ONLY = 0x10000000;
  private static final int SYSTEM_UID = 1000;

  /** For ACTION_PACKAGE_ADDED (set by SystemServer once the activity manager exists). */
  public static volatile ActivityService activity;

  private final PackageService packages;
  private final Map<Integer, Session> sessions = new java.util.HashMap<>();
  private final java.util.Random random = new java.util.Random();

  public PackageInstallerService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  public int createSession(PackageInstaller.SessionParams params, String installerPackageName,
      String installerAttributionTag, int userId) {
    int uid = Binder.getCallingUid();
    synchronized (sessions) {
      int id;
      do {
        id = random.nextInt(Integer.MAX_VALUE - 1) + 1;
      } while (sessions.containsKey(id));
      Session s = new Session(id, uid, installerPackageName, params, new File("/data/app/vmdl" + id + ".tmp"));
      if (!s.stage.isDirectory() && !s.stage.mkdirs()) throw new IllegalStateException("Failed to create session directory");
      sessions.put(id, s);
      return id;
    }
  }

  public IPackageInstallerSession openSession(int sessionId) {
    return owned(sessionId);
  }

  public PackageInstaller.SessionInfo getSessionInfo(int sessionId) {
    synchronized (sessions) {
      Session s = sessions.get(sessionId);
      return s == null ? null : s.info();
    }
  }

  public void abandonSession(int sessionId) {
    owned(sessionId).abandon();
  }

  public ParceledListSlice getAllSessions(int userId) {
    List<PackageInstaller.SessionInfo> out = new ArrayList<>();
    synchronized (sessions) {
      for (Session s : sessions.values()) out.add(s.info());
    }
    return new ParceledListSlice<>(out);
  }

  public ParceledListSlice getMySessions(String installerPackageName, int userId) {
    List<PackageInstaller.SessionInfo> out = new ArrayList<>();
    synchronized (sessions) {
      for (Session s : sessions.values()) {
        if (installerPackageName != null && installerPackageName.equals(s.installer)) out.add(s.info());
      }
    }
    return new ParceledListSlice<>(out);
  }

  public ParceledListSlice getStagedSessions() {
    return new ParceledListSlice<>(new ArrayList<>());
  }

  public void registerCallback(IPackageInstallerCallback callback, int userId) {}

  public void unregisterCallback(IPackageInstallerCallback callback) {}

  /** The PackageInstaller application's answer to ACTION_CONFIRM_INSTALL. */
  public void setPermissionsResult(int sessionId, boolean accepted) {
    int uid = Binder.getCallingUid();
    if (uid != SYSTEM_UID && uid != 0 && !granted("android.permission.INSTALL_PACKAGES", uid)) {
      throw new SecurityException("Neither user " + uid + " nor current process has android.permission.INSTALL_PACKAGES.");
    }
    Session s;
    synchronized (sessions) {
      s = sessions.get(sessionId);
    }
    if (s == null) return;
    if (accepted) {
      new Thread(s::install, "PackageInstaller").start();
    } else {
      s.finish(STATUS_FAILURE, INSTALL_FAILED_ABORTED, "INSTALL_FAILED_ABORTED: User rejected permissions", null);
    }
  }

  private Session owned(int sessionId) {
    int uid = Binder.getCallingUid();
    synchronized (sessions) {
      Session s = sessions.get(sessionId);
      if (s == null || (s.uid != uid && uid != 0 && uid != SYSTEM_UID)) {
        throw new SecurityException("Caller has no access to session " + sessionId);
      }
      return s;
    }
  }

  private boolean granted(String permission, int uid) {
    return packages.checkUidPermission(permission, uid) == 0;
  }

  private static void delete(File f) {
    File[] children = f.listFiles();
    if (children != null) for (File c : children) delete(c);
    f.delete();
  }

  /** One session: its staged files, then its commit. */
  private final class Session extends IPackageInstallerSession.Stub {
    final int id, uid;
    final String installer;
    final PackageInstaller.SessionParams params;
    final File stage;
    final long created = System.currentTimeMillis();
    boolean sealed, committed;
    float progress;
    IntentSender receiver;

    Session(int id, int uid, String installer, PackageInstaller.SessionParams params, File stage) {
      this.id = id;
      this.uid = uid;
      this.installer = installer;
      this.params = params;
      this.stage = stage;
    }

    PackageInstaller.SessionInfo info() {
      PackageInstaller.SessionInfo i = new PackageInstaller.SessionInfo();
      i.sessionId = id;
      i.userId = 0;
      i.installerPackageName = installer;
      i.installerUid = uid;
      i.progress = progress;
      i.sealed = sealed;
      i.isCommitted = committed;
      i.active = !committed;
      i.mode = params.mode;
      i.installFlags = params.installFlags;
      i.installReason = params.installReason;
      i.sizeBytes = params.sizeBytes;
      i.appPackageName = params.appPackageName;
      i.originatingUid = params.originatingUid;
      i.createdMillis = created;
      i.updatedMillis = created;
      i.parentSessionId = -1;
      return i;
    }

    private File file(String name) {
      // FileUtils.isValidExtFilename: a plain name, no path.
      if (name == null || name.isEmpty() || name.contains("/") || name.equals(".") || name.equals("..")) {
        throw new IllegalArgumentException("Invalid name: " + name);
      }
      return new File(stage, name);
    }

    private void assertOpen() {
      if (sealed) throw new SecurityException("Session " + id + " is sealed");
    }

    public ParcelFileDescriptor openWrite(String name, long offsetBytes, long lengthBytes) throws java.io.IOException {
      assertOpen();
      ParcelFileDescriptor pfd = ParcelFileDescriptor.open(file(name), MODE_READ_WRITE_CREATE);
      if (offsetBytes > 0) {
        try {
          android.system.Os.lseek((java.io.FileDescriptor) aa.host.Reflect.call(pfd, "getFileDescriptor"), offsetBytes,
              0 /* SEEK_SET */);
        } catch (android.system.ErrnoException e) {
          throw new java.io.IOException(e);
        }
      }
      return pfd;
    }

    public void write(String name, long offsetBytes, long lengthBytes, ParcelFileDescriptor fd) throws java.io.IOException {
      assertOpen();
      try (java.io.InputStream in = new ParcelFileDescriptor.AutoCloseInputStream(fd);
           java.io.RandomAccessFile out = new java.io.RandomAccessFile(file(name), "rw")) {
        out.seek(Math.max(0, offsetBytes));
        byte[] buf = new byte[65536];
        long left = lengthBytes >= 0 ? lengthBytes : Long.MAX_VALUE;
        for (int n; left > 0 && (n = in.read(buf, 0, (int) Math.min(buf.length, left))) > 0; left -= n) out.write(buf, 0, n);
      }
    }

    public ParcelFileDescriptor openRead(String name) throws java.io.IOException {
      return ParcelFileDescriptor.open(file(name), MODE_READ_ONLY);
    }

    public void removeSplit(String splitName) {
      assertOpen();
    }

    public String[] getNames() {
      String[] names = stage.list();
      return names != null ? names : new String[0];
    }

    public void setClientProgress(float p) {
      progress = p;
    }

    public void addClientProgress(float p) {
      progress += p;
    }

    public void seal() {
      sealed = true;
    }

    public void close() {}

    public void abandon() {
      synchronized (sessions) {
        sessions.remove(id);
      }
      delete(stage);
    }

    public boolean isMultiPackage() {
      return false;
    }

    public boolean isStaged() {
      return false;
    }

    public int getInstallFlags() {
      return params.installFlags;
    }

    public int getParentSessionId() {
      return -1;
    }

    public int[] getChildSessionIds() {
      return new int[0];
    }

    /** PackageInstallerSession.commit: sealed, then installed now or after the user's consent. */
    public void commit(IntentSender statusReceiver, boolean forTransfer) {
      synchronized (this) {
        if (committed) throw new SecurityException("Session " + id + " has already been committed");
        sealed = true;
        committed = true;
        receiver = statusReceiver;
      }
      // PackageInstallerSession.computeUserActionRequirement: an installer holding
      // INSTALL_PACKAGES installs without asking.
      if (uid == SYSTEM_UID || uid == 0 || granted("android.permission.INSTALL_PACKAGES", uid)) {
        new Thread(this::install, "PackageInstaller").start();
        return;
      }
      Intent confirm = new Intent(ACTION_CONFIRM_INSTALL);
      confirm.putExtra(EXTRA_SESSION_ID, id);
      Intent fillIn = new Intent();
      fillIn.putExtra(EXTRA_SESSION_ID, id);
      fillIn.putExtra(EXTRA_STATUS, STATUS_PENDING_USER_ACTION);
      aa.host.Reflect.call(fillIn, "putExtra", "android.intent.extra.INTENT", confirm);
      send(fillIn);
    }

    /** installPackageLI for the session's APK; the result to the receiver, then PACKAGE_ADDED. */
    void install() {
      File apk = null;
      File[] files = stage.listFiles();
      if (files != null) {
        for (File f : files) if (f.getName().endsWith(".apk")) apk = f;
      }
      if (apk == null) {
        finish(STATUS_FAILURE_INVALID, INSTALL_FAILED_INVALID_APK, "INSTALL_FAILED_INVALID_APK: No packages staged", null);
        return;
      }
      PackageParser.Package installed;
      try {
        installed = packages.install(apk);
      } catch (java.io.IOException | RuntimeException e) {
        String message = String.valueOf(e.getMessage());
        int status = message.startsWith("INSTALL_FAILED_DUPLICATE_PACKAGE") ? STATUS_FAILURE_CONFLICT : STATUS_FAILURE_INVALID;
        finish(status, INSTALL_FAILED_INVALID_APK, message, null);
        return;
      }
      if (installed == null) {
        finish(STATUS_FAILURE_INVALID, INSTALL_FAILED_INVALID_APK, "INSTALL_FAILED_INVALID_APK: unreadable", null);
        return;
      }
      System.err.println("I/PackageManager: [AnyAndroid] installé : " + installed.packageName + " (uid "
          + installed.applicationInfo.uid + ")");
      finish(STATUS_SUCCESS, INSTALL_SUCCEEDED, "INSTALL_SUCCEEDED", installed.packageName);
      ActivityService am = activity;
      if (am != null) {
        Intent added = new Intent("android.intent.action.PACKAGE_ADDED");
        aa.host.Reflect.call(added, "setData", android.net.Uri.parse("package:" + installed.packageName));
        added.putExtra("android.intent.extra.UID", installed.applicationInfo.uid);
        am.sendSystemBroadcast(added);
      }
    }

    void finish(int status, int legacyStatus, String message, String packageName) {
      synchronized (sessions) {
        sessions.remove(id);
      }
      delete(stage);
      Intent fillIn = new Intent();
      if (packageName != null) fillIn.putExtra(EXTRA_PACKAGE_NAME, packageName);
      fillIn.putExtra(EXTRA_SESSION_ID, id);
      fillIn.putExtra(EXTRA_STATUS, status);
      fillIn.putExtra(EXTRA_STATUS_MESSAGE, message);
      fillIn.putExtra(EXTRA_LEGACY_STATUS, legacyStatus);
      send(fillIn);
    }

    private void send(Intent fillIn) {
      if (receiver != null && receiver.getTarget() instanceof PendingIntentController.Record) {
        ActivityTaskService.sIntentSenders.send((PendingIntentController.Record) receiver.getTarget(), 0, fillIn, null);
      }
    }
  }
}
