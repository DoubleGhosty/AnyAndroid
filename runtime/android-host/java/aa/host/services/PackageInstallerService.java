package aa.host.services;

import android.content.Intent;
import android.content.IntentSender;
import android.content.pm.IPackageDeleteObserver2;
import android.content.pm.IPackageInstaller;
import android.content.pm.IPackageInstallerCallback;
import android.content.pm.IPackageInstallerSession;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageParser;
import android.content.pm.ParceledListSlice;
import android.content.pm.VersionedPackage;
import android.os.Binder;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/**
 * PackageManager.getPackageInstaller's service (PackageInstallerService and
 * PackageInstallerSession of Android 17), for sessions installing one application, from its base
 * APK and its splits (what a store sends: a feature, a language, a density, an ABI):
 *
 *  - createSession gives a session staged in /data/app/vmdl&lt;id&gt;.tmp, owned by the caller's uid
 *    ("Caller has no access to session" for another uid, as assertCallerIsOwnerOrRoot);
 *  - openWrite gives a descriptor of the staged file, written directly by the application: the
 *    device sets fw.revocable_fd (the property that makes PackageInstaller.Session write into the
 *    returned descriptor instead of through a FileBridge socket, which the processes of this
 *    device do not pass to each other);
 *  - commit checks that the APKs go together (validateApkInstallLocked: one package, one version,
 *    no split twice, the splits an application cannot do without), names them base.apk and
 *    split_&lt;name&gt;.apk, takes from the installed version those that a MODE_INHERIT_EXISTING session
 *    does not bring, and installs them (PackageService.prepare, commit). The version they replace is
 *    stopped once the new one is verified, unless they only add parts to it and the installer asked
 *    for that (INSTALL_DONT_KILL_APP). Then come the broadcasts (sendPostInstallBroadcasts:
 *    PACKAGE_ADDED, for an update PACKAGE_REMOVED before it, PACKAGE_REPLACED and
 *    MY_PACKAGE_REPLACED after it), and last the status, given to the session's IntentSender with
 *    the extras of PackageInstallerSession.sendOnPackageInstalled (EXTRA_PACKAGE_NAME,
 *    EXTRA_SESSION_ID, EXTRA_STATUS, EXTRA_STATUS_MESSAGE, EXTRA_LEGACY_STATUS). An installer without INSTALL_PACKAGES gets
 *    STATUS_PENDING_USER_ACTION and the intent of ACTION_CONFIRM_INSTALL, as on a phone; the
 *    installation then waits for setPermissionsResult (the PackageInstaller application's answer).
 *
 * PackageInstaller.SessionCallback is told of each session: created, its icon and label, active
 * while open, its progress, finished.
 *
 * Not done: multi-package and staged sessions, updates of the image's packages, incremental
 * installation, keeping the checksums an installer gives, archiving.
 *
 * uninstall goes to PackageDeleter, with the observer that tells the caller's IntentSender.
 */
public final class PackageInstallerService extends IPackageInstaller.Stub {
  // PackageInstaller's statuses and extras (values of Android 17's framework.jar).
  private static final int STATUS_PENDING_USER_ACTION = -1, STATUS_SUCCESS = 0, STATUS_FAILURE = 1,
      STATUS_FAILURE_INVALID = 4;
  private static final String EXTRA_STATUS = "android.content.pm.extra.STATUS";
  private static final String EXTRA_STATUS_MESSAGE = "android.content.pm.extra.STATUS_MESSAGE";
  private static final String EXTRA_PACKAGE_NAME = "android.content.pm.extra.PACKAGE_NAME";
  private static final String EXTRA_SESSION_ID = "android.content.pm.extra.SESSION_ID";
  private static final String EXTRA_LEGACY_STATUS = "android.content.pm.extra.LEGACY_STATUS";
  private static final String ACTION_CONFIRM_INSTALL = "android.content.pm.action.CONFIRM_INSTALL";
  // PackageManager.INSTALL_SUCCEEDED, INSTALL_FAILED_INVALID_APK, INSTALL_FAILED_ABORTED.
  private static final int INSTALL_SUCCEEDED = 1, INSTALL_FAILED_INVALID_APK = -2, INSTALL_FAILED_ABORTED = -115;
  private static final int MODE_INHERIT_EXISTING = 2;  // SessionParams
  private static final int INSTALL_DONT_KILL_APP = 0x1000;  // PackageManager
  /** DEFERRED_NO_KILL_INSTALL_OBSERVER_DELAY_MS, DEFERRED_PENDING_KILL_INSTALL_OBSERVER_DELAY_MS (PackageManagerService). */
  private static final int NO_KILL_STATUS_DELAY_MS = 500, KILL_STATUS_DELAY_MS = 1000;
  private static final String APP_METADATA = "app.metadata";
  // ParcelFileDescriptor.MODE_READ_WRITE | MODE_CREATE, MODE_READ_ONLY.
  private static final int MODE_READ_WRITE_CREATE = 0x30000000 | 0x08000000, MODE_READ_ONLY = 0x10000000;
  private static final int SYSTEM_UID = 1000, SHELL_UID = 2000;

