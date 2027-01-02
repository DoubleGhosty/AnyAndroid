package aa.host.services;

import aa.host.Reflect;
import android.content.Intent;
import android.content.pm.IPackageDeleteObserver;
import android.content.pm.IPackageDeleteObserver2;
import android.content.pm.PackageParser;
import android.content.pm.VersionedPackage;
import android.net.Uri;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IRemoteCallback;
import android.os.RemoteException;
import java.io.File;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Objects;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * DeletePackageHelper (android-17.0.0_r1): the applications installed at run time, uninstalled, and the versions that an update
 * replaces ({@link Replaced}). A caller other than the one that
 * installed the package, the system or its uninstaller gets the intent that asks the user instead.
 *
 * <p>In this order: the package is stopped (its activities, its processes, its services), leaves the index, its data go with
 * what the services keep of it ({@link PackageChanges}), then come the broadcasts, and last its APKs. A file that a process still
 * has open stays; it goes at the next start.
 *
 * <p>Not done: the packages of the image (uninstalling their updates, as they have none here) and the application AnyAndroid was
 * launched with, whose folder is this system's; the data a package left (DELETE_KEEP_DATA), which another installation of it alone
 * takes back; archiving (DELETE_ARCHIVE); App Lock. The application ends even with
 * DELETE_DONT_KILL_APP: its files could not go otherwise.
 */
final class PackageDeleter {
  /** PackageManager.DELETE_* and VERSION_CODE_HIGHEST. */
  private static final int DELETE_KEEP_DATA = 0x1, DELETE_ARCHIVE = 0x10;
  private static final int DELETE_SUCCEEDED = 1, DELETE_FAILED_INTERNAL_ERROR = -1, DELETE_FAILED_OWNER_BLOCKED = -4;
  private static final long VERSION_CODE_HIGHEST = -1;
  /** Intent.FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT, FLAG_RECEIVER_INCLUDE_BACKGROUND. */
  private static final int FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT = 0x04000000, FLAG_RECEIVER_INCLUDE_BACKGROUND = 0x01000000;
  private static final int ROOT_UID = 0, SYSTEM_UID = 1000, SHELL_UID = 2000;

  /** What was not all deleted: the folder of a package's APKs, its name, and whether its data had to go too. */
  private static final File LEFTOVERS = new File("/data/app/leftovers.list");

  private final PackageService packages;
  /** PackageManagerService.mHandler. */
  private final ExecutorService handler = Executors.newSingleThreadExecutor(r -> {
    Thread t = new Thread(r, "PackageManager");
    t.setDaemon(true);
    return t;
  });

  PackageDeleter(PackageService packages) {
    this.packages = packages;
  }

  // --- Who may, and what is answered (deletePackageVersionedInternal) -----------------------------------

  static void enforceDelete(PackageService packages, int uid) {
    if (!mayDelete(packages, uid)) {
      throw new SecurityException("Neither user " + uid + " nor current process has android.permission.DELETE_PACKAGES.");
    }
  }

  static boolean mayDelete(PackageService packages, int uid) {
    return uid == ROOT_UID || uid == SYSTEM_UID || packages.checkUidPermission("android.permission.DELETE_PACKAGES", uid) == 0;
  }

  void delete(VersionedPackage target, IPackageDeleteObserver2 observer, int userId, int flags, int callingUid, boolean silently) {
    enforceDelete(packages, callingUid);
    Objects.requireNonNull(observer);
    String name = target.getPackageName();
    long version = target.getLongVersionCode();
    if (version < VERSION_CODE_HIGHEST) {
      throw new IllegalArgumentException("versionCode must be >= -1 is out of range of [-1, " + Long.MAX_VALUE + "] (too low)");
    }
    if (!silently && !packages.isOrphaned(name) && !maySilently(callingUid, name)) {
      handler.execute(() -> askUser(observer, confirmation(name, observer.asBinder(), flags)));
      return;
    }
    // No active device admin and no restriction of the user here (DevicePolicyService, UserService).
    handler.execute(() -> PrintManagerService.asSystem(() -> {
      int code;
      if (packages.getBlockUninstallForUser(name, 0)) code = DELETE_FAILED_OWNER_BLOCKED;
      else code = delete(name, version, userId, flags);
      try {
        observer.onPackageDeleted(name, code, null);
      } catch (RemoteException | RuntimeException e) {
        System.err.println("I/PackageManager: Observer no longer exists.");
      }
    }));
  }

  /** A package that another user has too; there is no other user. */
  void deleteExisting(VersionedPackage target, IPackageDeleteObserver2 observer, int userId, int callingUid) {
    enforceDelete(packages, callingUid);
    try {
      observer.onPackageDeleted(target.getPackageName(), DELETE_FAILED_INTERNAL_ERROR, null);
    } catch (RemoteException e) {
      // Its process is gone.
    }
  }

