package aa.host.services;

import aa.host.Reflect;
import aa.host.SystemServer;
import android.content.ComponentName;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.IPackageManager;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInfoList;
import android.content.pm.PackageParser;
import android.content.pm.ParceledListSlice;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.content.pm.pkg.FrameworkPackageUserState;
import android.os.UserHandle;
import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

/**
 * The "package" service (ADR-006 J3): the installed application, parsed from its APK by the
 * framework's own PackageParser on first use, and the packages of the system image
 * (InitAppsHelper's scan of the app and priv-app directories), indexed natively by package name
 * and provider authorities and parsed the same way when first needed. A system package gets
 * its own uid (from 10001, by its order in the index), distinct from the application's, so that
 * its providers check the application's permissions. Other packages are unknown (null, -1).
 */
public final class PackageService extends IPackageManager.Stub {
  private static final int PERMISSION_GRANTED = 0;
  private static final int PERMISSION_DENIED = -1;

  private final String apkPath;
  private PackageParser.Package pkg;

  public PackageService(String apkPath) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.apkPath = apkPath;
    changes.onRemoval(r -> {
      if (r.dataRemoved && preferred.forget(r.packageName)) tellPreferredChanged();
      if (r.uidGone) visibility.uidGone(r.uid % 100000);
    });
  }

  /** PackageManager.GET_SIGNATURES, GET_SIGNING_CERTIFICATES. */
  private static final long GET_SIGNATURES = 0x40, GET_SIGNING_CERTIFICATES = 0x8000000;
  /** The packages whose certificates were collected. */
  private final java.util.Set<PackageParser.Package> signed =
      java.util.Collections.newSetFromMap(new java.util.IdentityHashMap<>());

  /**
   * The signing details PackageManagerService records at installation (PackageParser
   * .collectCertificates), collected when first asked for: verified for the application, as
   * installPackageLI verifies them; read without verification for the system partition's
   * packages, which the boot scan trusts. An APK without a valid signature, which
   * PackageManagerService would not install, keeps none, with a warning. Collecting holds the
   * lock: a caller on another thread waits for the certificates instead of getting a PackageInfo
   * without them (GmsCore's GoogleSignatureVerifier, asking from several threads at once while a
   * 100 MB APK is verified, refused GmsCore itself so).
   */
  private void ensureCertificates(PackageParser.Package p) {
    synchronized (signed) {
      if (signed.contains(p)) return;
      collect(p);
      signed.add(p);
    }
  }

  private void collect(PackageParser.Package p) {
    String apk = p.applicationInfo.sourceDir;
    // The system partition's packages are trusted by the boot scan; an installed APK (an update of
    // a system package too) is verified.
    int flags = p.applicationInfo.flags;
    collectCertificates(p, apk, (flags & FLAG_SYSTEM) != 0 && (flags & FLAG_UPDATED_SYSTEM_APP) == 0);
  }

  private static void collectCertificates(PackageParser.Package p, String apk, boolean skipVerify) {
    try {
      Reflect.callStatic(PackageParser.class, "collectCertificates", p, skipVerify);
      platformPublicKeys(p);
    } catch (RuntimeException e) {
      Throwable cause = e.getCause() != null ? e.getCause() : e;
      System.err.println("W/PackageManager: [AnyAndroid] signatures illisibles, paquet sans signature : " + apk + " : " + cause);
    }
  }

  /**
   * The public keys of the package's signers as system_server makes them: with the platform's
   * provider (its Conscrypt, "AndroidOpenSSL"). Here system_server shares the first process with
   * the application, whose own security provider may come first (GmsCore puts its Conscrypt
   * there): keys of its classes would reach the application's other processes (SigningDetails
   * in a Parcel, ADR-011), where those classes cannot be loaded.
   */
  private static void platformPublicKeys(PackageParser.Package p) {
    Object details = Reflect.get(p, "mSigningDetails");
    Object keys = details == null ? null : Reflect.get(details, "publicKeys");
    if (!(keys instanceof java.util.Collection)) return;
    @SuppressWarnings("unchecked")
    java.util.Collection<Object> platform = (java.util.Collection<Object>) Reflect.newInstance(Reflect.type("android.util.ArraySet"));
    try {
      for (Object k : (java.util.Collection<?>) keys) {
        java.security.PublicKey key = (java.security.PublicKey) k;
        java.security.KeyFactory factory = java.security.KeyFactory.getInstance(key.getAlgorithm(), "AndroidOpenSSL");
        platform.add(factory.generatePublic(new java.security.spec.X509EncodedKeySpec(key.getEncoded())));
      }
    } catch (java.security.GeneralSecurityException e) {
      System.err.println("W/PackageManager: [AnyAndroid] clés de signature non converties : " + e);
      return;
    }
    Reflect.set(details, "publicKeys", platform);
  }

  private synchronized PackageParser.Package pkg() {
    if (pkg == null) {
      try {
        PackageParser.Package p = new PackageParser().parsePackage(new File(apkPath), 0);
        // What PackageManagerService completes after parsing: uid, paths,
        // process name, data directories of user 0.
        ApplicationInfo ai = p.applicationInfo;
        ai.uid = SystemServer.APP_UID;
        ai.sourceDir = apkPath;
        ai.publicSourceDir = apkPath;
        // The ABI PackageManagerService derives (PackageAbiHelper): x86_64, or arm64-v8a when the
        // process serves the APK's arm64 libraries (no x86_64 ones, the AArch64 translator built).
        File arm64 = new File(new File(apkPath).getParentFile(), "lib/arm64");
        boolean translated = arm64.isDirectory();
        ai.nativeLibraryDir = translated ? arm64.getPath() : new File(new File(apkPath).getParentFile(), "lib/x86_64").getPath();
        if (translated) Reflect.set(ai, "primaryCpuAbi", "arm64-v8a");
        if (ai.processName == null) ai.processName = p.packageName;
        // ParsingPackageUtils.fixProcessName: a component without a process of its own runs in
        // the application's (PackageParser leaves it null).
        for (PackageParser.Activity a : p.activities) if (a.info.processName == null) a.info.processName = ai.processName;
        for (PackageParser.Activity r : p.receivers) if (r.info.processName == null) r.info.processName = ai.processName;
        for (PackageParser.Service sv : p.services) if (sv.info.processName == null) sv.info.processName = ai.processName;
        for (PackageParser.Provider pr : p.providers) if (pr.info.processName == null) pr.info.processName = ai.processName;
        // An application that the image also has (GmsCore, Play Store on a GMS image) is an update of
        // that system package, as installPackageLI makes it: FLAG_SYSTEM | FLAG_UPDATED_SYSTEM_APP,
        // privileged when the image's copy is a priv-app.
        for (String[] e : systemIndex()) {
          if (!e[0].equals(p.packageName)) continue;
          ai.flags |= FLAG_SYSTEM | FLAG_UPDATED_SYSTEM_APP;
          if (e[1].contains("/priv-app/")) {
            Reflect.set(ai, "privateFlags", (Integer) Reflect.get(ai, "privateFlags") | PRIVATE_FLAG_PRIVILEGED);
          }
          break;
        }
        ai.initForUser(0);
        SharedLibraries.attach(p);
        pkg = p;
      } catch (PackageParser.PackageParserException e) {
        throw new IllegalStateException("[AnyAndroid] APK illisible par PackageParser : " + apkPath, e);
      }
    }
    return pkg;
  }

  boolean ours(String packageName) {
    return packageName != null && packageName.equals(pkg().packageName);
  }

  // --- Packages of the system image ------------------------------------------------------

  /**
   * "package\tAPK path\tauthorities\tactivity actions\tservice actions\tshared user\tprovider actions" for each
   * package of the image (framework_packages.cpp).
   */
  private static native String[] nativeSystemPackages();

  /** installd's data directories of a system package (/data/user/0/&lt;package&gt;...) in the sandbox. */
  static native boolean nativeMountPackageData(String packageName);

  /** The packages whose code runs in the process (ProcessRecord.getPkgList): the application's first. */
  private final java.util.Set<String> running = new java.util.LinkedHashSet<>();

  synchronized void markRunning(String packageName) {
    running.add(packageName);
  }

  /** Whether the package's code runs in this process (the application or a system provider's). */
  synchronized boolean isRunningHere(String packageName) {
    return ours(packageName) || running.contains(packageName);
  }

  /** Binder calls made by code of that class loader carry that uid (a system package's). */
  static native void nativeRegisterCodeUid(ClassLoader loader, int uid);

  /** ApplicationInfo.FLAG_SYSTEM, FLAG_UPDATED_SYSTEM_APP, PRIVATE_FLAG_PRIVILEGED. */
  private static final int FLAG_SYSTEM = 0x1, FLAG_UPDATED_SYSTEM_APP = 0x80, PRIVATE_FLAG_PRIVILEGED = 1 << 3;
  /** PackageManager.MATCH_DEFAULT_ONLY. */
  private static final long MATCH_DEFAULT_ONLY = 0x00010000;
  /** The first uid given to a system package (FIRST_APPLICATION_UID is the application's). */
  private static final int FIRST_SYSTEM_PACKAGE_UID = 10001;

  private String[][] systemIndex;
  private final java.util.Map<String, PackageParser.Package> systemPackages = new java.util.HashMap<>();

  private synchronized String[][] systemIndex() {
    if (systemIndex == null) {
      String[] lines = nativeSystemPackages();
      List<String> installed = new ArrayList<>(readInstalled());
      for (HostApps.App app : HostApps.present(lines)) installed.add(app.line);  // the last: no uid changes with them
      systemIndex = new String[lines.length + installed.size()][];
      for (int i = 0; i < lines.length; i++) systemIndex[i] = lines[i].split("\t", -1);
      for (int i = 0; i < installed.size(); i++) systemIndex[lines.length + i] = installed.get(i).split("\t", -1);
    }
    return systemIndex;
  }

  // --- Who sees whom -------------------------------------------------------------------------------

  /** Of the index's package `i`: null for those of the image and those installed. */
  private HostApps.App hostApp(int i) {
    return HostApps.of(systemIndex()[i][1]);
  }

  private final PackageVisibility visibility = new PackageVisibility(this::isProtectedBroadcast);

  /** Held by an installation and by an uninstallation, files included: PackageManagerService.mInstallLock. Before this lock. */
  final Object installLock = new Object();
  final PackageChanges changes = new PackageChanges();
  final PackageDeleter deleter = new PackageDeleter(this);

  /**
   * AppsFilter.shouldFilterApplication: whether the caller does not see that package. Only asked of the host's applications and,
   * in an implicit queryIntentServices, of those installed at run time; the other packages are seen by all.
   */
  private boolean isHidden(PackageParser.Package target) {
    int caller = android.os.Binder.getCallingUid() % 100000;
    return !uidSees(caller, target);
  }

  private boolean uidSees(int uid, PackageParser.Package target) {
    int seen = target.applicationInfo.uid % 100000;
    if (uid < SystemServer.APP_UID || uid == seen || visibility.hasImplicitAccess(uid, seen)
        || HostApps.queryable(target.packageName)) return true;
    for (PackageParser.Package p : packagesOfUid(uid)) if (visibility.sees(p, target)) return true;
    return false;
  }

  /** PackageManagerInternal.filterAppAccess, the other way round. */
  boolean uidSees(int uid, String packageName) {
    PackageParser.Package target = ours(packageName) ? pkg() : systemPackage(packageName);  // whoever calls
    return target != null && uidSees(uid % 100000, target);
  }

  /** PackageManagerInternal.grantImplicitAccess. */
  void grantImplicitAccess(int recipientUid, int visibleUid) {
    visibility.grantImplicitAccess(recipientUid % 100000, visibleUid % 100000);
  }

  final PackageMonitorCallbacks monitorCallbacks = new PackageMonitorCallbacks(this);

  public void registerPackageMonitorCallback(android.os.IRemoteCallback callback, int userId) {
    int uid = android.os.Binder.getCallingUid();
    if (userId > 0 && uid != 0 && uid != 1000 && checkUidPermission("android.permission.INTERACT_ACROSS_USERS_FULL", uid) != 0) {
      throw new SecurityException("registerPackageMonitorCallback: uid " + uid + " may not ask for user " + userId);
    }
    monitorCallbacks.register(callback, uid);
  }

  public void unregisterPackageMonitorCallback(android.os.IRemoteCallback callback) {
    monitorCallbacks.unregister(callback);
  }

  private boolean isHidden(String packageName) {
    if (HostApps.of(packageName) == null || ours(packageName)) return false;
    PackageParser.Package p = systemPackage(packageName);
    return p != null && isHidden(p);
  }

  /** systemPackage as the caller sees it. */
  private PackageParser.Package visiblePackage(String packageName) {
    return isHidden(packageName) ? null : systemPackage(packageName);
  }

  // --- Applications installed at run time (PackageInstallerService) ------------------------

  /**
   * The applications installed after the image's, one line each in the shared /data/app, in the
   * index's format, without the last ones for those installed before the lines had them: they follow
   * the image's packages in the index, so their uids (10001 + position) stay the same from one run
   * to the next, and every query of the image's packages sees them.
   *
   * <p>A package uninstalled leaves a line at its place, "-" and nothing but its shared user's name while this one has other
   * packages: no uid is moved nor given again. Uninstalled with its data kept (DELETE_KEEP_DATA), the line is "-" and its name,
   * then "kept:", its version, the date it was first installed and its signatures, which an installation of it must match.
   */
  static final String INSTALLED_LIST = "/data/app/packages.list";

  private static List<String> readInstalled() {
    List<String> out = new ArrayList<>();
    File list = new File(INSTALLED_LIST);
    if (!list.isFile()) return out;
    try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(list))) {
      for (String line; (line = r.readLine()) != null; ) if (!line.isEmpty()) out.add(line);
    } catch (java.io.IOException e) {
      System.err.println("W/PackageManager: [AnyAndroid] liste des paquets installés illisible : " + e);
    }
    return out;
  }

  /** Whether that line is what an uninstalled package left. */
  private static boolean isGone(String[] line) {
    return line[0].startsWith("-");
  }

  /** Whether the package was installed at run time (not the application's nor the image's). */
  synchronized boolean isInstalled(String packageName) {
    int i = packageName == null ? -1 : systemIndexOf(packageName);
    return i >= 0 && systemIndex()[i][1].startsWith("/data/app/");
  }

  /** An application to install, verified: nothing of the version it replaces has changed yet. */
  static final class Staged {
    final PackageParser.Package parsed;
    final String sharedUser;
    /** The dates of its first installation, which an update keeps, and of this one: the same for a new application. */
    final long first, now;

    Staged(PackageParser.Package parsed, String sharedUser, long first, long now) {
      this.parsed = parsed;
      this.sharedUser = sharedUser;
      this.first = first;
      this.now = now;
    }
  }

  /**
   * preparePackage, then what reconcilePackages checks (InstallPackageHelper): the APKs of the folder `stage`, parsed by the real
   * PackageParser, their signatures verified; an update must come from the same signer and not go back in version. Throws with a
   * PackageManager INSTALL_* message.
   */
  synchronized Staged prepare(File stage) throws java.io.IOException {
    PackageParser.Package parsed;
    try {
      parsed = new PackageParser().parsePackage(stage, 0);
    } catch (PackageParser.PackageParserException e) {
      throw new java.io.IOException("INSTALL_PARSE_FAILED_NOT_APK: Failed to parse " + stage + ": " + e);
    }
    String name = parsed.packageName;
    if (ours(name) || (systemIndexOf(name) >= 0 && !isInstalled(name))) {
      // A package of the image or the launched application: updating a system package is not
      // done here.
      throw new java.io.IOException("INSTALL_FAILED_DUPLICATE_PACKAGE: Package " + name + " is a system package");
    }
    Object signing = verified(parsed);
    PackageParser.Package previous = isInstalled(name) ? systemPackage(name) : null;
    String[] before = previous != null ? null : keptLine(name);
    if (previous != null) {
      ensureCertificates(previous);
      assertUpdates(Reflect.get(previous, "mSigningDetails"), (Long) Reflect.call(previous, "getLongVersionCode"), parsed, signing);
    } else if (before != null) {
      // It gets the data its predecessor left: only the same signer, and not an older version (preparePackageLI).
      assertUpdates(keptSigning(before), keptNumber(before, 1), parsed, signing);
    }
    long now = System.currentTimeMillis();
    long first = previous != null ? installTimes(previous)[0] : before != null ? keptNumber(before, 2) : now;
    return new Staged(parsed, joinedSharedUser(parsed, signing, previous, before), first, now);
  }

  /**
   * commitPackagesLocked: the APKs of `stage` in a folder of their own, then the package in the index at once. The folder of the
   * version before is left as it is (PackageDeleter.Replaced): a process may have its files open, and it is the one in use until
   * the index says otherwise. Returns the package, null if it cannot be read.
   */
  synchronized PackageParser.Package commit(Staged staged, File stage, String installer) throws java.io.IOException {
    String name = staged.parsed.packageName;
    File old = codeDir(name), dir = nextCodeDir(name, old);
    File[] files = stage.listFiles();
    if (files == null) throw new java.io.IOException("INSTALL_FAILED_INTERNAL_ERROR: " + stage);
    PackageDeleter.leftover(dir, name, false);  // until it is the one in use
    if (!dir.mkdirs()) throw new java.io.IOException("INSTALL_FAILED_INSUFFICIENT_STORAGE: " + dir);
    if (installer == null && old != null) installer = installerLine(name);
    byte[] buf = new byte[1 << 18];
    try {
      for (File from : files) {
        File target = new File(dir, from.getName());
        try (java.io.InputStream in = new java.io.FileInputStream(from);
             java.io.OutputStream out = new java.io.FileOutputStream(target)) {
          for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        }
        // Read-only for the application, as installd leaves base.apk (system's, 0644): ART refuses
        // code from a file its process can write ("Writable dex file … is not allowed").
        target.setReadOnly();
      }
      if (installer != null) {
        try (java.io.FileWriter w = new java.io.FileWriter(new File(dir, INSTALLER_FILE))) {
          w.write(installer.isEmpty() ? "\n" : installer);  // as forgetInstaller
        }
      }
      try (java.io.FileWriter w = new java.io.FileWriter(new File(dir, TIMES_FILE))) {
        w.write(staged.first + "\t" + staged.now);
      }
      String shared = staged.sharedUser;
      writeInstalled(name, indexLine(staged.parsed, new File(dir, "base.apk"))
          + (shared == null ? "" : "\t" + shared + "\t" + providerActions(staged.parsed)));
    } catch (java.io.IOException | RuntimeException e) {
      if (PackageDeleter.removeCode(dir)) PackageDeleter.settled(dir);
      throw e;
    }
    PackageDeleter.settled(dir);
    forgetParsed(name);
    return systemPackage(name);
  }

  /** The folder of an installed package's APKs, null when it is not installed. */
  synchronized File codeDir(String name) {
    return isInstalled(name) ? new File(systemIndex()[systemIndexOf(name)][1]).getParentFile() : null;
  }

  /** getNextCodePath: a folder that no version had before, /data/app/<name>-<n>. */
  private static File nextCodeDir(String name, File old) {
    int n = old == null ? 0 : Integer.parseInt(old.getName().substring(name.length() + 1));
    File dir;
    do {
      dir = new File("/data/app/" + name + "-" + ++n);
    } while (dir.exists());
    return dir;
  }

  /** What was read of the package and of the index, read again. */
  private void forgetParsed(String name) {
    systemIndex = null;
    PackageParser.Package before = systemPackages.remove(name);
    if (before != null) {
      visibility.forget(before);
      synchronized (signed) {
        signed.remove(before);
      }
    }
    parsedEarly.remove(name);
    installTimes.remove(name);
  }

  // --- Applications uninstalled (PackageDeleter) ----------------------------------------------------

  /** Settings.removePackageLPw: an installed package out of the index, its files left. */
  synchronized PackageChanges.Removal remove(String name, boolean keepData) throws java.io.IOException {
    int i = systemIndexOf(name), uid = uidAt(i);
    String[] line = systemIndex()[i];
    String shared = line.length > 5 ? line[5] : "", kept = "";
    if (keepData) {
      PackageParser.Package p = systemPackage(name);
      if (p == null) throw new java.io.IOException("unreadable: " + line[1]);
      ensureCertificates(p);
      kept = name + "\tkept:" + Reflect.call(p, "getLongVersionCode") + ":" + installTimes(p)[0] + ":"
          + certificates(Reflect.get(p, "mSigningDetails"));
    }
    writeInstalled(name, "-" + (keepData ? kept : "\t") + "\t\t\t\t" + shared + "\t");
    forgetParsed(name);
    if (!shared.isEmpty() && memberOf(shared) == null) leaveSharedUser(shared);
    if (!keepData) forgetStates(name);
    return new PackageChanges.Removal(name, uid, !keepData && namesOfUid(uid).isEmpty() && !isKept(uid), !keepData);
  }

  /** checkAndPruneSharedUserLPw: the last package of a shared user takes it away; the next one starts another, with its uid. */
  private void leaveSharedUser(String shared) throws java.io.IOException {
    List<String> lines = readInstalled();
    for (int i = 0; i < lines.size(); i++) if (lines.get(i).equals("-\t\t\t\t\t" + shared + "\t")) lines.set(i, "-\t\t\t\t\t\t");
    writeInstalled(lines);
    systemIndex = null;
  }

  /** The installed packages and their uids. */
  synchronized java.util.Map<String, Integer> installedUids() {
    java.util.Map<String, Integer> out = new java.util.TreeMap<>();
    for (String line : readInstalled()) {
      String name = line.substring(0, line.indexOf('\t'));
      if (isInstalled(name)) out.put(name, uidAt(systemIndexOf(name)));
    }
    return out;
  }

  /** Whether a package with its data kept has that uid. */
  synchronized boolean isKept(int uid) {
    String[][] index = systemIndex();
    for (int i = 0; i < index.length; i++) if (index[i][0].length() > 1 && isGone(index[i]) && uidAt(i) == uid) return true;
    return false;
  }

  synchronized boolean isKept(String packageName) {
    return keptLine(packageName) != null;
  }

  /** The line of a package uninstalled with its data kept, or null. */
  private String[] keptLine(String name) {
    for (String[] e : systemIndex()) if (e[0].length() == name.length() + 1 && isGone(e) && e[0].endsWith(name)) return e;
    return null;
  }

  /** Its version (1), the date of its first installation (2). */
  private static long keptNumber(String[] kept, int field) {
    return Long.parseLong(kept[1].split(":", -1)[field]);
  }

  /** The signatures, without those before a rotation: an installation with one of these is refused. */
  private static String certificates(Object signing) {
    Object[] signatures = signing == null ? null : (Object[]) Reflect.get(signing, "signatures");
    List<String> out = new ArrayList<>();
    if (signatures != null) for (Object s : signatures) out.add((String) Reflect.call(s, "toCharsString"));
    return String.join(",", out);
  }

  /** SigningDetails of those signatures, null for a package that had none. */
  private static Object keptSigning(String[] kept) {
    String hex = kept[1].split(":", -1)[3];
    if (hex.isEmpty()) return null;
    String[] all = hex.split(",");
    Class<?> signature = Reflect.type("android.content.pm.Signature");
    Object signatures = java.lang.reflect.Array.newInstance(signature, all.length);
    for (int i = 0; i < all.length; i++) java.lang.reflect.Array.set(signatures, i, Reflect.newInstance(signature, all[i]));
    final int v2 = 2;  // SigningDetails.SignatureSchemeVersion
    return Reflect.newInstance(Reflect.type("android.content.pm.SigningDetails"), signatures, v2);
  }

  public void deletePackageVersioned(android.content.pm.VersionedPackage versionedPackage,
      android.content.pm.IPackageDeleteObserver2 observer, int userId, int deleteFlags) {
    deleter.delete(versionedPackage, observer, userId, deleteFlags, android.os.Binder.getCallingUid(), false);
  }

  /** deleteExistingPackageAsUser: of a package another user has too; there is no other. */
  public void deleteExistingPackageAsUser(android.content.pm.VersionedPackage versionedPackage,
      android.content.pm.IPackageDeleteObserver2 observer, int userId) {
    deleter.deleteExisting(versionedPackage, observer, userId, android.os.Binder.getCallingUid());
  }

  /** The packages that are not to be uninstalled, kept with the states of the components. */
  private final java.util.Set<String> blockedUninstalls = new java.util.TreeSet<>();

  public synchronized boolean setBlockUninstallForUser(String packageName, boolean blockUninstall, int userId) {
    PackageDeleter.enforceDelete(this, android.os.Binder.getCallingUid());
    if (anyPackage(packageName) == null) return false;
    if (blockUninstall ? blockedUninstalls.add(packageName) : blockedUninstalls.remove(packageName)) writeRestrictions();
    return true;
  }

  public synchronized boolean getBlockUninstallForUser(String packageName, int userId) {
    return anyPackage(packageName) != null && blockedUninstalls.contains(packageName);
  }

  public void deletePackageAsUser(String packageName, int versionCode, android.content.pm.IPackageDeleteObserver observer, int userId,
      int flags) {
    deletePackageVersioned(new android.content.pm.VersionedPackage(packageName, versionCode), new PackageDeleter.Legacy(observer),
        userId, flags);
  }

  /** getRequiredUninstallerLPr: the uid of the image's package that asks the user before an uninstallation; -1 without one. */
  int uninstallerUid() {
    Intent intent = new Intent("android.intent.action.UNINSTALL_PACKAGE");
    intent.setData(android.net.Uri.parse("package:foo.bar"));
    return uidOfSystemActivity(intent);
  }

  /** getStorageManagerPackageName, its uid. */
  int storageManagerUid() {
    return uidOfSystemActivity(new Intent("android.os.storage.action.MANAGE_STORAGE"));
  }

  private int uidOfSystemActivity(Intent intent) {
    intent.addCategory("android.intent.category.DEFAULT");
    for (ResolveInfo r : activitiesFor(intent, null, MATCH_DEFAULT_ONLY, 0)) {
      ApplicationInfo ai = r.activityInfo.applicationInfo;
      if ((ai.flags & FLAG_SYSTEM) != 0) return ai.uid;
    }
    return -1;
  }

  /** getRequiredButNotReallyRequiredVerifiersLPr: a package of the image that verifies the installations (the Play Store). */
  boolean isRequiredVerifier(int uid) {
    if (checkUidPermission("android.permission.PACKAGE_VERIFICATION_AGENT", uid) != PERMISSION_GRANTED) return false;
    for (PackageParser.Package p : packagesOfUid(uid)) {
      if ((p.applicationInfo.flags & FLAG_SYSTEM) == 0) continue;
      for (PackageParser.Activity r : p.receivers) {
        for (PackageParser.ActivityIntentInfo f : r.intents) {
          for (int i = 0; i < f.countActions(); i++) {
            if ("android.intent.action.PACKAGE_NEEDS_VERIFICATION".equals(f.getAction(i))) return true;
          }
        }
      }
    }
    return false;
  }

  /** Whether the uid is a shared user's that other packages have too. */
  boolean hasOtherPackages(int uid, String packageName) {
    List<String> names = namesOfUid(uid);
    names.remove(packageName);
    return !names.isEmpty();
  }

  /** The package that installed this one (PackageInstaller.SessionParams), beside its APKs. */
  private static final String INSTALLER_FILE = "installer";

  /** The dates of a package's first installation and of its last update, beside its APKs. */
  private static final String TIMES_FILE = "times";
  private final java.util.Map<String, long[]> installTimes = new java.util.HashMap<>();

  /**
   * firstInstallTime and lastUpdateTime (ScanPackageUtils.scanPackageOnly): those of its installation;
   * for a package that has none recorded (the image's, the launched application), "we need
   * *something*": the date of its APKs, the latest of them (getLastModifiedTime). Never 0: GmsCore
   * takes such a package for unknown and refuses it the accounts.
   */
  private synchronized long[] installTimes(PackageParser.Package p) {
    long[] times = installTimes.get(p.packageName);
    if (times != null) return times;
    ApplicationInfo ai = p.applicationInfo;
    if (isInstalled(p.packageName)) {
      try (java.io.BufferedReader r = new java.io.BufferedReader(
               new java.io.FileReader(new File(new File(ai.sourceDir).getParentFile(), TIMES_FILE)))) {
        String[] dates = String.valueOf(r.readLine()).split("\t");
        times = new long[] {Long.parseLong(dates[0]), Long.parseLong(dates[1])};
      } catch (java.io.IOException | RuntimeException e) {
        times = null;  // installed before the dates were kept
      }
    }
    if (times == null) {
      long modified = new File(ai.sourceDir).lastModified();
      if (ai.splitSourceDirs != null) {
        for (String split : ai.splitSourceDirs) modified = Math.max(modified, new File(split).lastModified());
      }
      times = new long[] {modified, modified};
    }
    installTimes.put(p.packageName, times);
    return times;
  }

  /** The line of an installed package in {@link #INSTALLED_LIST}. */
  private static String indexLine(PackageParser.Package parsed, File base) {
    StringBuilder authorities = new StringBuilder();
    for (PackageParser.Provider pr : parsed.providers) {
      if (pr.info.authority != null) authorities.append(authorities.length() > 0 ? ";" : "").append(pr.info.authority);
    }
    java.util.Set<String> actions = new java.util.LinkedHashSet<>(), serviceActions = new java.util.LinkedHashSet<>();
    for (PackageParser.Activity a : parsed.activities) {
      for (PackageParser.ActivityIntentInfo f : a.intents) for (int i = 0; i < f.countActions(); i++) actions.add(f.getAction(i));
    }
    for (PackageParser.Service sv : parsed.services) {
      for (PackageParser.ServiceIntentInfo f : sv.intents) for (int i = 0; i < f.countActions(); i++) serviceActions.add(f.getAction(i));
    }
    return parsed.packageName + "\t" + base.getPath() + "\t" + authorities + "\t" + String.join(";", actions) + "\t"
        + String.join(";", serviceActions);
  }

  private static String providerActions(PackageParser.Package parsed) {
    java.util.Set<String> actions = new java.util.LinkedHashSet<>();
    for (PackageParser.Provider pr : parsed.providers) {
      for (PackageParser.ProviderIntentInfo f : pr.intents) for (int i = 0; i < f.countActions(); i++) actions.add(f.getAction(i));
    }
    return String.join(";", actions);
  }

  /** The list with this package's line, at its place when it had one: the others' uids do not move. */
  private static void writeInstalled(String name, String line) throws java.io.IOException {
    List<String> lines = readInstalled();
    boolean known = false;
    for (int i = 0; i < lines.size(); i++) {
      if (!lines.get(i).startsWith(name + "\t") && !lines.get(i).startsWith("-" + name + "\t")) continue;
      lines.set(i, line);
      known = true;
    }
    if (!known) lines.add(line);
    writeInstalled(lines);
  }

  private static void writeInstalled(List<String> lines) throws java.io.IOException {
    File next = new File(INSTALLED_LIST + ".new");  // whole or not at all: every installed application is in it
    try (java.io.FileWriter w = new java.io.FileWriter(next)) {
      for (String l : lines) w.write(l + "\n");
    }
    if (!next.renameTo(new File(INSTALLED_LIST))) throw new java.io.IOException("cannot write " + INSTALLED_LIST);
  }

  /**
   * The signatures of every APK of the package, verified, and the same in all of them
   * (PackageParser.collectCertificates): its SigningDetails, null for a package without any
   * signature. A phone refuses that one; here it installs, for an application one builds oneself.
   */
  private static Object verified(PackageParser.Package parsed) throws java.io.IOException {
    try {
      Reflect.callStatic(PackageParser.class, "collectCertificates", parsed, false);
      return Reflect.get(parsed, "mSigningDetails");
    } catch (RuntimeException e) {
      Throwable cause = e;
      while (cause.getCause() != null && !(cause instanceof PackageParser.PackageParserException)) cause = cause.getCause();
      Object error = cause instanceof PackageParser.PackageParserException ? Reflect.get(cause, "error") : null;
      if (Integer.valueOf(INSTALL_PARSE_FAILED_NO_CERTIFICATES).equals(error) && !claimsSignature(parsed)) {
        System.err.println("W/PackageManager: [AnyAndroid] paquet sans signature installé : " + parsed.packageName);
        return null;
      }
      throw new java.io.IOException((Integer.valueOf(-104).equals(error) ? "INSTALL_PARSE_FAILED_INCONSISTENT_CERTIFICATES: "
          : "INSTALL_PARSE_FAILED_NO_CERTIFICATES: ") + cause.getMessage());
    }
  }

  private static final int INSTALL_PARSE_FAILED_NO_CERTIFICATES = -103;

  /** Whether an APK of the package has a signature, even a wrong one: a signing block, or a file of v1. */
  private static boolean claimsSignature(PackageParser.Package parsed) throws java.io.IOException {
    List<String> apks = new ArrayList<>();
    apks.add((String) Reflect.get(parsed, "baseCodePath"));
    String[] splits = (String[]) Reflect.get(parsed, "splitCodePaths");
    if (splits != null) apks.addAll(java.util.Arrays.asList(splits));
    for (String apk : apks) {
      try (java.util.zip.ZipFile zip = new java.util.zip.ZipFile(apk)) {
        for (java.util.Enumeration<? extends java.util.zip.ZipEntry> e = zip.entries(); e.hasMoreElements(); ) {
          String entry = e.nextElement().getName().toUpperCase(java.util.Locale.ROOT);
          if (entry.startsWith("META-INF/") && (entry.endsWith(".SF") || entry.endsWith(".RSA") || entry.endsWith(".DSA")
              || entry.endsWith(".EC"))) {
            return true;
          }
        }
      }
      try (java.io.RandomAccessFile f = new java.io.RandomAccessFile(apk, "r")) {
        // The signing block ends with its magic just before the central directory, whose offset is
        // in the last record of the file.
        int tail = (int) Math.min(f.length(), 65557);
        byte[] end = new byte[tail];
        f.seek(f.length() - tail);
        f.readFully(end);
        for (int i = tail - 22; i >= 0; i--) {
          if (end[i] != 'P' || end[i + 1] != 'K' || end[i + 2] != 5 || end[i + 3] != 6) continue;
          long directory = (end[i + 16] & 0xffL) | (end[i + 17] & 0xffL) << 8 | (end[i + 18] & 0xffL) << 16
              | (end[i + 19] & 0xffL) << 24;
          byte[] magic = new byte[16];
          if (directory < 16 || directory > f.length()) return true;  // not a sound APK
          f.seek(directory - 16);
          f.readFully(magic);
          if (new String(magic, java.nio.charset.StandardCharsets.ISO_8859_1).equals("APK Sig Block 42")) return true;
          break;
        }
      }
    }
    return false;
  }

  /** verifySignatures, then checkDowngrade: whether `parsed` may replace that version, of those SigningDetails. */
  private static void assertUpdates(Object before, long old, PackageParser.Package parsed, Object signing) throws java.io.IOException {
    String name = parsed.packageName;
    boolean signed = before != null && Reflect.get(before, "signatures") != null;
    final int installedData = 1, rollback = 8;  // SigningDetails.CertCapabilities
    if (signed && (signing == null || !((Boolean) Reflect.call(signing, "checkCapability", before, installedData)
        || (Boolean) Reflect.call(before, "checkCapability", signing, rollback)))) {
      throw new java.io.IOException("INSTALL_FAILED_UPDATE_INCOMPATIBLE: Existing package " + name
          + " signatures do not match newer version; ignoring!");
    }
    long next = (Long) Reflect.call(parsed, "getLongVersionCode");
    if (next < old) {
      throw new java.io.IOException("INSTALL_FAILED_VERSION_DOWNGRADE: Downgrade detected: Update version code " + next
          + " is older than current " + old);
    }
  }

  /** The APKs of an installed package: its base and its splits; null when it is not installed. */
  synchronized List<File> installedApks(String packageName) {
    if (!isInstalled(packageName)) return null;
    List<File> out = new ArrayList<>();
    File[] files = new File(systemIndex()[systemIndexOf(packageName)][1]).getParentFile().listFiles();
    if (files != null) for (File f : files) if (f.getName().endsWith(".apk")) out.add(f);
    return out;
  }

  /**
   * What PackageManagerService completes for a package of several APKs (its splits: a feature,
   * the resources of a language or of a density, the native code of an ABI), for LoadedApk to
   * take code, resources and libraries from all of them.
   */
  private static void attachSplits(PackageParser.Package p) {
    String[] paths = (String[]) Reflect.get(p, "splitCodePaths");
    if (paths == null || paths.length == 0) return;
    Reflect.set(p.applicationInfo, "splitNames", Reflect.get(p, "splitNames"));
    Reflect.call(p, "setApplicationInfoSplitCodePaths", (Object) paths);
    Reflect.call(p, "setApplicationInfoSplitResourcePaths", (Object) paths);
  }

  /** PackageAbiHelper.derivePackageAbi: the first ABI of the device that the APKs have libraries for. */
  private static String abi(List<File> apks) {
    boolean arm64 = false;
    for (File apk : apks) {
      try (java.util.zip.ZipFile zip = new java.util.zip.ZipFile(apk)) {
        for (java.util.Enumeration<? extends java.util.zip.ZipEntry> e = zip.entries(); e.hasMoreElements(); ) {
          String entry = e.nextElement().getName();
          if (!entry.endsWith(".so")) continue;
          if (entry.startsWith("lib/x86_64/")) return "x86_64";
          if (entry.startsWith("lib/arm64-v8a/")) arm64 = true;
        }
      } catch (java.io.IOException e) {
        System.err.println("W/PackageManager: [AnyAndroid] APK illisible : " + apk + " : " + e);
      }
    }
    return arm64 ? "arm64-v8a" : "x86_64";
  }

  private int systemIndexOf(String packageName) {
    String[][] index = systemIndex();
    for (int i = 0; i < index.length; i++) if (index[i][0].equals(packageName) && !isGone(index[i])) return i;
    return -1;
  }

  /**
   * The uids of the system's shared users (Process.*_UID): a package declaring one of them as
   * android:sharedUserId runs with it (TelephonyProvider as android.uid.phone).
   */
  private static int sharedUid(String sharedUserId) {
    if (sharedUserId == null) return -1;
    switch (sharedUserId) {
      case "android.uid.system": return 1000;
      case "android.uid.phone": return 1001;
      case "android.uid.bluetooth": return 1002;
      case "android.uid.nfc": return 1027;
      case "android.uid.se": return 1068;
      case "android.uid.networkstack": return 1073;
      case "android.uid.shell": return 2000;
      default: return -1;
    }
  }

  /** The uid of a system package (its shared user's, else from 10001), or -1. */
  synchronized int systemPackageUid(String packageName) {
    int i = packageName == null || ours(packageName) ? -1 : systemIndexOf(packageName);
    return i < 0 ? -1 : uidAt(i);
  }

  // --- Shared users (android:sharedUserId, SharedUserSetting) ------------------------------------------

  /** What {@link #parseAt} parsed to know a shared user, until {@link #systemPackage} takes it. */
  private final java.util.Map<String, PackageParser.Package> parsedEarly = new java.util.HashMap<>();

  private PackageParser.Package parseAt(int i) throws PackageParser.PackageParserException {
    String[] e = systemIndex()[i];
    PackageParser.Package early = parsedEarly.remove(e[0]);
    if (early != null) return early;
    // An installed application is a directory: its base APK and its splits.
    File apk = new File(e[1]);
    return new PackageParser().parsePackage(e[1].startsWith("/data/app/") ? apk.getParentFile() : apk, 0);
  }

  /** The shared user of the index's package `i`; null when it has none, or left it (sharedUserMaxSdkVersion). */
  private String sharedUserAt(int i) {
    String[] e = systemIndex()[i];
    if (e.length < 6 || e[5].isEmpty()) return null;
    if (e[5].charAt(0) != '?') return e[5];
    // A resource says whether it left it: PackageParser reads it.
    PackageParser.Package p = systemPackages.get(e[0]);
    if (p == null) p = parsedEarly.get(e[0]);
    if (p == null) {
      try {
        p = parseAt(i);
      } catch (PackageParser.PackageParserException x) {
        return null;  // systemPackage says it
      }
      parsedEarly.put(e[0], p);
    }
    return (String) Reflect.get(p, "mSharedUserId");
  }

  /** Whether the index's package `i`, not the launched application, is one of the shared user's, or was. */
  private boolean isMember(int i, String sharedUser) {
    String[] e = systemIndex()[i];
    return !ours(e[0]) && e.length > 5 && (e[5].equals(sharedUser) || e[5].equals("?" + sharedUser))
        && sharedUser.equals(sharedUserAt(i));
  }

  /** The uid of the index's package `i`: that of its shared user, whose first package gives it, or its own. */
  private int uidAt(int i) {
    HostApps.App app = hostApp(i);
    if (app != null) return app.uid;
    String shared = sharedUserAt(i);
    if (shared == null) return FIRST_SYSTEM_PACKAGE_UID + i;
    int known = sharedUid(shared);
    if (known >= 0) return known;
    if (shared.equals(launchedSharedUser())) return SystemServer.APP_UID;
    int first = 0;
    while (first < i && !isMember(first, shared)) first++;
    return FIRST_SYSTEM_PACKAGE_UID + first;
  }

  /** launchedSharedUser, once known; "" for none. */
  private String launchedSharedUser;

  /**
   * The shared user of the launched application, null when it has none or may not join it: a phone would refuse to
   * install it (INSTALL_FAILED_SHARED_USER_INCOMPATIBLE); here it runs with a uid of its own.
   */
  private synchronized String launchedSharedUser() {
    if (launchedSharedUser == null) {
      String shared = (String) Reflect.get(pkg(), "mSharedUserId");
      launchedSharedUser = "";  // while the signatures are compared
      if (shared != null) {
        String member = memberOf(shared);
        if (member == null || mayJoin(signingDetails(packageName()), member)) {
          launchedSharedUser = shared;
          systemPackages.remove(member);  // read for its signatures, without the uid it now has
        } else {
          System.err.println("W/PackageManager: [AnyAndroid] " + incompatible(packageName(), shared));
        }
      }
    }
    return launchedSharedUser.isEmpty() ? null : launchedSharedUser;
  }

  /**
   * A package of the shared user, for its signatures ("android" for the system's), "-" and its name for one uninstalled with its
   * data kept; null when it has none.
   */
  private String memberOf(String sharedUser) {
    if (sharedUser.equals("android.uid.system")) return "android";
    String kept = null;
    for (int i = 0; i < systemIndex().length; i++) {
      String[] e = systemIndex()[i];
      if (e[0].equals("-") || !isMember(i, sharedUser)) continue;
      if (!isGone(e)) return e[0];
      kept = e[0];
    }
    return kept;
  }

  /** canJoinSharedUserId: the same signer as the shared user's packages, or one whose rotated key allows it. */
  private boolean mayJoin(Object signing, String member) {
    Object theirs = member.startsWith("-") ? keptSigning(keptLine(member.substring(1))) : signingDetails(member);
    if (signing == null || Reflect.get(signing, "signatures") == null) return false;
    if (theirs == null || Reflect.get(theirs, "signatures") == null) return false;
    final int sharedUserId = 2;  // SigningDetails.CertCapabilities.SHARED_USER_ID
    return (Boolean) Reflect.call(signing, "checkCapability", theirs, sharedUserId)
        || (Boolean) Reflect.call(theirs, "checkCapability", signing, sharedUserId);
  }

  private static String incompatible(String packageName, String sharedUser) {
    return "Package " + packageName + " has no signatures that match those in shared user " + sharedUser + "; ignoring!";
  }

  /**
   * What the installed package's line says of its shared user: "" for none, null for a package installed before the lines
   * had one, which keeps its uid. An update may not change it; one that leaves it (sharedUserMaxSdkVersion) keeps it, a new
   * package that leaves it never has it (scanPackageNew). `kept`: the line of one that left its data.
   */
  private String joinedSharedUser(PackageParser.Package parsed, Object signing, PackageParser.Package previous, String[] kept)
      throws java.io.IOException {
    String shared = (String) Reflect.get(parsed, "mSharedUserId");
    if (previous != null || kept != null) {
      String[] line = previous == null ? kept : systemIndex()[systemIndexOf(parsed.packageName)];
      if (line.length < 6) return null;
      String next = shared == null && !line[5].isEmpty() ? declaredSharedUser(parsed) : shared;
      if (!line[5].equals(next == null ? "" : next)) {
        throw new java.io.IOException("INSTALL_FAILED_UID_CHANGED: Package " + parsed.packageName + " shared user changed from "
            + (line[5].isEmpty() ? "<nothing>" : line[5]) + " to " + (next == null ? "<nothing>" : next));
      }
      if (shared != null && previous != null && Reflect.get(previous, "mSharedUserId") == null) {
        throw new java.io.IOException("INSTALL_FAILED_UID_CHANGED: Package " + parsed.packageName + " attempting to rejoin " + shared);
      }
      return line[5];
    }
    if (shared == null) return "";
    String member = shared.equals(launchedSharedUser()) ? packageName() : memberOf(shared);
    if (member != null && !mayJoin(signing, member)) {
      throw new java.io.IOException("INSTALL_FAILED_SHARED_USER_INCOMPATIBLE: " + incompatible(parsed.packageName, shared));
    }
    return shared;
  }

  /** android:sharedUserId as the manifest has it, where PackageParser drops that of a package that leaves it; or null. */
  private static String declaredSharedUser(PackageParser.Package parsed) {
    Object assets = Reflect.callStatic(Reflect.type("android.content.res.ApkAssets"), "loadFromPath",
        (String) Reflect.get(parsed, "baseCodePath"));
    try {
      org.xmlpull.v1.XmlPullParser parser = (org.xmlpull.v1.XmlPullParser) Reflect.call(assets, "openXml", "AndroidManifest.xml");
      int event = parser.next();
      while (event != START_TAG && event != END_DOCUMENT) event = parser.next();
      return event == START_TAG ? parser.getAttributeValue("http://schemas.android.com/apk/res/android", "sharedUserId") : null;
    } catch (org.xmlpull.v1.XmlPullParserException | java.io.IOException e) {
      return null;
    } finally {
      Reflect.call(assets, "close");
    }
  }

  /** The index's package that gives its uid, or -1. */
  private int indexOfUid(int appId) {
    HostApps.App app = HostApps.ofUid(appId);
    int i = app != null ? systemIndexOf(app.name) : appId - FIRST_SYSTEM_PACKAGE_UID;
    return i < systemIndex().length ? i : -1;
  }

  /** The packages of a uid, by name: "android" first for the system's; none for a uid without package. */
  private synchronized List<String> namesOfUid(int uid) {
    int appId = uid % 100000;
    List<String> out = new ArrayList<>();
    if (appId == 1000) out.add("android");
    String[][] index = systemIndex();
    String shared = null;
    if (appId == SystemServer.APP_UID) {
      out.add(packageName());
      shared = launchedSharedUser();
    } else if (appId >= FIRST_SYSTEM_PACKAGE_UID) {
      int i = indexOfUid(appId);
      if (i < 0 || ours(index[i][0]) || uidAt(i) != appId) return out;
      shared = sharedUserAt(i);
      if (shared == null && !isGone(index[i])) out.add(index[i][0]);
    } else {
      shared = sharedUserOf(appId);
    }
    if (shared != null) for (int i = 0; i < index.length; i++) if (!isGone(index[i]) && isMember(i, shared)) out.add(index[i][0]);
    return out;
  }

  /** The system's shared user with that uid, or null. */
  private static String sharedUserOf(int uid) {
    for (String name : new String[] {"android.uid.system", "android.uid.phone", "android.uid.bluetooth", "android.uid.nfc",
             "android.uid.se", "android.uid.networkstack", "android.uid.shell"}) {
      if (sharedUid(name) == uid) return name;
    }
    return null;
  }

  /** The package of the system image with that name, parsed on first use (null if absent). */
  synchronized PackageParser.Package systemPackage(String packageName) {
    if (packageName == null || ours(packageName)) return null;
    PackageParser.Package cached = systemPackages.get(packageName);
    if (cached != null) return cached;
    int i = systemIndexOf(packageName);
    if (i < 0) return null;
    String apk = systemIndex()[i][1];
    try {
      boolean installed = apk.startsWith("/data/app/");
      PackageParser.Package p = parseAt(i);
      // What PackageManagerService completes for a system package: uid, paths, flags,
      // process names, data directories of user 0.
      ApplicationInfo ai = p.applicationInfo;
      parsedEarly.put(packageName, p);  // sharedUserAt may ask for it
      ai.uid = uidAt(i);
      parsedEarly.remove(packageName);
      // A package sharing the application's shared user has its uid (GoogleServicesFramework
      // with GmsCore, com.google.uid.shared): its data directories are the application's to
      // use (createPackageContext then openFileOutput), so they are there (a child process mounts
      // its own, ChildProcess).
      if (ai.uid == SystemServer.APP_UID) {
        if (aa.host.Processes.enabled()) aa.host.ChildProcess.nativeMountSharedUserData(p.packageName);
        else nativeMountPackageData(p.packageName);
      }
      ai.sourceDir = apk;
      ai.publicSourceDir = apk;
      attachSplits(p);
      // Its own process (ADR-012: exec image:<APK>, or data:<APK> for an installed one) serves the APK's x86_64 libraries at
      // /data/app/<package>/lib/x86_64, as for the application: GmsCore's NativeHotLoader loads
      // libgmscore from there (the image has no lib directory beside the APK).
      String abi = installed ? abi(installedApks(p.packageName)) : "x86_64";
      ai.nativeLibraryDir = "/data/app/" + p.packageName + "/lib/" + (abi.equals("x86_64") ? abi : "arm64");
      // Its ABI (PackageAbiHelper): LoadedApk.makePaths then searches "<apk>!/lib/x86_64", where a
      // system application keeps its libraries uncompressed (GmsCore's conscrypt), in its own
      // process and in another that loads its code (ADR-012).
      Reflect.set(ai, "primaryCpuAbi", abi);
      if (!installed) ai.flags |= FLAG_SYSTEM;
      if (apk.contains("/priv-app/")) Reflect.set(ai, "privateFlags", (Integer) Reflect.get(ai, "privateFlags") | PRIVATE_FLAG_PRIVILEGED);
      if (ai.processName == null) ai.processName = p.packageName;
      for (PackageParser.Activity a : p.activities) if (a.info.processName == null) a.info.processName = ai.processName;
      for (PackageParser.Activity r : p.receivers) if (r.info.processName == null) r.info.processName = ai.processName;
      for (PackageParser.Service sv : p.services) if (sv.info.processName == null) sv.info.processName = ai.processName;
      for (PackageParser.Provider pr : p.providers) if (pr.info.processName == null) pr.info.processName = ai.processName;
      // Its <uses-library> (org.apache.http.legacy…), as for the application: its own process
      // (ADR-012) builds its class loader from them.
      SharedLibraries.attach(p);
      ai.initForUser(0);
      systemPackages.put(packageName, p);
      return p;
    } catch (PackageParser.PackageParserException e) {
      System.err.println("W/PackageManager: [AnyAndroid] paquet système illisible : " + apk + " : " + e);
      return null;
    }
  }

  /** The system package declaring the authority (authorities separated by ';'), or null. */
  private String systemPackageForAuthority(String authority) {
    for (String[] e : systemIndex()) {
      if (e.length < 3 || e[2].isEmpty()) continue;
      for (String a : e[2].split(";")) if (a.equals(authority)) return e[0];
    }
    // An authority given as a resource (android:authorities="@string/…", GmsCore's
    // GservicesProvider): the index keeps the reference; PackageParser resolves it.
    for (String[] e : systemIndex()) {
      if (e.length < 3 || !e[2].contains("@") || ours(e[0])) continue;
      PackageParser.Package p = systemPackage(e[0]);
      if (p == null) continue;
      for (PackageParser.Provider pr : p.providers) {
        if (pr.info.authority != null && java.util.Arrays.asList(pr.info.authority.split(";")).contains(authority)) {
          return e[0];
        }
      }
    }
    return null;
  }

  /** The parsed package of that name: the application's or one of the image (null if unknown, or hidden from the caller). */
  private PackageParser.Package anyPackage(String packageName) {
    return ours(packageName) ? pkg() : visiblePackage(packageName);
  }

  /** The package name of the one installed application. */
  String packageName() {
    return pkg().packageName;
  }

  /** The application's main process (android:process of its <application>, else its package). */
  String processName() {
    return pkg().applicationInfo.processName;
  }

  /**
   * ComputerEngine.queryIntentServicesInternal reduced to resolveService: the explicit component,
   * else the first service of the application whose intent filter matches (the intent must name
   * the application's package, as ContextImpl.validateServiceIntent requires a package).
   */
  ServiceInfo resolveService(Intent intent, String resolvedType, long flags) {
    ComponentName component = intent.getComponent();
    if (component != null) return getServiceInfo(component, flags, 0);
    // Another package's exported services (ADR-012), with its processes of its own.
    PackageParser.Package owner = ours(intent.getPackage()) ? pkg()
        : aa.host.Processes.enabled() ? visiblePackage(intent.getPackage()) : null;
    if (owner == null) return null;
    // ComputerEngine: another uid sees only the exported services (the package's own processes,
    // and the system, see them all).
    int caller = android.os.Binder.getCallingUid() % 100000;
    boolean exportedOnly = owner != pkg() && caller != owner.applicationInfo.uid % 100000 && caller != 1000 && caller != 0;
    String type = resolvedType != null ? resolvedType : intent.getType();
    for (PackageParser.Service s : owner.services) {
      if (s.intents == null || (exportedOnly && !s.info.exported)) continue;
      for (PackageParser.ServiceIntentInfo filter : s.intents) {
        if (filter.match(intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(),
            "AnyAndroid") >= 0) {
          ServiceInfo info = visible(PackageParser.generateServiceInfo(s, (int) flags, FrameworkPackageUserState.DEFAULT, 0),
              s.className, flags);
          if (info == null) break;
          return info;
        }
      }
    }
    return null;
  }

  /**
   * ComputerEngine.resolveContentProvider: the application's provider declaring the authority
   * (authorities are separated by ';').
   */
  ProviderInfo providerForAuthority(String authority, long flags) {
    if (authority == null) return null;
    PackageParser.Package owner = pkg();
    boolean declared = false;
    for (PackageParser.Provider p : owner.providers) {
      if (p.info.authority != null && java.util.Arrays.asList(p.info.authority.split(";")).contains(authority)) declared = true;
    }
    if (!declared) {
      owner = systemPackage(systemPackageForAuthority(authority));
      if (owner == null) return null;
    }
    for (PackageParser.Provider p : owner.providers) {
      String authorities = p.info.authority;
      if (authorities == null) continue;
      for (String a : authorities.split(";")) {
        if (a.equals(authority)) {
          return PackageParser.generateProviderInfo(p, (int) flags, FrameworkPackageUserState.DEFAULT, 0);
        }
      }
    }
    return null;
  }

  /**
   * ComputerEngine.resolveContentProvider: the provider declaring the authority (the
   * application's, else a system package's), with the flags asked (GET_META_DATA for a
   * FileProvider's paths), unless disabled.
   */
  public ProviderInfo resolveContentProvider(String name, long flags, int userId) {
    ProviderInfo info = providerForAuthority(name, flags);
    if (info == null) return null;
    return ours(info.packageName) ? visible(info, info.name, flags) : info;
  }

  /** The &lt;permission&gt; elements of the application's manifest, as PackageParser read them. */
  List<android.content.pm.PermissionInfo> declaredPermissions() {
    List<android.content.pm.PermissionInfo> out = new ArrayList<>();
    if (pkg().permissions != null) {
      for (PackageParser.Permission p : pkg().permissions) if (p.info != null) out.add(p.info);
    }
    return out;
  }

  /** PackageManager.GET_META_DATA. */
  private static final int GET_META_DATA = 0x80;

  /**
   * The application's services whose intent filters declare the action, with their meta-data
   * (GET_META_DATA), as RegisteredServicesCache.queryIntentServices finds them.
   */
  List<ServiceInfo> servicesForAction(String action) {
    List<ServiceInfo> out = new ArrayList<>();
    addServicesForAction(pkg(), action, out);
    // RegisteredServicesCache scans every package: with processes of their own (ADR-012), the
    // image's packages that declare the action too (GmsCore's com.google authenticator).
    if (aa.host.Processes.enabled()) {
      for (String[] e : systemIndex()) {
        if (e.length < 5 || e[4].isEmpty() || ours(e[0])) continue;
        if (!java.util.Arrays.asList(e[4].split(";")).contains(action)) continue;
        PackageParser.Package p = systemPackage(e[0]);
        if (p != null) addServicesForAction(p, action, out);
      }
    }
    return out;
  }

  private static void addServicesForAction(PackageParser.Package owner, String action, List<ServiceInfo> out) {
    for (PackageParser.Service s : owner.services) {
      if (s.intents == null) continue;
      boolean found = false;
      for (PackageParser.ServiceIntentInfo filter : s.intents) {
        for (int i = 0; i < filter.countActions() && !found; i++) found = action.equals(filter.getAction(i));
      }
      if (!found) continue;
      ServiceInfo info = PackageParser.generateServiceInfo(s, GET_META_DATA, FrameworkPackageUserState.DEFAULT, 0);
      if (info != null) out.add(info);
    }
  }

  private static <C extends PackageParser.Component<?>> C find(List<C> components, ComponentName name) {
    if (name == null || components == null) return null;
    for (C c : components) {
      if (c.className.equals(name.getClassName())) return c;
    }
    return null;
  }

  /**
   * The platform package "android" (framework-res.apk, run by system_server), as
   * PackageManagerService reports it: what PackageItemInfo.loadLabel needs to read the label of
   * a platform permission or resource.
   */
  private static ApplicationInfo platformApplicationInfo() {
    ApplicationInfo ai = new ApplicationInfo();
    ai.packageName = "android";
    ai.uid = 1000;
    ai.sourceDir = "/system/framework/framework-res.apk";
    ai.publicSourceDir = ai.sourceDir;
    ai.processName = "system";
    ai.flags = 0x1 | 0x8;  // FLAG_SYSTEM | FLAG_PERSISTENT
    ai.targetSdkVersion = 37;
    return ai;
  }

  @Override
  public ApplicationInfo getApplicationInfo(String packageName, long flags, int userId) {
    if ("android".equals(packageName)) return platformApplicationInfo();
    PackageParser.Package p = anyPackage(packageName);
    if (p == null) return null;
    return PackageParser.generateApplicationInfo(p, (int) flags, FrameworkPackageUserState.DEFAULT, userId);
  }

  @Override
  public PackageInfo getPackageInfo(String packageName, long flags, int userId) {
    PackageParser.Package p = anyPackage(packageName);
    if (p == null) return null;
    if ((flags & (GET_SIGNATURES | GET_SIGNING_CERTIFICATES)) != 0) ensureCertificates(p);
    // ComputerEngine.updateFlags: a caller without an opinion on direct boot sees, in an unlocked
    // user, the components that support it and the others. Without these flags none matches.
    if ((flags & (MATCH_DIRECT_BOOT_AWARE | MATCH_DIRECT_BOOT_UNAWARE)) == 0) {
      flags |= MATCH_DIRECT_BOOT_AWARE | MATCH_DIRECT_BOOT_UNAWARE;
    }
    long[] times = installTimes(p);
    PackageInfo info = PackageParser.generatePackageInfo(p, null, (int) (flags | MATCH_DISABLED_COMPONENTS), times[0],
        times[1], Collections.emptySet(), FrameworkPackageUserState.DEFAULT, userId);
    if (info == null) return null;
    info.activities = enabledOf(info.activities, flags);
    info.receivers = enabledOf(info.receivers, flags);
    info.services = enabledOf(info.services, flags);
    info.providers = enabledOf(info.providers, flags);
    return info;
  }

  /** The components the caller sees (PackageUserStateUtils.isMatch); null when none, as PackageInfoUtils gives. */
  private <T extends android.content.pm.ComponentInfo> T[] enabledOf(T[] all, long flags) {
    if (all == null) return null;
    List<T> seen = new ArrayList<>();
    for (T c : all) if (isEnabled(c, c.name, flags)) seen.add(c);
    return seen.isEmpty() ? null : seen.toArray(java.util.Arrays.copyOf(all, seen.size()));
  }

  // --- Enabled state (PackageManagerService.setEnabledSettings, PackageUserStateUtils.isEnabled) ---

  /** PackageManager.COMPONENT_ENABLED_STATE_*. */
  private static final int STATE_DEFAULT = 0, STATE_ENABLED = 1, STATE_DISABLED = 2, STATE_DISABLED_USER = 3,
      STATE_DISABLED_UNTIL_USED = 4;
  /** PackageManager.MATCH_DIRECT_BOOT_UNAWARE, MATCH_DIRECT_BOOT_AWARE. */
  private static final long MATCH_DIRECT_BOOT_UNAWARE = 0x40000, MATCH_DIRECT_BOOT_AWARE = 0x80000;
  /** PackageManager.MATCH_DISABLED_COMPONENTS, MATCH_DISABLED_UNTIL_USED_COMPONENTS. */
  private static final long MATCH_DISABLED_COMPONENTS = 0x200, MATCH_DISABLED_UNTIL_USED_COMPONENTS = 0x8000;
  /**
   * The states set by setComponentEnabledSetting, by "package/class", and by
   * setApplicationEnabledSetting, by package. They outlive the process, as in Android's
   * package-restrictions.xml: GmsCore enables its screens once, when a module is new, and counts on
   * finding them so ever after. A line of the file is a key, a tabulation and the state; "!" and a package is one that is not to
   * be uninstalled.
   */
  private final java.util.Map<String, Integer> componentStates = new java.util.TreeMap<>();
  private final java.util.Map<String, Integer> applicationStates = new java.util.TreeMap<>();
  private static final File RESTRICTIONS = new File("/data/system/package-restrictions.list");

  {
    try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(RESTRICTIONS))) {
      for (String line; (line = r.readLine()) != null; ) {
        int tab = line.indexOf('\t');
        if (tab < 0) continue;
        String key = line.substring(0, tab);
        if (key.startsWith("!")) {
          blockedUninstalls.add(key.substring(1));
          continue;
        }
        (key.indexOf('/') < 0 ? applicationStates : componentStates).put(key, Integer.parseInt(line.substring(tab + 1)));
      }
    } catch (java.io.FileNotFoundException e) {
      // Nothing was ever set.
    } catch (java.io.IOException | NumberFormatException e) {
      System.err.println("W/PackageManager: [AnyAndroid] " + RESTRICTIONS + " : " + e);
    }
  }

  private void writeRestrictions() {
    File next = new File(RESTRICTIONS.getPath() + ".new");
    try (java.io.FileWriter w = new java.io.FileWriter(next)) {
      for (java.util.Map<String, Integer> states : java.util.Arrays.asList(applicationStates, componentStates)) {
        for (java.util.Map.Entry<String, Integer> e : states.entrySet()) w.write(e.getKey() + "\t" + e.getValue() + "\n");
      }
      for (String name : blockedUninstalls) w.write("!" + name + "\t1\n");
    } catch (java.io.IOException e) {
      return;  // no /data/system: the states stay in memory
    }
    if (!next.renameTo(RESTRICTIONS)) System.err.println("W/PackageManager: [AnyAndroid] " + RESTRICTIONS + " non écrit");
  }

  /** Those of a package that leaves. */
  private void forgetStates(String name) {
    boolean had = applicationStates.remove(name) != null;
    had |= componentStates.keySet().removeIf(key -> key.startsWith(name + "/"));
    if (had) writeRestrictions();
  }

  /** A new state, DEFAULT being none; written when it changes something. */
  private synchronized void setState(java.util.Map<String, Integer> states, String key, int state) {
    Integer before = state == STATE_DEFAULT ? states.remove(key) : states.put(key, state);
    if (state != (before == null ? STATE_DEFAULT : before)) writeRestrictions();
  }

  /**
   * PackageUserStateUtils.isEnabled: an explicit state wins; by default the component follows
   * the application's state and its android:enabled.
   */
  private synchronized boolean isEnabled(android.content.pm.ComponentInfo info, String className, long flags) {
    // It answers "confirmed" when it finds no PIN of Android's: only Windows Hello may (apps/credential).
    if (info.packageName.equals("com.android.settings") && className.endsWith(".ConfirmDeviceCredentialActivity")) return false;
    if ((flags & MATCH_DISABLED_COMPONENTS) != 0) return true;
    // First the package, as its state and its manifest have it: a disabled one has no component, whatever their states.
    int applicationState = applicationStates.getOrDefault(info.packageName, STATE_DEFAULT);
    if (applicationState == STATE_DISABLED || applicationState == STATE_DISABLED_USER) return false;
    if (applicationState == STATE_DISABLED_UNTIL_USED && (flags & MATCH_DISABLED_UNTIL_USED_COMPONENTS) == 0) return false;
    if (applicationState != STATE_ENABLED && !(Boolean) Reflect.get(info.applicationInfo, "enabled")) return false;
    int state = componentStates.getOrDefault(info.packageName + "/" + className, STATE_DEFAULT);
    if (state == STATE_ENABLED) return true;
    if (state == STATE_DISABLED_UNTIL_USED) return (flags & MATCH_DISABLED_UNTIL_USED_COMPONENTS) != 0;
    return state == STATE_DEFAULT && (Boolean) Reflect.get(info, "enabled");
  }

  private <T extends android.content.pm.ComponentInfo> T visible(T info, String className, long flags) {
    return info != null && isEnabled(info, className, flags) ? info : null;
  }

  @Override
  public ActivityInfo getActivityInfo(ComponentName className, long flags, int userId) {
    if (className != null && className.getPackageName().equals("android") && className.getClassName().equals(RESOLVER)) {
      return resolverActivity();
    }
    // The application's components, or a system package's (its providers and services run here).
    PackageParser.Package owner = className == null ? null : anyPackage(className.getPackageName());
    if (owner == null) return null;
    PackageParser.Activity a = find(owner.activities, className);
    return a == null ? null : visible(PackageParser.generateActivityInfo(a, (int) flags, FrameworkPackageUserState.DEFAULT, userId),
        a.className, flags);
  }

  @Override
  public ActivityInfo getReceiverInfo(ComponentName className, long flags, int userId) {
    // The application's components, or a system package's (its providers and services run here).
    PackageParser.Package owner = className == null ? null : anyPackage(className.getPackageName());
    if (owner == null) return null;
    PackageParser.Activity a = find(owner.receivers, className);
    return a == null ? null : visible(PackageParser.generateActivityInfo(a, (int) flags, FrameworkPackageUserState.DEFAULT, userId),
        a.className, flags);
  }

  @Override
  public ServiceInfo getServiceInfo(ComponentName className, long flags, int userId) {
    // The application's components, or a system package's (its providers and services run here).
    PackageParser.Package owner = className == null ? null : anyPackage(className.getPackageName());
    if (owner == null) return null;
    PackageParser.Service s = find(owner.services, className);
    return s == null ? null : visible(PackageParser.generateServiceInfo(s, (int) flags, FrameworkPackageUserState.DEFAULT, userId),
        s.className, flags);
  }

  @Override
  public ProviderInfo getProviderInfo(ComponentName className, long flags, int userId) {
    // The application's components, or a system package's (its providers and services run here).
    PackageParser.Package owner = className == null ? null : anyPackage(className.getPackageName());
    if (owner == null) return null;
    PackageParser.Provider p = find(owner.providers, className);
    return p == null ? null : visible(PackageParser.generateProviderInfo(p, (int) flags, FrameworkPackageUserState.DEFAULT, userId),
        p.className, flags);
  }

  /** Whether the component exists in the package (any kind). */
  private boolean hasComponent(String packageName, String className) {
    PackageParser.Package p = anyPackage(packageName);
    if (p == null) return false;
    ComponentName cn = new ComponentName(p.packageName, className);
    return find(p.activities, cn) != null || find(p.receivers, cn) != null || find(p.services, cn) != null
        || find(p.providers, cn) != null;
  }

  /**
   * PackageManagerService.setEnabledSettings for one component: the application itself or a
   * holder of CHANGE_COMPONENT_ENABLED_STATE, an existing component, DEFAULT, ENABLED or
   * DISABLED only. Not done: the ACTION_PACKAGE_CHANGED broadcast.
   */
  public void setComponentEnabledSetting(ComponentName componentName, int newState, int flags, int userId,
      String callingPackage) {
    setState(componentStates, checkComponentState(componentName, newState), newState);
  }

  /** Several at once (PackageManager.ComponentEnabledSetting): all of them, or none if one is refused. */
  public void setComponentEnabledSettings(List settings, int userId, String callingPackage) {
    if (settings == null || settings.isEmpty()) throw new IllegalArgumentException("The list of enabled settings is empty");
    java.util.Map<String, Integer> states = new java.util.LinkedHashMap<>();
    for (Object setting : settings) {
      ComponentName name = (ComponentName) Reflect.call(setting, "getComponentName");
      int state = (Integer) Reflect.call(setting, "getEnabledState");
      if (states.put(checkComponentState(name, state), state) != null) {
        throw new IllegalArgumentException("The component " + name + " is duplicated");
      }
    }
    for (java.util.Map.Entry<String, Integer> e : states.entrySet()) setState(componentStates, e.getKey(), e.getValue());
  }

  /** What setEnabledSettings refuses; the component's key otherwise. */
  private String checkComponentState(ComponentName componentName, int newState) {
    if (newState != STATE_DEFAULT && newState != STATE_ENABLED && newState != STATE_DISABLED) {
      throw new IllegalArgumentException("Invalid new component state: " + newState);
    }
    String pkgName = componentName.getPackageName();
    enforceEnabledSettingCaller(pkgName);
    if (anyPackage(pkgName) == null) throw new IllegalArgumentException("Unknown package: " + pkgName);
    String className = componentName.getClassName();
    if (!hasComponent(pkgName, className)) {
      throw new IllegalArgumentException("Component class " + className + " does not exist in " + pkgName);
    }
    return pkgName + "/" + className;
  }

  /** setEnabledSettings for the application: any of the five states. */
  public void setApplicationEnabledSetting(String packageName, int newState, int flags, int userId,
      String callingPackage) {
    if (newState < STATE_DEFAULT || newState > STATE_DISABLED_UNTIL_USED) {
      throw new IllegalArgumentException("Invalid new component state: " + newState);
    }
    enforceEnabledSettingCaller(packageName);
    if (anyPackage(packageName) == null) throw new IllegalArgumentException("Unknown package: " + packageName);
    setState(applicationStates, packageName, newState);
  }

  private void enforceEnabledSettingCaller(String packageName) {
    int uid = android.os.Binder.getCallingUid();
    // The package's own uid (the application, or a system package whose code runs here).
    boolean own = packageName != null && getPackageUid(packageName, 0, 0) == uid;
    if (!own && uid != 1000 && checkUidPermission("android.permission.CHANGE_COMPONENT_ENABLED_STATE", uid)
        != PERMISSION_GRANTED) {
      throw new SecurityException("Attempt to change component state; pid=" + android.os.Binder.getCallingPid()
          + ", uid=" + uid + ", package=" + packageName);
    }
  }

  /**
   * ResolveIntentHelper.queryIntentContentProvidersInternal: the providers whose intent filters match, those of the packages the
   * caller sees (the file picker's places are the DocumentsProviders it finds).
   */
  public ParceledListSlice queryIntentContentProviders(Intent intent, String resolvedType, long flags, int userId) {
    List<ResolveInfo> out = new ArrayList<>();
    if (intent == null) return new ParceledListSlice<>(out);
    if (intent.getComponent() == null && intent.getSelector() != null) intent = intent.getSelector();
    ComponentName component = intent.getComponent();
    if (component != null) {
      ProviderInfo info = getProviderInfo(component, flags, userId);
      if (info != null) {
        ResolveInfo ri = new ResolveInfo();
        ri.providerInfo = info;
        out.add(ri);
      }
      return new ParceledListSlice<>(out);
    }
    String type = resolvedType != null ? resolvedType : intent.getType(), only = intent.getPackage();
    if (only != null) {
      PackageParser.Package owner = anyPackage(only);
      if (owner != null) matchProviders(owner, intent, type, flags, userId, out);
      return new ParceledListSlice<>(out);
    }
    matchProviders(pkg(), intent, type, flags, userId, out);
    for (String[] e : systemIndex()) {
      // A line without them is that of a package installed before they were kept: its manifest says.
      if (ours(e[0]) || (e.length > 6 && !java.util.Arrays.asList(e[6].split(";")).contains(intent.getAction()))) continue;
      PackageParser.Package owner = systemPackage(e[0]);
      if (owner != null && !isHidden(owner)) matchProviders(owner, intent, type, flags, userId, out);
    }
    return new ParceledListSlice<>(out);
  }

  private void matchProviders(PackageParser.Package owner, Intent intent, String type, long flags, int userId,
      List<ResolveInfo> out) {
    for (PackageParser.Provider p : owner.providers) {
      if (p.intents == null) continue;
      for (PackageParser.ProviderIntentInfo filter : p.intents) {
        int match = filter.match(
            intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(), "AnyAndroid");
        if (match < 0) continue;
        ProviderInfo info = visible(PackageParser.generateProviderInfo(p, (int) flags, FrameworkPackageUserState.DEFAULT,
            userId), p.className, flags);
        if (info == null) break;
        ResolveInfo ri = new ResolveInfo();
        ri.providerInfo = info;
        ri.filter = filter;
        ri.match = match;
        ri.priority = filter.getPriority();
        out.add(ri);
        break;
      }
    }
  }

  /**
   * The SDK sandbox package: PackageManagerService resolves it among the system packages
   * (SdkSandboxService); this device has none, so null as when the sandbox is absent.
   */
  public String getSdkSandboxPackageName() {
    return null;
  }

  /**
   * ComputerEngine.queryContentProviders: the application's providers running in the process
   * (all processes for null), carrying metaDataKey when one is given, unless disabled, sorted by
   * initOrder, highest first (ComponentResolver's mProviderInitOrderSorter). ActivityManagerService asks for
   * them to install the process's providers when it binds the application.
   */
  @Override
  public ParceledListSlice queryContentProviders(String processName, int uid, long flags, String metaDataKey) {
    List<ProviderInfo> out = new ArrayList<>();
    for (PackageParser.Package owner : packagesOfUid(uid)) addProviders(owner, processName, flags, metaDataKey, out);
    out.sort((a, b) -> Integer.compare(b.initOrder, a.initOrder));
    return new ParceledListSlice<>(out);
  }

  /**
   * The packages running with `uid`: the application's, or (ADR-012) the image's packages with
   * that uid, parsed only for those.
   */
  private synchronized List<PackageParser.Package> packagesOfUid(int uid) {
    List<PackageParser.Package> out = new ArrayList<>();
    for (String name : namesOfUid(uid)) {
      // Of the system's shared users, only what was parsed: they have dozens of packages.
      PackageParser.Package p = ours(name) ? pkg() : uid % 100000 < 10000 ? systemPackages.get(name) : systemPackage(name);
      if (p != null) out.add(p);
    }
    return out;
  }

  private void addProviders(PackageParser.Package owner, String processName, long flags, String metaDataKey,
      List<ProviderInfo> out) {
    for (PackageParser.Provider p : owner.providers) {
      ProviderInfo info = visible(PackageParser.generateProviderInfo(p, (int) flags, FrameworkPackageUserState.DEFAULT, 0),
          p.className, flags);
      if (info == null) continue;
      if (processName != null && !processName.equals(info.processName)) continue;
      if (metaDataKey != null && (info.metaData == null || !info.metaData.containsKey(metaDataKey))) continue;
      out.add(info);
    }
  }

  /** Activities of the application matching the intent: by component, else by intent filter. */
  private List<ResolveInfo> activitiesFor(Intent intent, String resolvedType, long flags, int userId) {
    return componentsFor(intent, resolvedType, flags, userId, false);
  }

  /** The activities, or the receivers, of the application matching the intent. */
  private List<ResolveInfo> componentsFor(Intent intent, String resolvedType, long flags, int userId, boolean receivers) {
    List<ResolveInfo> out = new ArrayList<>();
    if (intent == null) return out;
    ComponentName component = intent.getComponent();
    if (component != null) {
      ActivityInfo info = receivers ? getReceiverInfo(component, flags, userId) : getActivityInfo(component, flags, userId);
      if (info != null) {
        ResolveInfo ri = new ResolveInfo();
        ri.activityInfo = info;
        out.add(ri);
      }
      return out;
    }
    String type = resolvedType != null ? resolvedType : intent.getType();
    if (intent.getPackage() == null || ours(intent.getPackage())) matchComponents(pkg(), intent, type, flags, userId, receivers, false, out);
    // A broadcast for one system package (Intent.setPackage): its manifest receivers, those another
    // uid may reach exported only (ComputerEngine.queryIntentReceiversInternal for the package).
    // Implicit broadcasts reach the application's own only here: those exempted from the
    // background limits (BOOT_COMPLETED…) would start a process for each of the image's packages.
    if (receivers && intent.getPackage() != null && !ours(intent.getPackage())) {
      PackageParser.Package p = visiblePackage(intent.getPackage());
      if (p != null) {
        int caller = android.os.Binder.getCallingUid() % 100000;
        boolean exportedOnly = caller != p.applicationInfo.uid % 100000 && caller != 1000 && caller != 0;
        matchComponents(p, intent, type, flags, userId, true, exportedOnly, out);
      }
    }
    // Then the exported activities of the system's packages that declare the action
    // (ComputerEngine.queryIntentActivitiesInternal over every package): they run in this process
    // (ActivityService.preparePackage), as their providers do.
    String action = intent.getAction();
    if (!receivers && action != null) {
      String[][] index = systemIndex();
      for (String[] e : index) {
        if (e.length < 4 || e[3].isEmpty() || ours(e[0])) continue;
        if (intent.getPackage() != null && !intent.getPackage().equals(e[0])) continue;
        if (!java.util.Arrays.asList(e[3].split(";")).contains(action)) continue;
        PackageParser.Package p = visiblePackage(e[0]);
        if (p == null) continue;
        // ComputerEngine: another uid sees only the exported activities; the package itself (GmsCore
        // resolving its own PRE_ADD_ACCOUNT) and the system see them all.
        int caller = android.os.Binder.getCallingUid() % 100000;
        boolean exportedOnly = caller != p.applicationInfo.uid % 100000 && caller != 1000 && caller != 0;
        matchComponents(p, intent, type, flags, userId, false, exportedOnly, out);
      }
    }
    if (!receivers) out.sort(RESOLVE_PRIORITY_SORTER);
    return out;
  }

  /** ComponentResolver.RESOLVE_PRIORITY_SORTER, for activities. */
  private static final Comparator<ResolveInfo> RESOLVE_PRIORITY_SORTER = Comparator.<ResolveInfo>comparingInt(r -> -r.priority)
      .thenComparingInt(r -> -r.preferredOrder).thenComparing(r -> !r.isDefault).thenComparingInt(r -> -r.match)
      .thenComparing(r -> !r.system).thenComparing(r -> r.activityInfo.packageName);

  /**
   * ComponentResolver.adjustPriority: only a privileged application has activities of a high priority. Not done: a privileged
   * one has none for the protected actions.
   */
  private static int activityPriority(ActivityInfo info, int priority) {
    boolean privileged = "android".equals(info.packageName)
        || ((Integer) Reflect.get(info.applicationInfo, "privateFlags") & PRIVATE_FLAG_PRIVILEGED) != 0;
    return priority > 0 && !privileged ? 0 : priority;
  }

  /**
   * resolveService (ComputerEngine.resolveServiceInternal): the first service queryIntentServices
   * finds, null when none matches.
   */
  public ResolveInfo resolveService(Intent intent, String resolvedType, long flags, int userId) {
    List<?> found = queryIntentServices(intent, resolvedType, flags, userId).getList();
    return found.isEmpty() ? null : (ResolveInfo) found.get(0);
  }

  /**
   * queryIntentServices: the service of an explicit intent, else those of the package the intent names, or of the
   * application, then the exported ones of the applications installed at run time and of the host's, which the caller
   * sees. Not done: those of the image's packages for an intent without a package.
   */
  public ParceledListSlice queryIntentServices(Intent intent, String resolvedType, long flags, int userId) {
    List<ResolveInfo> out = new ArrayList<>();
    if (intent == null) return new ParceledListSlice<>(out);
    ComponentName component = intent.getComponent();
    if (component != null) {
      ServiceInfo info = getServiceInfo(component, flags, userId);
      if (info != null) {
        ResolveInfo ri = new ResolveInfo();
        ri.serviceInfo = info;
        out.add(ri);
      }
      return new ParceledListSlice<>(out);
    }
    String type = resolvedType != null ? resolvedType : intent.getType();
    if (intent.getPackage() == null || ours(intent.getPackage())) matchServices(pkg(), intent, type, flags, userId, false, out);
    if (intent.getPackage() != null && !ours(intent.getPackage())) {
      PackageParser.Package p = visiblePackage(intent.getPackage());
      if (p != null) matchServices(p, intent, type, flags, userId, true, out);
    }
    if (intent.getPackage() == null && intent.getAction() != null && aa.host.Processes.enabled()) {
      String[][] index = systemIndex();
      for (int i = 0; i < index.length; i++) {
        String[] e = index[i];
        if (ours(e[0]) || !(hostApp(i) != null || e[1].startsWith("/data/app/")) || e.length < 5) continue;
        if (!java.util.Arrays.asList(e[4].split(";")).contains(intent.getAction())) continue;
        PackageParser.Package p = systemPackage(e[0]);
        if (p != null && !isHidden(p)) matchServices(p, intent, type, flags, userId, true, out);
      }
    }
    return new ParceledListSlice<>(out);
  }

  private void matchServices(PackageParser.Package owner, Intent intent, String type, long flags, int userId,
      boolean exportedOnly, List<ResolveInfo> out) {
    for (PackageParser.Service s : owner.services) {
      if (s.intents == null || (exportedOnly && !s.info.exported)) continue;
      for (PackageParser.ServiceIntentInfo filter : s.intents) {
        int match = filter.match(intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(), "AnyAndroid");
        if (match < 0) continue;
        ServiceInfo info = visible(PackageParser.generateServiceInfo(s, (int) flags, FrameworkPackageUserState.DEFAULT, userId),
            s.className, flags);
        if (info == null) break;
        ResolveInfo ri = new ResolveInfo();
        ri.serviceInfo = info;
        ri.filter = filter;
        ri.match = match;
        ri.priority = filter.getPriority();
        out.add(ri);
        break;
      }
    }
  }

  /** The components of `owner` matching the intent (exported ones only when `exportedOnly`). */
  private void matchComponents(PackageParser.Package owner, Intent intent, String type, long flags, int userId,
      boolean receivers, boolean exportedOnly, List<ResolveInfo> out) {
    for (PackageParser.Activity a : receivers ? owner.receivers : owner.activities) {
      if (a.intents == null) continue;
      if (exportedOnly && !a.info.exported) continue;
      for (PackageParser.ActivityIntentInfo filter : a.intents) {
        int match = filter.match(
            intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(), "AnyAndroid");
        if (match < 0) continue;
        if (!receivers && (flags & MATCH_DEFAULT_ONLY) != 0 && !filter.hasDefault) continue;
        ActivityInfo info = visible(PackageParser.generateActivityInfo(a, (int) flags,
            FrameworkPackageUserState.DEFAULT, userId), a.className, flags);
        if (info == null) break;
        // ActivityIntentResolver.newResult.
        ResolveInfo ri = new ResolveInfo(filter.hasCategory("android.intent.category.BROWSABLE"));
        ri.activityInfo = info;
        ri.filter = filter;
        ri.match = match;
        ri.priority = receivers ? filter.getPriority() : activityPriority(info, filter.getPriority());
        ri.isDefault = filter.hasDefault;
        ri.handleAllWebDataURI = filter.handleAllWebDataURI();
        ri.labelRes = filter.labelRes;
        ri.nonLocalizedLabel = filter.nonLocalizedLabel;
        ri.icon = ri.iconResourceId = filter.icon;
        ri.system = (info.applicationInfo.flags & FLAG_SYSTEM) != 0;
        ri.userHandle = UserHandle.of(userId);
        out.add(ri);
        break;
      }
    }
  }

  /** ComponentResolver.queryReceivers: the matching receivers, highest priority first. */
  @Override
  public ParceledListSlice queryIntentReceivers(Intent intent, String resolvedType, long flags, int userId) {
    List<ResolveInfo> found = componentsFor(intent, resolvedType, flags, userId, true);
    found.sort((a, b) -> Integer.compare(b.priority, a.priority));
    return new ParceledListSlice<>(found);
  }

  private java.util.Set<String> protectedBroadcasts;
  /** XmlPullParser.END_DOCUMENT, START_TAG. */
  private static final int END_DOCUMENT = 1;
  private static final int START_TAG = 2;

  /**
   * The &lt;protected-broadcast&gt; actions, which only the system may send: those of the
   * platform's manifest (/system/framework/framework-res.apk), as PackageManagerService
   * collects them from the system packages.
   */
  @Override
  public synchronized boolean isProtectedBroadcast(String actionName) {
    if (protectedBroadcasts == null) {
      // The <protected-broadcast> elements of the manifest, read as ParsingPackageUtils reads
      // them (the legacy PackageParser refuses the platform's permissions).
      java.util.Set<String> set = new java.util.HashSet<>();
      Object assets = Reflect.callStatic(Reflect.type("android.content.res.ApkAssets"), "loadFromPath",
          "/system/framework/framework-res.apk");
      try {
        org.xmlpull.v1.XmlPullParser parser =
            (org.xmlpull.v1.XmlPullParser) Reflect.call(assets, "openXml", "AndroidManifest.xml");
        for (int event = parser.next(); event != END_DOCUMENT; event = parser.next()) {
          if (event == START_TAG && "protected-broadcast".equals(parser.getName())) {
            String name = parser.getAttributeValue("http://schemas.android.com/apk/res/android", "name");
            if (name != null) set.add(name);
          }
        }
      } catch (org.xmlpull.v1.XmlPullParserException | java.io.IOException e) {
        throw new IllegalStateException("[AnyAndroid] manifeste de framework-res illisible", e);
      } finally {
        Reflect.call(assets, "close");
      }
      protectedBroadcasts = set;
    }
    return actionName != null && protectedBroadcasts.contains(actionName);
  }

  @Override
  public ResolveInfo resolveIntent(Intent intent, String resolvedType, long flags, int userId) {
    boolean mayBeFiltered = android.os.Binder.getCallingUid() % 100000 >= SystemServer.APP_UID;
    return chooseBestActivity(intent, resolvedType, flags, activitiesFor(intent, resolvedType, flags, userId), false,
        mayBeFiltered, userId);
  }

  // --- "Open with" (ResolveIntentHelper, PreferredActivityHelper) ---

  /** Intent.FLAG_ACTIVITY_REQUIRE_DEFAULT, FLAG_ACTIVITY_REQUIRE_NON_BROWSER. */
  private static final int FLAG_ACTIVITY_REQUIRE_DEFAULT = 0x200, FLAG_ACTIVITY_REQUIRE_NON_BROWSER = 0x400;
  /** The platform's activity that asks the user which one to open. */
  static final String RESOLVER = "com.android.internal.app.ResolverActivity";

  private final PreferredActivities preferred = new PreferredActivities(this);

  /**
   * chooseBestActivity: one activity above the others is taken, then the one the user chose for good; else
   * ResolverActivity asks. A web link whose domain an application declares without proof is asked about too: no
   * application is approved here, as domain verification is not done (Android would then open the browser).
   */
  private ResolveInfo chooseBestActivity(Intent intent, String resolvedType, long flags, List<ResolveInfo> query,
      boolean nonResolverOnly, boolean mayBeFiltered, int userId) {
    if (query.size() <= 1) return query.isEmpty() ? null : query.get(0);
    ResolveInfo r0 = query.get(0), r1 = query.get(1);
    if (r0.priority != r1.priority || r0.preferredOrder != r1.preferredOrder || r0.isDefault != r1.isDefault) return r0;
    String type = resolvedType != null ? resolvedType : intent.getType();
    ResolveInfo ri = preferred.find(intent, type, (flags & MATCH_DEFAULT_ONLY) != 0, query, true, false, mayBeFiltered);
    if (ri != null) return ri;
    if (nonResolverOnly) return null;
    boolean browsers = true, samePackage = intent.getPackage() != null;
    for (ResolveInfo r : query) {
      browsers &= r.handleAllWebDataURI;
      samePackage &= r.activityInfo.packageName.equals(intent.getPackage());
    }
    ri = new ResolveInfo();
    ri.activityInfo = resolverActivity();
    ri.handleAllWebDataURI = browsers;
    ri.activityInfo.labelRes =
        (Integer) Reflect.callStatic(Reflect.type(RESOLVER), "getLabelRes", intent.getAction());
    ri.userHandle = UserHandle.of(userId);
    if (samePackage) {
      ApplicationInfo app = r0.activityInfo.applicationInfo;
      Reflect.set(ri, "resolvePackageName", intent.getPackage());
      ri.icon = ri.iconResourceId = app.icon;
      ri.labelRes = app.labelRes;
    }
    ri.activityInfo.metaData = new android.os.Bundle();
    ri.activityInfo.metaData.putBoolean("android.dock_home", true);
    return ri;
  }

  /** mResolveActivity (PackageManagerService.setPlatformPackage): it is in no manifest. */
  private static ActivityInfo resolverActivity() {
    ActivityInfo a = new ActivityInfo();
    a.applicationInfo = platformApplicationInfo();
    a.name = RESOLVER;
    a.packageName = "android";
    a.processName = "system:ui";
    // FLAG_EXCLUDE_FROM_RECENTS, _RELINQUISH_TASK_IDENTITY, _CAN_DISPLAY_ON_REMOTE_DEVICES, _HARDWARE_ACCELERATED.
    a.flags = 0x20 | 0x1000 | 0x10000 | 0x200;
    Reflect.set(a, "documentLaunchMode", 3);  // DOCUMENT_LAUNCH_NEVER
    Reflect.set(a, "theme", Reflect.getStatic(Reflect.type("android.R$style"), "Theme_Material_Dialog_Alert"));
    a.exported = true;
    Reflect.set(a, "enabled", true);
    Reflect.set(a, "resizeMode", 2);  // RESIZE_MODE_RESIZEABLE
    // CONFIG_KEYBOARD, _KEYBOARD_HIDDEN, _ORIENTATION, _SCREEN_LAYOUT, _SCREEN_SIZE, _SMALLEST_SCREEN_SIZE.
    Reflect.set(a, "configChanges", 0x10 | 0x20 | 0x80 | 0x100 | 0x400 | 0x800);
    return a;
  }

  private void enforceSetPreferred(String what) {
    int uid = android.os.Binder.getCallingUid();
    if (uid % 100000 != 0 && uid % 100000 != 1000
        && checkUidPermission("android.permission.SET_PREFERRED_APPLICATIONS", uid) != 0) {
      throw new SecurityException(what + ": uid " + uid + " does not have android.permission.SET_PREFERRED_APPLICATIONS");
    }
  }

  /** BroadcastHelper.sendPreferredActivityChangedBroadcast. */
  private static void tellPreferredChanged() {
    ActivityService am = PackageInstallerService.activity;
    if (am == null) return;
    Intent changed = new Intent("android.intent.action.ACTION_PREFERRED_ACTIVITY_CHANGED");
    changed.putExtra("android.intent.extra.user_handle", 0);
    changed.addFlags(0x20000000);  // FLAG_RECEIVER_REPLACE_PENDING
    am.sendSystemBroadcast(changed);
  }

  public void addPreferredActivity(IntentFilter filter, int match, ComponentName[] set, ComponentName activity, int userId,
      boolean removeExisting) {
    enforceSetPreferred("addPreferredActivity");
    preferred.add(filter, match, set, activity, true, removeExisting);
    tellPreferredChanged();
  }

  public void replacePreferredActivity(IntentFilter filter, int match, ComponentName[] set, ComponentName activity, int userId) {
    if (filter.countActions() != 1) {
      throw new IllegalArgumentException("replacePreferredActivity expects filter to have only 1 action.");
    }
    if (count(filter, "Authorities") != 0 || count(filter, "Paths") != 0 || count(filter, "Schemes") > 1 || count(filter, "Types") != 0) {
      throw new IllegalArgumentException("replacePreferredActivity expects filter to have no data authorities, paths, or types;"
          + " and at most one scheme.");
    }
    enforceSetPreferred("replacePreferredActivity");
    if (!preferred.removeToReplace(filter, match, set, activity)) return;
    preferred.add(filter, match, set, activity, true, false);
    tellPreferredChanged();
  }

  private static int count(IntentFilter filter, String data) {
    return (Integer) Reflect.call(filter, "countData" + data);
  }

  public void clearPackagePreferredActivities(String packageName) {
    int uid = android.os.Binder.getCallingUid();
    if (!java.util.Arrays.asList(namesOfUid(uid)).contains(packageName)) enforceSetPreferred("clearPackagePreferredActivities");
    if (preferred.clear(packageName)) tellPreferredChanged();
  }

  public int getPreferredActivities(List outFilters, List outActivities, String packageName) {
    int uid = android.os.Binder.getCallingUid();
    return preferred.list(outFilters, outActivities, packageName, owner -> uidSees(uid, owner));
  }

  public ResolveInfo getLastChosenActivity(Intent intent, String resolvedType, int flags) {
    boolean mayBeFiltered = android.os.Binder.getCallingUid() % 100000 >= SystemServer.APP_UID;
    return preferred.find(intent, resolvedType, (flags & MATCH_DEFAULT_ONLY) != 0, activitiesFor(intent, resolvedType, flags, 0),
        false, false, mayBeFiltered);
  }

  public void setLastChosenActivity(Intent intent, String resolvedType, int flags, IntentFilter filter, int match,
      ComponentName activity) {
    enforceSetPreferred("setLastChosenActivity");
    intent.setComponent(null);
    boolean mayBeFiltered = android.os.Binder.getCallingUid() % 100000 >= SystemServer.APP_UID;
    preferred.find(intent, resolvedType, (flags & MATCH_DEFAULT_ONLY) != 0, activitiesFor(intent, resolvedType, flags, 0), false,
        true, mayBeFiltered);
    preferred.add(filter, match, null, activity, false, false);
    tellPreferredChanged();
  }

  /**
   * The activity `intent` starts (ComputerEngine.resolveIntentInternal, resolveForStart): an application also starts those of
   * a package it does not see, if they are exported. `caller`: on whose behalf.
   */
  ActivityInfo activityToStart(Intent intent, String resolvedType, int caller) {
    long identity = android.os.Binder.clearCallingIdentity();
    try {
      if (intent.getComponent() != null) return getActivityInfo(intent.getComponent(), 0, 0);
      List<ResolveInfo> query = new ArrayList<>();
      for (ResolveInfo ri : activitiesFor(intent, resolvedType, MATCH_DEFAULT_ONLY, 0)) {
        ActivityInfo a = ri.activityInfo;
        if (a.exported || ours(a.packageName) || a.applicationInfo.uid == caller || caller % 100000 < 10000) query.add(ri);
      }
      int flags = intent.getFlags();
      ResolveInfo best = chooseBestActivity(intent, resolvedType, MATCH_DEFAULT_ONLY, query,
          (flags & FLAG_ACTIVITY_REQUIRE_DEFAULT) != 0, false, 0);
      if (best != null && best.handleAllWebDataURI && (flags & FLAG_ACTIVITY_REQUIRE_NON_BROWSER) != 0
          && (Boolean) Reflect.call(intent, "isWebIntent")) {
        return null;
      }
      return best == null ? null : best.activityInfo;
    } finally {
      android.os.Binder.restoreCallingIdentity(identity);
    }
  }

  @Override
  public ParceledListSlice queryIntentActivities(Intent intent, String resolvedType, long flags, int userId) {
    return new ParceledListSlice<>(activitiesFor(intent, resolvedType, flags, userId));
  }

  @Override
  public PackageInfoList getInstalledPackages(long flags, int userId) {
    List<PackageInfo> list = new ArrayList<>();
    list.add(getPackageInfo(pkg().packageName, flags, userId));
    return new PackageInfoList(list);
  }

  // --- Mainline modules (ModuleInfoProvider of PackageManagerService) ---

  /** MODULE_METADATA_KEY, PackageManager.MATCH_ALL, PackageManager.MODULE_APEX_NAME. */
  private static final String MODULE_METADATA_KEY = "android.content.pm.MODULE_METADATA";
  private static final int MATCH_ALL = 0x00020000, MODULE_APEX_NAME = 0x1;
  /** XmlPullParser.END_DOCUMENT, START_TAG. */
  private static final int XML_END_DOCUMENT = 1, XML_START_TAG = 2;
  /** The modules by package name, in the metadata's order; null until loaded. */
  private java.util.LinkedHashMap<String, android.content.pm.ModuleInfo> modules;

  /**
   * ModuleInfoProvider.systemReady and loadModuleMetadata: the package named by
   * config_defaultModuleMetadataProvider (com.android.modulemetadata) points by its meta-data
   * MODULE_METADATA to an XML of its resources, &lt;module-metadata&gt; with a &lt;module&gt; per
   * mainline module: its name (a string of that package), packageName, isHidden. An unexpected
   * element or a parse error leaves no module, as AOSP does. AOSP's image declares none (an empty
   * &lt;module-metadata/&gt;); the apex name of a module (ApexManager) is not known here (null).
   */
  private synchronized java.util.LinkedHashMap<String, android.content.pm.ModuleInfo> modules() {
    if (modules != null) return modules;
    modules = new java.util.LinkedHashMap<>();
    Object system = Reflect.callStatic(Reflect.type("android.content.res.Resources"), "getSystem");
    int id = (Integer) Reflect.call(system, "getIdentifier", "config_defaultModuleMetadataProvider", "string", "android");
    String provider = id == 0 ? null : (String) Reflect.call(system, "getString", id);
    if (provider == null || provider.isEmpty()) {
      System.err.println("W/ModuleInfoProvider: No configured module metadata provider.");
      return modules;
    }
    Object res;
    int xml;
    try {
      ApplicationInfo ai = getApplicationInfo(provider, 0x80 /* GET_META_DATA */, 0);
      if (ai == null) throw new IllegalArgumentException(provider + " absent");
      xml = ai.metaData == null ? 0 : ai.metaData.getInt(MODULE_METADATA_KEY);
      Object pm = Reflect.call(android.app.ActivityThread.currentSystemContext(), "getPackageManager");
      res = pm.getClass().getMethod("getResourcesForApplication", String.class).invoke(pm, provider);
    } catch (ReflectiveOperationException | RuntimeException e) {
      System.err.println("W/ModuleInfoProvider: Unable to discover metadata package: " + provider + " " + e);
      return modules;
    }
    org.xmlpull.v1.XmlPullParser parser = (org.xmlpull.v1.XmlPullParser) Reflect.call(res, "getXml", xml);
    try {
      int event = parser.next();
      while (event != XML_START_TAG && event != XML_END_DOCUMENT) {
        event = parser.next();
      }
      if (!"module-metadata".equals(parser.getName())) {  // XmlUtils.beginDocument's error
        throw new IllegalStateException("Unexpected start tag: found " + parser.getName() + ", expected module-metadata");
      }
      for (;;) {
        event = parser.next();
        while (event != XML_START_TAG && event != XML_END_DOCUMENT) {
          event = parser.next();
        }
        if (event == XML_END_DOCUMENT) break;
        if (!"module".equals(parser.getName())) {
          System.err.println("W/ModuleInfoProvider: Unexpected metadata element: " + parser.getName());
          modules.clear();
          break;
        }
        CharSequence name = (CharSequence) Reflect.call(res, "getText",
            Integer.parseInt(parser.getAttributeValue(null, "name").substring(1)));
        String packageName = parser.getAttributeValue(null, "packageName");
        boolean hidden = Boolean.parseBoolean(parser.getAttributeValue(null, "isHidden"));
        android.content.pm.ModuleInfo mi =
            (android.content.pm.ModuleInfo) Reflect.newInstance(Reflect.type("android.content.pm.ModuleInfo"));
        Reflect.call(mi, "setHidden", hidden);
        Reflect.call(mi, "setPackageName", packageName);
        Reflect.call(mi, "setName", name);
        modules.put(packageName, mi);
      }
    } catch (org.xmlpull.v1.XmlPullParserException | java.io.IOException | RuntimeException e) {
      System.err.println("W/ModuleInfoProvider: Error parsing module metadata " + e);
      modules.clear();
    }
    return modules;
  }

  /** getInstalledModules: every module with MATCH_ALL, otherwise those whose package is installed. */
  public List<android.content.pm.ModuleInfo> getInstalledModules(int flags) {
    List<android.content.pm.ModuleInfo> out = new ArrayList<>();
    for (java.util.Map.Entry<String, android.content.pm.ModuleInfo> m : modules().entrySet()) {
      if ((flags & MATCH_ALL) != 0 || anyPackage(m.getKey()) != null) out.add(m.getValue());
    }
    return out;
  }

  /** getModuleInfo: by package name (by apex name with MODULE_APEX_NAME, none known here). */
  public android.content.pm.ModuleInfo getModuleInfo(String name, int flags) {
    if ((flags & MODULE_APEX_NAME) != 0) return null;
    return modules().get(name);
  }

  private final PackageInstallerService installer = new PackageInstallerService(this);

  /** getPackageInstaller: the installer service (sessions, PackageInstallerService). */
  public android.content.pm.IPackageInstaller getPackageInstaller() {
    return installer;
  }

  /** The installed application if one of its activities' filters declares autoVerify. */
  java.util.List<String> autoVerifyPackages() {
    List<String> out = new ArrayList<>();
    PackageParser.Package p = pkg();
    for (PackageParser.Activity a : p.activities) {
      for (Object filter : a.intents) {
        if ((Boolean) Reflect.call(filter, "getAutoVerify")) {
          out.add(p.packageName);
          return out;
        }
      }
    }
    return out;
  }

  /** getSystemSharedLibraryNames: the libraries of the image's permission files. */
  public String[] getSystemSharedLibraryNames() {
    return SharedLibraries.names();
  }

  /**
   * ComputerEngine.getSharedLibraries. The packages that use each library are the ones the caller
   * sees: an ordinary application, only itself (package visibility).
   */
  @Override
  public ParceledListSlice getSharedLibraries(String packageName, long flags, int userId) {
    if (userId < 0) throw new IllegalArgumentException("userId must be >= 0");
    if (userId != 0) return null;
    int uid = android.os.Binder.getCallingUid();
    List<Object> all = SharedLibraries.all(packagesOfUid(uid));
    return all.isEmpty() ? null : new ParceledListSlice<>(all);
  }

  // --- Signatures (ComputerEngine.checkSignatures, PackageManagerServiceUtils) -----------------------

  /** PackageManager.SIGNATURE_*. */
  private static final int SIGNATURE_MATCH = 0, SIGNATURE_NEITHER_SIGNED = 1, SIGNATURE_FIRST_NOT_SIGNED = -1,
      SIGNATURE_SECOND_NOT_SIGNED = -2, SIGNATURE_NO_MATCH = -3, SIGNATURE_UNKNOWN_PACKAGE = -4;

  /** The platform's package, for its signature only. */
  private PackageParser.Package platform;

  /** The SigningDetails of a package, its certificates read; null for an unknown package. */
  private Object signingDetails(String packageName) {
    PackageParser.Package p;
    if ("android".equals(packageName)) {
      synchronized (this) {
        if (platform == null) {
          // Only its certificates: PackageParser refuses the manifest of framework-res.apk.
          Object o = Reflect.newInstance(Reflect.type("android.content.pm.PackageParser$Package"), "android");
          platform = (PackageParser.Package) o;
          platform.applicationInfo = platformApplicationInfo();
          Reflect.set(platform, "baseCodePath", platform.applicationInfo.sourceDir);
        }
        p = platform;
      }
    } else {
      p = anyPackage(packageName);
    }
    if (p == null) return null;
    ensureCertificates(p);
    return Reflect.get(p, "mSigningDetails");
  }

  /** compareSignatureArrays: the same set of certificates. */
  private static int compareSignatures(Object[] s1, Object[] s2) {
    if (s1 == null) return s2 == null ? SIGNATURE_NEITHER_SIGNED : SIGNATURE_FIRST_NOT_SIGNED;
    if (s2 == null) return SIGNATURE_SECOND_NOT_SIGNED;
    if (s1.length != s2.length) return SIGNATURE_NO_MATCH;
    return new java.util.HashSet<>(java.util.Arrays.asList(s1)).equals(new java.util.HashSet<>(java.util.Arrays.asList(s2)))
        ? SIGNATURE_MATCH : SIGNATURE_NO_MATCH;
  }

  /** AndroidPackage.isSignedWithPlatformKey, of the package of that uid. */
  boolean isSignedWithPlatformKey(int uid) {
    for (String name : namesOfUid(uid)) if (checkSignatures("android", name, 0) == 0 /* SIGNATURE_MATCH */) return true;
    return false;
  }

  /** mAppPredictionServicePackage: the package of config_defaultAppPredictionService, null when there is none. */
  public String getAppPredictionServicePackageName() {
    Object system = Reflect.callStatic(Reflect.type("android.content.res.Resources"), "getSystem");
    int id = (Integer) Reflect.call(system, "getIdentifier", "config_defaultAppPredictionService", "string", "android");
    String service = id == 0 ? null : (String) Reflect.call(system, "getString", id);
    ComponentName component = service == null || service.isEmpty() ? null : ComponentName.unflattenFromString(service);
    return component == null ? null : component.getPackageName();
  }

  /** getSignatures, or the oldest signer of a rotated key (checkSignaturesInternal's second try). */
  private static Object[] signatures(Object details, boolean oldest) {
    Object[] past = (Object[]) Reflect.get(details, "pastSigningCertificates");
    return oldest && past != null && past.length > 0 ? new Object[] {past[0]} : (Object[]) Reflect.get(details, "signatures");
  }

  @Override
  public int checkSignatures(String pkg1, String pkg2, int userId) {
    Object d1 = signingDetails(pkg1), d2 = signingDetails(pkg2);
    if (d1 == null || d2 == null) return SIGNATURE_UNKNOWN_PACKAGE;
    int result = compareSignatures(signatures(d1, false), signatures(d2, false));
    // With a rotated key, the callers expect the answer of before the rotation.
    return result == SIGNATURE_MATCH ? result : compareSignatures(signatures(d1, true), signatures(d2, true));
  }

  /**
   * getPropertyAsUser: a &lt;property&gt; of a package's manifest (or of one of its components).
   * PackageParser of this version keeps none, so none is found (PackageManager.getProperty then
   * throws NameNotFoundException, as for an undeclared property).
   */
  public android.content.pm.PackageManager.Property getPropertyAsUser(String propertyName, String packageName,
      String className, int userId) {
    return null;
  }

  /** The installed applications the application sees: itself (package visibility, as getInstalledPackages). */
  public ParceledListSlice<ApplicationInfo> getInstalledApplications(long flags, int userId) {
    List<ApplicationInfo> list = new ArrayList<>();
    list.add(getApplicationInfo(pkg().packageName, flags, userId));
    return new ParceledListSlice<>(list);
  }

  /** The package whose session installed this one, null for the others. */
  synchronized String installerOf(String packageName) {
    String written = installerLine(packageName);
    return "".equals(written) ? null : written;
  }

  /** InstallSource.mIsOrphaned: the package that installed it was uninstalled. */
  synchronized boolean isOrphaned(String packageName) {
    return "".equals(installerLine(packageName));
  }

  private String installerLine(String packageName) {
    if (!isInstalled(packageName)) return null;
    File f = installerFile(packageName);
    if (!f.isFile()) return null;
    try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
      return r.readLine();
    } catch (java.io.IOException e) {
      return null;
    }
  }

  private File installerFile(String packageName) {
    return new File(new File(systemIndex()[systemIndexOf(packageName)][1]).getParentFile(), INSTALLER_FILE);
  }

  /** removeInstallerPackageStatus: what the uninstalled package had installed has no installer any more. */
  synchronized void forgetInstaller(String gone) {
    for (String name : installedUids().keySet()) {
      if (!gone.equals(installerLine(name))) continue;
      try (java.io.FileWriter w = new java.io.FileWriter(installerFile(name))) {
        w.write("\n");
      } catch (java.io.IOException e) {
        System.err.println("W/PackageManager: [AnyAndroid] " + installerFile(name) + " non écrit : " + e);
      }
    }
  }

  /**
   * The installer of an application installed at run time. None for the launched application,
   * installed by AnyAndroid (as by adb), nor for the system packages, which come with the image. An
   * unknown package is refused, as PackageManagerService does.
   */
  public String getInstallerPackageName(String packageName) {
    if (!"android".equals(packageName) && anyPackage(packageName) == null) {
      throw new IllegalArgumentException("Unknown package: " + packageName);
    }
    return installerOf(packageName);
  }

  /** The install source of a package: that installer, which started the session too; null if unknown. */
  public android.content.pm.InstallSourceInfo getInstallSourceInfo(String packageName, int userId) {
    if (!"android".equals(packageName) && anyPackage(packageName) == null) return null;
    String installer = installerOf(packageName);
    return new android.content.pm.InstallSourceInfo(installer, null, null, installer);
  }

  @Override
  public int getPackageUid(String packageName, long flags, int userId) {
    return ours(packageName) ? SystemServer.APP_UID : isHidden(packageName) ? -1 : systemPackageUid(packageName);
  }

  @Override
  public String[] getPackagesForUid(int uid) {
    List<String> names = namesOfUid(uid);
    names.removeIf(this::isHidden);
    return names.isEmpty() ? null : names.toArray(new String[0]);
  }

  /** The package of the uid, or "shared user:uid" (SharedUserSetting). */
  @Override
  public synchronized String getNameForUid(int uid) {
    int appId = uid % 100000;
    List<String> names = namesOfUid(uid);
    if (names.isEmpty() || isHidden(names.get(0))) return null;
    String shared = appId == SystemServer.APP_UID ? launchedSharedUser()
        : appId >= FIRST_SYSTEM_PACKAGE_UID ? sharedUserAt(indexOfUid(appId)) : sharedUserOf(appId);
    return shared == null ? names.get(0) : shared + ":" + appId;
  }

  @Override
  public String[] getNamesForUids(int[] uids) {
    if (uids == null || uids.length == 0) return null;
    String[] names = new String[uids.length];
    for (int i = 0; i < uids.length; i++) {
      String name = getNameForUid(uids[i]);
      names[i] = name != null && name.endsWith(":" + uids[i] % 100000) ? "shared:" + name.substring(0, name.lastIndexOf(':')) : name;
    }
    return names;
  }

  /** The uid of a shared user with a package on the device, else -1. */
  @Override
  public synchronized int getUidForSharedUser(String sharedUserName) {
    if (sharedUserName == null) return -1;
    if (sharedUserName.equals(launchedSharedUser())) return SystemServer.APP_UID;
    int known = sharedUid(sharedUserName);
    if (known >= 0) return known;
    for (int i = 0; i < systemIndex().length; i++) if (!isGone(systemIndex()[i]) && isMember(i, sharedUserName)) return uidAt(i);
    return -1;
  }

  /**
   * The runtime permission state (user 0) and the test of a runtime permission (a dangerous one
   * of the registry), both PermissionService's.
   */
  private volatile RuntimePermissions runtimePermissions;
  private volatile java.util.function.Predicate<String> runtimePermission;

  void setRuntimePermissions(RuntimePermissions state, java.util.function.Predicate<String> isRuntime) {
    runtimePermissions = state;
    runtimePermission = isRuntime;
  }

  /** Build.VERSION_CODES.M: runtime permissions start denied for packages targeting it or later. */
  private static final int M = 23;

  /**
   * Whether the package's grant of a permission it requests is the user's choice (a runtime
   * permission, UidPermissionState): only for an application that is not part of the image,
   * targeting M or later. The image's packages keep what they request, as the default grants
   * (DefaultPermissionGrantPolicy, roles) give their runtime permissions to the system's own
   * applications; an application targeting an API below M has them granted at installation
   * (its review, FLAG_PERMISSION_REVIEW_REQUIRED, is not asked here).
   */
  boolean isUserControlled(PackageParser.Package p, String permName) {
    java.util.function.Predicate<String> runtime = runtimePermission;
    if (runtime == null || p == null || p.applicationInfo == null) return false;
    if ((p.applicationInfo.flags & FLAG_SYSTEM) != 0 || p.applicationInfo.targetSdkVersion < M) return false;
    return runtime.test(permName);
  }

  /** The parsed package of that name (the application's or one of the image's), whoever asks, or null. */
  PackageParser.Package parsedPackage(String packageName) {
    return ours(packageName) ? pkg() : systemPackage(packageName);
  }

  /**
   * Whether the package holds a permission it requests: an install-time one is granted, a
   * runtime one (isUserControlled) when the user granted it.
   */
  private boolean holds(PackageParser.Package p, String permName) {
    if (p.requestedPermissions == null || !p.requestedPermissions.contains(permName)) return false;
    if (!isUserControlled(p, permName)) return true;
    return runtimePermissions.isGranted(p.packageName, permName) || isGrantedByImplicit(p, permName);
  }

  /**
   * PermissionFlags.IMPLICIT_GRANTED (AppIdPermissionPolicy.evaluatePermissionState): a permission
   * the package has only by a split, one of whose sources is not a runtime permission (BLUETOOTH:
   * BLUETOOTH_SCAN), is granted without asking. Not done: APP_OP_REVOKED, the user refusing it in
   * the settings.
   */
  private boolean isGrantedByImplicit(PackageParser.Package p, String permName) {
    if (p.implicitPermissions == null || !p.implicitPermissions.contains(permName)) return false;
    for (String source : SplitPermissions.sources(permName)) if (!runtimePermission.test(source)) return true;
    return false;
  }

  /** Permissions the manifest requests are granted, a runtime one when the user granted it. */
  @Override
  public int checkPermission(String permName, String pkgName, int userId) {
    PackageParser.Package p = anyPackage(pkgName);
    if (p == null) return PERMISSION_DENIED;
    return holds(p, permName) ? PERMISSION_GRANTED : checkUidPermission(permName, p.applicationInfo.uid);
  }

  /**
   * The application's requested permissions are granted, its runtime ones when the user granted
   * them (checkPermission); a system package, run
   * here only for its providers, holds what it requests, as the platform grants its privileged
   * and signature permissions to the image's packages.
   */
  @Override
  public int checkUidPermission(String permName, int uid) {
    // A shared user holds what any of its packages holds (SharedUserSetting): ContactsProvider
    // requests MANAGE_USERS for android.uid.shared, which the Contacts application shares.
    for (PackageParser.Package p : packagesOfUid(uid)) {
      if (holds(p, permName)) return PERMISSION_GRANTED;
    }
    return PERMISSION_DENIED;
  }

  /**
   * getPermissionControllerPackageName: PackageManagerService.getRequiredPermissionControllerLPr,
   * the image's package with an activity for ACTION_MANAGE_PERMISSIONS that holds
   * GRANT_RUNTIME_PERMISSIONS (the permission module's PermissionController); found once.
   * PackageManagerService refuses to boot without exactly one; here the first one found is
   * kept, with a warning, and none gives null.
   */
  @Override
  public String getPermissionControllerPackageName() {
    String found = permissionController;
    if (found != null) return found;
    String[][] index = systemIndex();
    for (String[] e : index) {
      if (e.length < 4 || e[3].isEmpty() || ours(e[0]) || e[1].startsWith("/data/app/")) continue;
      if (!java.util.Arrays.asList(e[3].split(";")).contains("android.intent.action.MANAGE_PERMISSIONS")) continue;
      if (checkPermission("android.permission.GRANT_RUNTIME_PERMISSIONS", e[0], 0) != PERMISSION_GRANTED) continue;
      if (found != null) {
        System.err.println("W/PackageManager: [AnyAndroid] There must be exactly one permission controller; found ["
            + found + ", " + e[0] + "]");
        continue;
      }
      found = e[0];
    }
    if (found == null) {
      System.err.println("W/PackageManager: [AnyAndroid] There must be exactly one permission controller; found []");
      return null;
    }
    permissionController = found;
    return found;
  }

  private volatile String permissionController;

  @Override
  public boolean hasSystemFeature(String name, int version) {
    return SystemFeatures.has(name);
  }

  @Override
  public ParceledListSlice getSystemAvailableFeatures() {
    return new ParceledListSlice<>(SystemFeatures.list());
  }

  @Override
  public int getTargetSdkVersion(String packageName) {
    PackageParser.Package p = anyPackage(packageName);
    return p == null ? -1 : p.applicationInfo.targetSdkVersion;
  }

  @Override
  public boolean isPackageAvailable(String packageName, int userId) {
    return getPackageUid(packageName, 0, userId) != -1;
  }

  /**
   * getComponentEnabledSetting (Settings.getComponentEnabledSetting): the state set, DEFAULT
   * otherwise, even for a class the package does not declare (getCurrentEnabledStateLPr); only an
   * unknown package is refused ("Unknown component", IllegalArgumentException).
   */
  @Override
  public synchronized int getComponentEnabledSetting(ComponentName componentName, int userId) {
    if (componentName == null || anyPackage(componentName.getPackageName()) == null) {
      throw new IllegalArgumentException("Unknown component: " + componentName);
    }
    return componentStates.getOrDefault(componentName.getPackageName() + "/" + componentName.getClassName(), STATE_DEFAULT);
  }

  @Override
  public synchronized int getApplicationEnabledSetting(String packageName, int userId) {
    if (anyPackage(packageName) == null) throw new IllegalArgumentException("Unknown package: " + packageName);
    return applicationStates.getOrDefault(packageName, STATE_DEFAULT);
  }

  @Override
  public boolean isSafeMode() {
    return false;
  }

  @Override
  public boolean isInstantApp(String packageName, int userId) {
    return false;
  }
}