  /** For the broadcasts and the processes to stop (set by SystemServer once the activity manager exists). */
  public static volatile ActivityService activity;

  private final PackageService packages;
  private final Map<Integer, Session> sessions = new java.util.HashMap<>();
  private final java.util.Random random = new java.util.Random();
  private final android.os.RemoteCallbackList<IPackageInstallerCallback> callbacks = new android.os.RemoteCallbackList<>();

  public PackageInstallerService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  public int createSession(PackageInstaller.SessionParams params, String installerPackageName,
      String installerAttributionTag, int userId) {
    int uid = Binder.getCallingUid();
    int id;
    synchronized (sessions) {
      do {
        id = random.nextInt(Integer.MAX_VALUE - 1) + 1;
      } while (sessions.containsKey(id));
      Session s = new Session(id, uid, installerPackageName, params, new File("/data/app/vmdl" + id + ".tmp"));
      if (!s.stage.isDirectory() && !s.stage.mkdirs()) throw new IllegalStateException("Failed to create session directory");
      sessions.put(id, s);
    }
    notifyCallbacks("onSessionCreated", id);
    return id;
  }

  public IPackageInstallerSession openSession(int sessionId) {
    Session s = owned(sessionId);
    s.open();
    return s;
  }

  public void updateSessionAppIcon(int sessionId, android.graphics.Bitmap appIcon) {
    owned(sessionId).params.appIcon = appIcon;
    notifyCallbacks("onSessionBadgingChanged", sessionId);
  }

  public void updateSessionAppLabel(int sessionId, String appLabel) {
    Session s = owned(sessionId);
    if (appLabel.equals(s.params.appLabel)) return;
    s.params.appLabel = appLabel;
    notifyCallbacks("onSessionBadgingChanged", sessionId);
  }