  /** PackageManager.LegacyPackageDeleteObserver. */
  static final class Legacy extends IPackageDeleteObserver2.Stub {
    private final IPackageDeleteObserver legacy;

    Legacy(IPackageDeleteObserver legacy) {
      this.legacy = legacy;
    }

    @Override
    public void onUserActionRequired(Intent intent) {}

    @Override
    public void onPackageDeleted(String packageName, int returnCode, String msg) throws RemoteException {
      if (legacy != null) legacy.packageDeleted(packageName, returnCode);
    }
  }

  private static void askUser(IPackageDeleteObserver2 observer, Intent confirmation) {
    try {
      observer.onUserActionRequired(confirmation);
    } catch (RemoteException | RuntimeException e) {
      // Its process is gone.
    }
  }

  /** What an activity of the uninstaller is started with; its answer goes to the observer. */
  static Intent confirmation(String packageName, IBinder observer, int flags) {
    Intent intent = new Intent("android.intent.action.UNINSTALL_PACKAGE");
    intent.setData(Uri.parse("package:" + packageName));
    Object callback = Reflect.newInstance(Reflect.type("android.content.pm.PackageManager$UninstallCompleteCallback"), observer);
    Reflect.call(intent, "putExtra", "android.content.pm.extra.CALLBACK", callback);
    if ((flags & DELETE_ARCHIVE) != 0) intent.putExtra("android.content.pm.extra.DELETE_FLAGS", flags);
    return intent;
  }

  /** isCallerAllowedToSilentlyUninstall. */
  private boolean maySilently(int uid, String packageName) {
    if (uid == ROOT_UID || uid == SHELL_UID || uid == SYSTEM_UID) return true;
    String installer = packages.installerOf(packageName);
    if (installer != null && packages.getPackageUid(installer, 0, 0) == uid) return true;
    if (packages.isRequiredVerifier(uid)) return true;
    return PrintManagerService.asSystem(() -> uid == packages.uninstallerUid() || uid == packages.storageManagerUid())
        || packages.checkUidPermission("android.permission.MANAGE_PROFILE_AND_DEVICE_OWNERS", uid) == 0;
  }

  // --- The deletion (deletePackageX) --------------------------------------------------------------------

  private int delete(String name, long version, int userId, int flags) {
    synchronized (packages.installLock) {
      if (userId != 0 || !packages.isInstalled(name)) {
        System.err.println("W/PackageManager: Not removing non-existent package " + name);
        return DELETE_FAILED_INTERNAL_ERROR;
      }
      if ((flags & DELETE_ARCHIVE) != 0) {
        System.err.println("W/PackageManager: [AnyAndroid] archivage non pris en charge : " + name);
        return DELETE_FAILED_INTERNAL_ERROR;
      }
      PackageParser.Package p = packages.systemPackage(name);  // null: its APK is unreadable, it may still go
      long installed = p == null ? VERSION_CODE_HIGHEST : (Long) Reflect.call(p, "getLongVersionCode");
      if (version != VERSION_CODE_HIGHEST && installed != version) {
        System.err.println("W/PackageManager: Not removing package " + name + " with versionCode " + installed + " != " + version);
        return DELETE_FAILED_INTERNAL_ERROR;
      }
      boolean keepData = (flags & DELETE_KEEP_DATA) != 0;
      System.err.println("I/PackageManager: [AnyAndroid] désinstallation de " + name + (keepData ? ", données gardées" : ""));
      String installer = packages.installerOf(name);
      List<IRemoteCallback> watching = packages.monitorCallbacks.seeing(name);
      int uid = packages.systemPackageUid(name);
      Set<String> processes = processNames(name, p);
      File code = packages.codeDir(name);
      stop(name, uid, processes, "deletePackageX");
      PackageChanges.Removal removal;
      try {
        leftover(code, name, !keepData);
        removal = packages.remove(name, keepData);
      } catch (java.io.IOException | RuntimeException e) {
        System.err.println("W/PackageManager: [AnyAndroid] " + name + " non désinstallé : " + e);
        settled(code);
        return DELETE_FAILED_INTERNAL_ERROR;
      }
      stop(name, uid, processes, "pkg removed");  // what was started in between
      if (!keepData) packages.forgetInstaller(name);
      packages.changes.removed(packages, removal);
      boolean clean = keepData || removeData(name);
      broadcast(removal, installer, watching);
      clean &= removeCode(code);
      if (clean) settled(code);
      else stillOpen(name);
      return DELETE_SUCCEEDED;
    }
  }

