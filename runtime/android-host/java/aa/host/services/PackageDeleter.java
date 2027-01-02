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
 * DeletePackageHelper (android-17.0.0_r1): the applications installed at run time, uninstalled. A caller other than the one that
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

  /** Of the packages whose files were not all deleted: the name, and whether its data had to go too. */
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
      stop(name, uid, processes);
      PackageChanges.Removal removal;
      try {
        leftovers(name, !keepData, true);
        removal = packages.remove(name, keepData);
      } catch (java.io.IOException | RuntimeException e) {
        System.err.println("W/PackageManager: [AnyAndroid] " + name + " non désinstallé : " + e);
        leftovers(name, false, false);
        return DELETE_FAILED_INTERNAL_ERROR;
      }
      stop(name, uid, processes);  // what was started in between
      if (!keepData) packages.forgetInstaller(name);
      packages.changes.removed(packages, removal);
      boolean clean = keepData || removeData(name);
      broadcast(removal, installer, watching);
      clean &= removeCode(name);
      if (clean) leftovers(name, false, false);
      else System.err.println("W/PackageManager: [AnyAndroid] fichiers de " + name + " encore ouverts : au prochain démarrage");
      return DELETE_SUCCEEDED;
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

  private void stop(String name, int uid, Set<String> processes) {
    ActivityService am = PackageInstallerService.activity;
    if (am != null) am.forceStop(name, uid, processes, packages.hasOtherPackages(uid, name));
  }

  /** BroadcastHelper.sendPackageRemovedBroadcasts. */
  private void broadcast(PackageChanges.Removal removal, String installer, List<IRemoteCallback> watching) {
    Bundle extras = new Bundle();
    extras.putInt("android.intent.extra.UID", removal.uid);
    extras.putBoolean("android.intent.extra.DATA_REMOVED", removal.dataRemoved);
    extras.putBoolean("android.intent.extra.SYSTEM_UPDATE_UNINSTALL", false);
    extras.putBoolean("android.intent.extra.DONT_KILL_APP", false);
    extras.putBoolean("android.intent.extra.USER_INITIATED", true);
    extras.putBoolean("android.intent.extra.REMOVED_FOR_ALL_USERS", true);
    String name = removal.packageName;
    if (installer != null) send("android.intent.action.PACKAGE_REMOVED", name, extras, 0, installer);
    send("android.intent.action.PACKAGE_REMOVED", name, extras, 0, null);
    packages.monitorCallbacks.tell(watching, "android.intent.action.PACKAGE_REMOVED", name, extras);
    send("android.intent.action.PACKAGE_REMOVED_INTERNAL", name, extras, 0, "android");
    if (removal.dataRemoved) {
      send("android.intent.action.PACKAGE_FULLY_REMOVED", name, extras, FLAG_RECEIVER_INCLUDE_BACKGROUND, null);
    }
    if (removal.uidGone) {
      send("android.intent.action.UID_REMOVED", null, extras, FLAG_RECEIVER_INCLUDE_BACKGROUND, null);
      packages.monitorCallbacks.tell(watching, "android.intent.action.UID_REMOVED", null, extras);
    }
  }

  private static void send(String action, String packageName, Bundle extras, int flags, String to) {
    ActivityService am = PackageInstallerService.activity;
    if (am == null) return;
    Intent intent = new Intent(action);
    if (packageName != null) intent.setData(Uri.parse("package:" + packageName));
    intent.putExtras(extras);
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

  private static boolean removeCode(String name) {
    File dir = new File("/data/app/" + name + "-1");
    File[] files = dir.listFiles();
    if (files != null) {
      for (File f : files) {
        f.setWritable(true);  // as PackageService.install leaves them
        f.delete();
      }
    }
    return dir.delete() || !dir.exists();
  }

  /** Writes that the package's files are to go, or that there is nothing more to do. */
  private static void leftovers(String name, boolean data, boolean pending) {
    List<String> lines = new ArrayList<>();
    for (String line : readLeftovers()) if (!line.startsWith(name + "\t")) lines.add(line);
    if (pending) lines.add(name + "\t" + data);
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
      for (String line; (line = r.readLine()) != null; ) if (line.indexOf('\t') > 0) out.add(line);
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
    String name = line.substring(0, line.indexOf('\t'));
    boolean data = line.endsWith("\ttrue");
    // Installed: the line is from before, or from an uninstallation cut before the package left.
    if (packages.isInstalled(name) || ((!data || nativeRemovePackageData(name)) && removeCode(name))) leftovers(name, false, false);
  }

  /** Before a package is installed, under installLock: it does not get what its predecessor of that name should have taken away. */
  void beforeInstall(String name) {
    for (String line : readLeftovers()) {
      if (!line.startsWith(name + "\t") || packages.isInstalled(name)) continue;
      if (line.endsWith("\ttrue") && !removeData(name)) {
        System.err.println("W/PackageManager: [AnyAndroid] anciennes données de " + name + " encore ouvertes, gardées");
      }
      leftovers(name, false, false);  // from now on its files are the new one's
    }
  }
}