  /** PackageInstallerService.Callbacks: every registered callback, whatever its process. */
  private void notifyCallbacks(String event, Object... args) {
    synchronized (callbacks) {
      int n = callbacks.beginBroadcast();
      for (int i = 0; i < n; i++) {
        try {
          aa.host.Reflect.call(callbacks.getBroadcastItem(i), event, args);
        } catch (RuntimeException e) {
          System.err.println("W/PackageInstaller: [AnyAndroid] " + event + " : " + e);  // its process is gone
        }
      }
      callbacks.finishBroadcast();
    }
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

  public void registerCallback(IPackageInstallerCallback callback, int userId) {
    callbacks.register(callback, Binder.getCallingUid());
  }

  public void unregisterCallback(IPackageInstallerCallback callback) {
    callbacks.unregister(callback);
  }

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

  private static void send(IntentSender receiver, Intent fillIn) {
    if (receiver != null && receiver.getTarget() instanceof PendingIntentController.Record) {
      ActivityTaskService.sIntentSenders.send((PendingIntentController.Record) receiver.getTarget(), 0, fillIn, null);
    }
  }

  // --- uninstall -------------------------------------------------------------------------------------

  /** PackageDeleteObserverAdapter: what becomes of the uninstallation, told to the caller's IntentSender. */
  private static final class DeleteObserver extends IPackageDeleteObserver2.Stub {
    private final IntentSender target;
    private final String packageName;

    DeleteObserver(IntentSender target, String packageName) {
      this.target = target;
      this.packageName = packageName;
    }

    @Override
    public void onUserActionRequired(Intent intent) {
      Intent fillIn = new Intent();
      fillIn.putExtra(EXTRA_PACKAGE_NAME, packageName);
      fillIn.putExtra(EXTRA_STATUS, STATUS_PENDING_USER_ACTION);
      aa.host.Reflect.call(fillIn, "putExtra", "android.intent.extra.INTENT", intent);
      send(target, fillIn);
    }

    @Override
    public void onPackageDeleted(String basePackageName, int returnCode, String msg) {
      Class<?> manager = aa.host.Reflect.type("android.content.pm.PackageManager");
      Intent fillIn = new Intent();
      fillIn.putExtra(EXTRA_PACKAGE_NAME, packageName);
      fillIn.putExtra(EXTRA_STATUS, (int) (Integer) aa.host.Reflect.callStatic(manager, "deleteStatusToPublicStatus", returnCode));
      fillIn.putExtra(EXTRA_STATUS_MESSAGE, (String) aa.host.Reflect.callStatic(manager, "deleteStatusToString", returnCode, msg));
      fillIn.putExtra(EXTRA_LEGACY_STATUS, returnCode);
      send(target, fillIn);
    }
  }

  public void uninstall(VersionedPackage versionedPackage, String callerPackageName, int flags, IntentSender statusReceiver, int userId) {
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != SHELL_UID && packages.getPackageUid(callerPackageName, 0, 0) != uid && uid != SYSTEM_UID) {
      throw new SecurityException("Specified package \"" + callerPackageName + "\" under uid " + uid + " but it is not");
    }
    String name = versionedPackage.getPackageName();
    DeleteObserver observer = new DeleteObserver(statusReceiver, name);
    if (PackageDeleter.mayDelete(packages, uid)) {
      packages.deleter.delete(versionedPackage, observer, userId, flags, uid, false);
      return;
    }
    android.content.pm.ApplicationInfo caller = packages.getApplicationInfo(callerPackageName, 0, 0);
    if ((caller == null || caller.targetSdkVersion >= 28) && !granted("android.permission.REQUEST_DELETE_PACKAGES", uid)) {
      throw new SecurityException("uid " + uid + " does not have android.permission.REQUEST_DELETE_PACKAGES.");
    }
    observer.onUserActionRequired(PackageDeleter.confirmation(name, observer.asBinder(), flags));
  }

  /** Of a package that another user has too. */
  public void uninstallExistingPackage(VersionedPackage versionedPackage, String callerPackageName, IntentSender statusReceiver,
      int userId) {
    packages.deleter.deleteExisting(versionedPackage, new DeleteObserver(statusReceiver, versionedPackage.getPackageName()), userId,
        Binder.getCallingUid());
  }

  /** One session: its staged files, then its commit. */
  private final class Session extends IPackageInstallerSession.Stub {
    final int id, uid;
    final String installer;
    final PackageInstaller.SessionParams params;
    final File stage;
    final long created = System.currentTimeMillis();
    boolean sealed, committed;
    float clientProgress, progress, reported;
    private int opened;
    private final java.util.Set<String> removed = new java.util.HashSet<>(), checked = new java.util.HashSet<>();
    IntentSender receiver;

    Session(int id, int uid, String installer, PackageInstaller.SessionParams params, File stage) {
      this.id = id;
      this.uid = uid;
      this.installer = installer;
      this.params = params;
      this.stage = stage;
    }