  private static void stillOpen(String name) {
    System.err.println("W/PackageManager: [AnyAndroid] fichiers de " + name + " encore ouverts : au prochain démarrage");
  }

  // --- A version that another replaces (InstallPackageHelper) ---------------------------------------------

  /** The installed version of a package, before another takes its place; used under installLock. */
  final class Replaced {
    private final String name;
    private final int uid;
    private final String installer;
    private final List<IRemoteCallback> watching;
    private final Set<String> processes;
    private final File code;
    /** INSTALL_DONT_KILL_APP: only parts are added to it, it goes on with its files. */
    private final boolean goesOn;

    Replaced(String name, boolean goesOn) {
      this.name = name;
      this.goesOn = goesOn;
      uid = packages.systemPackageUid(name);
      installer = packages.installerOf(name);
      watching = packages.monitorCallbacks.seeing(name);
      processes = processNames(name, packages.systemPackage(name));
      code = packages.codeDir(name);
    }

    /** PackageFreezer.killApplication, before the new version is there; then the broadcast's, for what was started in between. */
    void stop(String reason) {
      if (!goesOn) PackageDeleter.this.stop(name, uid, processes, reason);
    }

    /** Written before the new version is in the index: whatever happens then, the folder that is not in use goes at the next start. */
    void leaves() {
      leftover(code, name, false);
    }

    /** The new version could not be installed. */
    void stays() {
      settled(code);
    }

    /** sendPackageRemovedBroadcasts for an update: its data stay, and its uid. */
    void broadcast() {
      Bundle extras = removedExtras(uid, false, goesOn);
      extras.putBoolean("android.intent.extra.REPLACING", true);
      broadcastRemoved(name, extras, installer, watching);
    }

    /** cleanUpResources: its APKs go; where they are still read, at the next start. */
    void removeFiles() {
      if (goesOn) return;
      if (removeCode(code)) settled(code);
      else stillOpen(name);
    }
  }

  private static Set<String> processNames(String name, PackageParser.Package p) {
    Set<String> out = new HashSet<>();
    out.add(name);
    if (p == null) return out;
    out.add(p.applicationInfo.processName);
    for (PackageParser.Activity a : p.activities) out.add(a.info.processName);
    for (PackageParser.Activity r : p.receivers) out.add(r.info.processName);
    for (PackageParser.Service s : p.services) out.add(s.info.processName);
    for (PackageParser.Provider pr : p.providers) out.add(pr.info.processName);
    return out;
  }

  private void stop(String name, int uid, Set<String> processes, String reason) {
    ActivityService am = PackageInstallerService.activity;
    if (am != null) am.forceStop(name, uid, processes, packages.hasOtherPackages(uid, name), reason);
  }

  private static Bundle removedExtras(int uid, boolean dataRemoved, boolean goesOn) {
    Bundle extras = new Bundle();
    extras.putInt("android.intent.extra.UID", uid);
    extras.putBoolean("android.intent.extra.DATA_REMOVED", dataRemoved);
    extras.putBoolean("android.intent.extra.SYSTEM_UPDATE_UNINSTALL", false);
    extras.putBoolean("android.intent.extra.DONT_KILL_APP", goesOn);
    extras.putBoolean("android.intent.extra.USER_INITIATED", true);
    extras.putBoolean("android.intent.extra.REMOVED_FOR_ALL_USERS", true);
    return extras;
  }

  /** PACKAGE_REMOVED, to the installer even if it does not run, and what the activity manager tells the processes as it is sent. */
  private void broadcastRemoved(String name, Bundle extras, String installer, List<IRemoteCallback> watching) {
    ActivityService am = PackageInstallerService.activity;
    if (am != null) {
      am.dispatchPackageBroadcast(extras.getBoolean("android.intent.extra.DONT_KILL_APP", false)
          ? ActivityService.PACKAGE_REMOVED_DONT_KILL : ActivityService.PACKAGE_REMOVED, name);
    }
    if (installer != null) send("android.intent.action.PACKAGE_REMOVED", name, extras, 0, installer);
    send("android.intent.action.PACKAGE_REMOVED", name, extras, 0, null);
    packages.monitorCallbacks.tell(watching, "android.intent.action.PACKAGE_REMOVED", name, extras);
    send("android.intent.action.PACKAGE_REMOVED_INTERNAL", name, extras, 0, "android");
  }

  /** BroadcastHelper.sendPackageRemovedBroadcasts. */
  private void broadcast(PackageChanges.Removal removal, String installer, List<IRemoteCallback> watching) {
    Bundle extras = removedExtras(removal.uid, removal.dataRemoved, false);
    String name = removal.packageName;
    broadcastRemoved(name, extras, installer, watching);
    if (removal.dataRemoved) {
      send("android.intent.action.PACKAGE_FULLY_REMOVED", name, extras, FLAG_RECEIVER_INCLUDE_BACKGROUND, null);
    }
    if (removal.uidGone) {
      send("android.intent.action.UID_REMOVED", null, extras, FLAG_RECEIVER_INCLUDE_BACKGROUND, null);
      packages.monitorCallbacks.tell(watching, "android.intent.action.UID_REMOVED", null, extras);
    }
  }

  /** BroadcastHelper.sendPackageBroadcast. */
  static void send(String action, String packageName, Bundle extras, int flags, String to) {
    ActivityService am = PackageInstallerService.activity;
    if (am == null) return;
    Intent intent = new Intent(action);
    if (packageName != null) intent.setData(Uri.parse("package:" + packageName));
    if (extras != null) intent.putExtras(extras);
    if (to != null) intent.setPackage(to);
    intent.putExtra("android.intent.extra.user_handle", 0);
    intent.addFlags(FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT | flags);
    am.sendSystemBroadcast(intent);
  }

  // --- The files ----------------------------------------------------------------------------------------

  /** installd's destroyAppData; false when a file is still open. */
  private static native boolean nativeRemovePackageData(String packageName);

  /** What its process had open is closed as it ends; another program of the PC may still read a file. */
  private static boolean removeData(String name) {
    for (int i = 0; i < 20; i++) {
      if (nativeRemovePackageData(name)) return true;
      try {
        Thread.sleep(100);
      } catch (InterruptedException e) {
        break;
      }
    }
    return nativeRemovePackageData(name);
  }

  static boolean removeCode(File dir) {
    File[] files = dir.listFiles();
    if (files != null) {
      for (File f : files) {
        f.setWritable(true);  // as PackageService.commit leaves them
        f.delete();
      }
    }
    return dir.delete() || !dir.exists();
  }

  /** Writes that this folder is to go, with the package's data if they are. */
  static void leftover(File code, String name, boolean data) {
    writeLeftovers(code, code + "\t" + name + "\t" + data);
  }

  /** Nothing more to do for this folder. */
  static void settled(File code) {
    writeLeftovers(code, null);
  }

  private static void writeLeftovers(File code, String added) {
    List<String> lines = new ArrayList<>();
    for (String line : readLeftovers()) if (!line.startsWith(code + "\t")) lines.add(line);
    if (added != null) lines.add(added);
    if (lines.isEmpty()) {
      LEFTOVERS.delete();
      return;
    }
    try (java.io.FileWriter w = new java.io.FileWriter(LEFTOVERS)) {
      for (String line : lines) w.write(line + "\n");
    } catch (java.io.IOException e) {
      System.err.println("W/PackageManager: [AnyAndroid] " + LEFTOVERS + " non écrit : " + e);
    }
  }

  private static List<String> readLeftovers() {
    List<String> out = new ArrayList<>();
    if (!LEFTOVERS.isFile()) return out;
    try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(LEFTOVERS))) {
      for (String line; (line = r.readLine()) != null; ) if (line.split("\t").length == 3) out.add(line);
    } catch (java.io.IOException e) {
      System.err.println("W/PackageManager: [AnyAndroid] " + LEFTOVERS + " : " + e);
    }
    return out;
  }

  /** As the system starts: the files that an uninstallation left. */
  void finishLeftovers() {
    synchronized (packages.installLock) {
      for (String line : readLeftovers()) finishLeftover(line);
    }
  }

  private void finishLeftover(String line) {
    String[] fields = line.split("\t");
    File code = new File(fields[0]);
    String name = fields[1];
    // The version in use: the line is from an uninstallation cut before the package left the index.
    if (code.equals(packages.codeDir(name))) {
      settled(code);
      return;
    }
    boolean data = fields[2].equals("true") && !packages.isInstalled(name);
    if ((!data || nativeRemovePackageData(name)) & removeCode(code)) settled(code);
  }

  /** Before a package is installed, under installLock: it does not get what its predecessor of that name should have taken away. */
  void beforeInstall(String name) {
    if (packages.isInstalled(name)) return;
    for (String line : readLeftovers()) {
      String[] fields = line.split("\t");
      if (!fields[1].equals(name) || !fields[2].equals("true")) continue;
      if (!removeData(name)) {
        System.err.println("W/PackageManager: [AnyAndroid] anciennes données de " + name + " encore ouvertes, gardées");
      }
      File code = new File(fields[0]);  // from now on the data are the new one's
      if (removeCode(code)) settled(code);
      else leftover(code, name, false);
    }
  }
}