    /** getDataLoaderParams (USE_INSTALLER_V2): the data loader the session was asked for, null without one. */
    @Override
    public android.content.pm.DataLoaderParamsParcel getDataLoaderParams() {
      int caller = Binder.getCallingUid();
      if (caller != 0 && caller != 1000
          && packages.checkUidPermission("com.android.permission.USE_INSTALLER_V2", caller) != 0) {
        throw new SecurityException("Access denied, requires: com.android.permission.USE_INSTALLER_V2");
      }
      Object loader = aa.host.Reflect.get(params, "dataLoaderParams");
      return loader == null ? null : (android.content.pm.DataLoaderParamsParcel) aa.host.Reflect.call(loader, "getData");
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
      i.active = opened > 0;
      i.mode = params.mode;
      i.installFlags = params.installFlags;
      i.installReason = params.installReason;
      i.sizeBytes = params.sizeBytes;
      i.appPackageName = params.appPackageName;
      i.appIcon = params.appIcon;
      i.appLabel = params.appLabel;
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

    void open() {
      boolean first;
      synchronized (this) {
        first = opened++ == 0;
      }
      if (first) notifyCallbacks("onSessionActiveChanged", id, true);
    }

    /** computeProgressLocked: what the installer has written is 80 % of it. */
    private void progress(float client, boolean force) {
      float now;
      synchronized (this) {
        clientProgress = client;
        progress = Math.max(0f, Math.min(client * 0.8f, 0.8f)) + (committed ? 0.1f : 0f);
        if (!force && progress - reported < 0.01) return;
        reported = now = progress;
      }
      notifyCallbacks("onSessionProgressChanged", id, now);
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
      if (params.appPackageName == null) throw new IllegalStateException("Must specify package name to remove a split");
      removed.add(splitName);
    }

    /** PackageInstaller.Session.setAppMetadata: a file beside the APKs, which getNames does not tell of. */
    public ParcelFileDescriptor openWriteAppMetadata() throws java.io.IOException {
      return openWrite(APP_METADATA, 0, -1);
    }

    public ParcelFileDescriptor getAppMetadataFd() throws java.io.IOException {
      return file(APP_METADATA).isFile() ? openRead(APP_METADATA) : null;
    }

    public void removeAppMetadata() {
      assertOpen();
      file(APP_METADATA).delete();
    }

    /** The checksums an installer knows for one of its files: that file must be there at the commit. */
    public void setChecksums(String name, android.content.pm.Checksum[] checksums, byte[] signature) {
      if (checksums.length == 0) return;
      assertOpen();
      if (!checked.add(name)) throw new IllegalStateException("Duplicate checksums.");
    }

    public String[] getNames() {
      String[] names = stage.list();
      if (names == null) return new String[0];
      List<String> out = new ArrayList<>(java.util.Arrays.asList(names));
      out.remove(APP_METADATA);
      return out.toArray(new String[0]);
    }

    public void setClientProgress(float p) {
      progress(p, p == 0);
    }

    public void addClientProgress(float p) {
      progress(clientProgress + p, false);
    }

    public void seal() {
      sealed = true;
    }

    public void close() {
      boolean last;
      synchronized (this) {
        last = opened > 0 && --opened == 0;
      }
      if (last) notifyCallbacks("onSessionActiveChanged", id, false);
    }

    public void abandon() {
      synchronized (sessions) {
        if (sessions.remove(id) == null) return;
      }
      delete(stage);
      notifyCallbacks("onSessionFinished", id, false);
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
      progress(1f, true);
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

    private java.io.IOException invalid(String why) {
      return new java.io.IOException("INSTALL_FAILED_INVALID_APK: " + why);
    }

    /**
     * PackageInstallerSession.validateApkInstallLocked: leaves in the stage directory only the APKs
     * of the new version, under their names, and the metadata file. An installer names its files as
     * it likes: what an APK is stands in its manifest. Returns the package.
     */
    private String validate() throws java.io.IOException {
      java.util.Map<String, File> parts = new java.util.HashMap<>();  // by split name; "" is the base
      boolean splitRequired = false;
      String name = null;
      long version = 0;
      File[] files = stage.listFiles();
      for (File f : files != null ? files : new File[0]) {
        if (f.getName().equals(APP_METADATA)) continue;
        checked.remove(f.getName());
        // Beside the APKs an installer writes files for ART (base.dm) and fs-verity (base.apk.idsig),
        // of no use here. A name without extension is an APK's too.
        if (f.getName().endsWith(".dm") || f.getName().endsWith(".idsig") || f.getName().endsWith(".fsv_sig")
            || f.getName().endsWith(".prof")) {
          f.delete();
          continue;
        }
        Object lite;
        try {
          lite = aa.host.Reflect.callStatic(PackageParser.class, "parseApkLite", f, 0);
        } catch (RuntimeException e) {
          throw invalid("Failed to parse " + f + ": " + (e.getCause() != null ? e.getCause() : e));
        }
        String apkPackage = (String) aa.host.Reflect.get(lite, "packageName");
        long apkVersion = ((long) (Integer) aa.host.Reflect.get(lite, "versionCodeMajor") << 32)
            | ((Integer) aa.host.Reflect.get(lite, "versionCode") & 0xffffffffL);
        String split = (String) aa.host.Reflect.get(lite, "splitName");
        if (name == null) {
          name = apkPackage;
          version = apkVersion;
        }
        if (!name.equals(apkPackage)) throw invalid(f + " package " + apkPackage + " inconsistent with " + name);
        if (params.appPackageName != null && !params.appPackageName.equals(apkPackage)) {
          throw invalid(f + " specified package " + params.appPackageName + " inconsistent with " + apkPackage);
        }
        if (version != apkVersion) throw invalid(f + " version code " + apkVersion + " inconsistent with " + version);
        if (parts.put(split == null ? "" : split, f) != null) throw invalid("Split " + split + " was defined multiple times");
        if (split == null) splitRequired = (Boolean) aa.host.Reflect.get(lite, "isSplitRequired");
      }
      if (!checked.isEmpty()) {
        throw new java.io.IOException("INSTALL_FAILED_SESSION_INVALID: Invalid checksum name(s): " + String.join(",", checked));
      }
      if (parts.isEmpty() && removed.isEmpty()) throw invalid("Session: " + id + ". No packages staged in " + stage);
      boolean inherit = params.mode == MODE_INHERIT_EXISTING;
      if (!inherit && !parts.containsKey("")) throw invalid("Full install must include a base package");
      if (!inherit && splitRequired && parts.size() <= 1) {
        throw new java.io.IOException("INSTALL_FAILED_MISSING_SPLIT: Missing split for " + name);
      }
      // Two passes: a file may already have the name another one is to take.
      java.util.Map<File, File> renamed = new java.util.HashMap<>();
      int n = 0;
      for (Map.Entry<String, File> part : parts.entrySet()) {
        File aside = new File(stage, "part" + n++ + ".tmp");
        rename(part.getValue(), aside);
        renamed.put(aside, new File(stage, fileName(part.getKey())));
      }
      for (Map.Entry<File, File> r : renamed.entrySet()) rename(r.getKey(), r.getValue());
      onlyAdds = inherit;
      if (!inherit) return name;
      if (name == null) name = params.appPackageName;
      List<File> existing = packages.installedApks(name);
      if (existing == null) throw invalid("Missing existing base package");
      for (File f : existing) {
        File target = new File(stage, f.getName());
        boolean gone = target.exists();
        for (String split : removed) gone |= f.getName().equals(fileName(split));
        if (gone) onlyAdds = false;  // "Some splits are being replaced or removed. Make sure the app is restarted."
        else copy(f, target);
      }
      return name;
    }

    /** ApkLiteParseUtils.splitNameToFileName. */
    private String fileName(String split) throws java.io.IOException {
      String file = split.isEmpty() ? "base.apk" : "split_" + split + ".apk";
      if (file.indexOf('/') >= 0 || file.indexOf('\0') >= 0) throw invalid("Invalid filename: " + file);
      return file;
    }

    private void rename(File from, File to) throws java.io.IOException {
      if (!from.renameTo(to)) throw new java.io.IOException("INSTALL_FAILED_INTERNAL_ERROR: " + from + " -> " + to);
    }

    private void copy(File from, File to) throws java.io.IOException {
      byte[] buf = new byte[1 << 18];
      try (java.io.InputStream in = new java.io.FileInputStream(from);
           java.io.OutputStream out = new java.io.FileOutputStream(to)) {
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
      }
    }

    /** Whether the session leaves each part of the installed version as it is (validate). */
    private boolean onlyAdds;

    /** installPackagesLI, then handlePackagePostInstall, for the session's APKs. */
    void install() {
      PackageParser.Package installed;
      PackageDeleter.Replaced old = null;
      boolean goesOn = false;
      try {
        String name = validate();
        goesOn = onlyAdds && (params.installFlags & INSTALL_DONT_KILL_APP) != 0;
        synchronized (packages.installLock) {
          packages.deleter.beforeInstall(name);
          String[] names = stage.list();
          if (names != null) java.util.Arrays.sort(names);
          System.err.println("I/PackageManager: [AnyAndroid] installation de " + String.join(", ", names != null ? names : new String[0]));
          PackageService.Staged staged = packages.prepare(stage);
          if (packages.isInstalled(name)) old = packages.deleter.new Replaced(name, goesOn);
          if (old != null) {
            old.stop("installPackageLI");
            old.leaves();
          }
          try {
            installed = packages.commit(staged, stage, installer);
          } catch (java.io.IOException | RuntimeException e) {
            if (old != null) old.stays();
            throw e;
          }
          if (installed != null) {
            if (old != null) {
              old.stop("pkg removed");
              packages.changes.updated(name);
            }
            packages.changes.installed(packages);
            announce(installed, old);
          }
          if (old != null) old.removeFiles();
        }
      } catch (java.io.IOException | RuntimeException e) {
        String message = String.valueOf(e.getMessage());
        System.err.println("W/PackageManager: [AnyAndroid] installation refusée : " + message);
        int legacy = legacyStatus(message);
        int status = (Integer) aa.host.Reflect.callStatic(aa.host.Reflect.type("android.content.pm.PackageManager"),
            "installStatusToPublicStatus", legacy);
        finish(status, legacy, message, null);
        return;
      }
      if (installed == null) {
        finish(STATUS_FAILURE_INVALID, INSTALL_FAILED_INVALID_APK, "INSTALL_FAILED_INVALID_APK: unreadable", null);
        return;
      }
      System.err.println("I/PackageManager: [AnyAndroid] installé : " + installed.packageName + " (uid "
          + installed.applicationInfo.uid + ")");
      if (old != null) android.os.SystemClock.sleep(goesOn ? NO_KILL_STATUS_DELAY_MS : KILL_STATUS_DELAY_MS);
      finish(STATUS_SUCCESS, INSTALL_SUCCEEDED, "INSTALL_SUCCEEDED", installed.packageName);
    }

    /** sendPostInstallBroadcasts; `old`: the version it replaces, null for a first installation. */
    private void announce(PackageParser.Package installed, PackageDeleter.Replaced old) {
      ActivityService am = activity;
      if (am == null) return;
      String name = installed.packageName;
      int uid = installed.applicationInfo.uid;
      am.shareData(uid, name);
      if (old != null) old.broadcast();
      android.os.Bundle extras = new android.os.Bundle();
      extras.putInt("android.intent.extra.UID", uid);
      if (old != null) extras.putBoolean("android.intent.extra.REPLACING", true);
      extras.putInt("android.content.pm.extra.DATA_LOADER_TYPE", 0);  // DataLoaderType.NONE
      broadcast("android.intent.action.PACKAGE_ADDED", name, extras, old != null);
      if (old == null) return;
      am.packageReplaced(name);
      broadcast("android.intent.action.PACKAGE_REPLACED", name, extras, true);
      PackageDeleter.send("android.intent.action.MY_PACKAGE_REPLACED", null, null, 0, name);
    }

    /** To the running applications and the package monitors; of an update, to the installer too, even if it does not run. */
    private void broadcast(String action, String name, android.os.Bundle extras, boolean toInstaller) {
      PackageDeleter.send(action, name, extras, 0, null);
      packages.monitorCallbacks.tell(packages.monitorCallbacks.seeing(name), action, name, extras);
      if (toInstaller && installer != null) PackageDeleter.send(action, name, extras, 0, installer);
    }

    /** The PackageManager constant that begins the message. */
    private int legacyStatus(String message) {
      int colon = message.indexOf(':');
      try {
        return (Integer) aa.host.Reflect.getStatic(aa.host.Reflect.type("android.content.pm.PackageManager"),
            message.substring(0, Math.max(colon, 0)));
      } catch (RuntimeException e) {
        return INSTALL_FAILED_INVALID_APK;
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
      notifyCallbacks("onSessionFinished", id, status == STATUS_SUCCESS);
    }

    private void send(Intent fillIn) {
      PackageInstallerService.send(receiver, fillIn);
    }
  }
}
