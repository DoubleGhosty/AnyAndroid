package aa.host.services;

import android.os.Binder;
import java.io.File;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The "mount" service (StorageManagerService, android-17.0.0_r1), reduced to the volumes: one, the
 * user's primary shared storage, emulated on /data/media (/storage/emulated/0 in the sandbox),
 * always mounted, as VolumeInfo.buildStorageVolume describes it. No removable or adopted storage.
 * mkdirs makes the applications' directories in it (Android/data/&lt;package&gt;...).
 */
public final class StorageService extends android.os.storage.IStorageManager.Stub {
  /** KNOWN_APP_DIR_PATHS: the user (2) and the package (3) of an application's directory. */
  private static final Pattern KNOWN_APP_DIR_PATHS = Pattern.compile(
      "(?i)(^/storage/[^/]+/(?:([0-9]+)/)?Android/(?:data|media|obb|sandbox)/)([^/]+)(/.*)?");

  private final PackageService packages;
  private String cloudMediaProvider;

  public StorageService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  /**
   * mkdirs: a directory of the caller's own, which it cannot make itself where it does not exist
   * yet (Context.getExternalCacheDir, getExternalFilesDirs). vold's setupAppDir makes the path;
   * the sandbox has no owner, mode or project id to set. Not done: PROPERTY_NO_APP_DATA_STORAGE
   * (getPropertyAsUser).
   */
  public void mkdirs(String callingPkg, String appPath) {
    int uid = Binder.getCallingUid();
    if (packages.getPackageUid(callingPkg, 0, 0) != uid && !sharesUid(callingPkg, uid)) {
      throw new SecurityException("Package " + callingPkg + " does not belong to " + uid);  // AppOpsManager.checkPackage
    }
    File appFile;
    try {
      appFile = new File(appPath).getCanonicalFile();
    } catch (java.io.IOException e) {
      throw new IllegalStateException("Failed to resolve " + appPath + ": " + e);
    }
    Matcher matcher = KNOWN_APP_DIR_PATHS.matcher(appFile.getAbsolutePath() + "/");
    if (!matcher.matches()) {
      throw new SecurityException("Invalid mkdirs path: " + appFile + " is not a known app path.");
    }
    if (!matcher.group(3).equals(callingPkg)) {
      throw new SecurityException("Invalid mkdirs path: " + appFile + " does not contain calling package " + callingPkg);
    }
    if (matcher.group(2) != null && !matcher.group(2).equals("0")) {
      throw new SecurityException("Invalid mkdirs path: " + appFile + " does not match calling user id 0");
    }
    if (!appFile.mkdirs() && !appFile.isDirectory()) throw new IllegalStateException("Failed to prepare " + appFile + "/");
  }

  private boolean sharesUid(String packageName, int uid) {
    String[] names = packages.getPackagesForUid(uid);
    return names != null && java.util.Arrays.asList(names).contains(packageName);
  }

  /**
   * fixupAppDir: vold gives an application's directory its owner and project id again. The sandbox
   * has neither: the path is only checked.
   */
  public void fixupAppDir(String path) {
    Matcher matcher = KNOWN_APP_DIR_PATHS.matcher(path);
    if (!matcher.matches()) {
      System.err.println("E/StorageManagerService: Path " + path + " is not a valid application-specific directory");
    } else if (matcher.group(2) == null) {
      System.err.println("E/StorageManagerService: Asked to fixup an app dir without a userId: " + path);
    } else if (packages.getPackageUid(matcher.group(3), 0, 0) == -1) {
      System.err.println("E/StorageManagerService: Couldn't find package to fixup app dir " + path);
    }
  }

  /** registerListener, unregisterListener: the volumes never change state, there is nothing to tell. */
  public void registerListener(android.os.storage.IStorageEventListener listener) {}

  public void unregisterListener(android.os.storage.IStorageEventListener listener) {}

  /** isCeStorageUnlocked: user 0's storage has no lock of its own here (UserService: unlocked). */
  public boolean isCeStorageUnlocked(int userId) {
    return userId == 0;
  }

  /** setCloudMediaProvider: for MediaProvider alone (enforceExternalStorageService). */
  public void setCloudMediaProvider(String authority) {
    int uid = Binder.getCallingUid();
    if (packages.checkUidPermission("android.permission.WRITE_MEDIA_STORAGE", uid) != 0) {
      throw new SecurityException("Neither user " + uid + " nor current process has android.permission.WRITE_MEDIA_STORAGE.");
    }
    android.content.pm.ProviderInfo media = packages.resolveContentProvider("media", 0, 0);
    if (media == null || media.applicationInfo.uid != uid) {
      throw new SecurityException("Only the ExternalStorageService is permitted");
    }
    synchronized (this) {
      cloudMediaProvider = authority;
    }
  }

  /** getCloudMediaProvider: null when none is set or when its package is not there. */
  public String getCloudMediaProvider() {
    String authority;
    synchronized (this) {
      authority = cloudMediaProvider;
    }
    return authority == null || packages.resolveContentProvider(authority, 0, 0) == null ? null : authority;
  }

  /** StorageManager.UUID_PRIVATE_INTERNAL: the primary storage is internal. */
  public String getPrimaryStorageUuid() {
    return null;
  }

  /**
   * getVolumeList: the primary emulated volume of the user, whatever the flags (it is
   * writable, mounted and visible).
   */
  public android.os.storage.StorageVolume[] getVolumeList(int userId, String callingPackage, int flags) {
    android.os.storage.StorageVolume[] out = (android.os.storage.StorageVolume[])
        java.lang.reflect.Array.newInstance(aa.host.Reflect.type("android.os.storage.StorageVolume"), 1);
    out[0] = primaryVolume(userId);
    return out;
  }

  /** VolumeInfo.buildStorageVolume of the emulated volume of `userId`. */
  static android.os.storage.StorageVolume primaryVolume(int userId) {
    try {
      Object res = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.content.res.Resources"), "getSystem");
      int label = (Integer) aa.host.Reflect.call(res, "getIdentifier", "storage_internal", "string", "android");
      String description = (String) aa.host.Reflect.call(res, "getString", label);
      Class<?> type = aa.host.Reflect.type("android.os.storage.StorageVolume");
      Object owner = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.os.UserHandle"), "of", userId);
      return (android.os.storage.StorageVolume) type.getConstructor(String.class, java.io.File.class, java.io.File.class, String.class,
          boolean.class, boolean.class, boolean.class, boolean.class, boolean.class, long.class,
          aa.host.Reflect.type("android.os.UserHandle"), java.util.UUID.class, String.class, String.class)
          .newInstance("emulated;" + userId, new File("/storage/emulated/" + userId),
              new File("/data/media/" + userId), description, true, false, true, false, false, 0L, owner,
              null, null, "mounted");
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

  /**
   * getVolumes: the volumes StorageManagerService knows, as vold reports them for a device
   * with internal storage only: the private internal volume ("private", /data) and the
   * emulated shared one ("emulated;0", /storage/emulated, the primary storage of user 0), both mounted
   * (VolumeInfo.STATE_MOUNTED).
   */
  public android.os.storage.VolumeInfo[] getVolumes(int flags) {
    try {
      Class<?> type = aa.host.Reflect.type("android.os.storage.VolumeInfo");
      Class<?> disk = aa.host.Reflect.type("android.os.storage.DiskInfo");
      java.lang.reflect.Constructor<?> make = type.getConstructor(String.class, int.class, disk, String.class);
      Object priv = make.newInstance("private", 1 /* TYPE_PRIVATE */, null, null);
      aa.host.Reflect.set(priv, "state", 2);  // STATE_MOUNTED
      aa.host.Reflect.set(priv, "path", "/data");
      aa.host.Reflect.set(priv, "fsType", "f2fs");
      Object emulated = make.newInstance("emulated;0", 2 /* TYPE_EMULATED */, null, "private");
      aa.host.Reflect.set(emulated, "state", 2);
      aa.host.Reflect.set(emulated, "path", "/storage/emulated");
      aa.host.Reflect.set(emulated, "internalPath", "/data/media");
      aa.host.Reflect.set(emulated, "mountUserId", 0);
      aa.host.Reflect.set(emulated, "mountFlags", 1 | 4);  // onVolumeCreatedLocked: MOUNT_FLAG_PRIMARY | MOUNT_FLAG_VISIBLE_FOR_WRITE
      android.os.storage.VolumeInfo[] out = (android.os.storage.VolumeInfo[]) java.lang.reflect.Array.newInstance(type, 2);
      out[0] = (android.os.storage.VolumeInfo) priv;
      out[1] = (android.os.storage.VolumeInfo) emulated;
      return out;
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

  // --- Room for an application's files (StorageManager.getAllocatableBytes, allocateBytes) -----------

  private static final int FLAG_ALLOCATE_AGGRESSIVE = 1, FLAG_ALLOCATE_NON_CACHE_ONLY = 1 << 3,
      FLAG_ALLOCATE_CACHE_ONLY = 1 << 4;

  private void enforce(String permission) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == 0) return;
    throw new SecurityException("StorageManagerService: Neither user " + uid + " nor current process has " + permission + ".");
  }

  /** The storage statistics service's quota: none, the file system of /data has no quota support. */
  @Override
  public long getCacheQuotaBytes(String volumeUuid, int uid) {
    if (uid != Binder.getCallingUid()) enforce("android.permission.STORAGE_INTERNAL");
    Object stats = android.os.ServiceManager.getService("storagestats");
    return stats instanceof StorageStatsService ? ((StorageStatsService) stats).getCacheQuotaBytes(volumeUuid, uid, "android") : 0;
  }

  private static Object storageManager() {
    return aa.host.Reflect.call(android.app.ActivityThread.currentSystemContext(), "getSystemService", "storage");
  }

  /** StorageManager.findPathForUuid; a volume that is not there is the caller's IOException. */
  private static File path(Object storage, String volumeUuid) {
    try {
      return (File) aa.host.Reflect.call(storage, "findPathForUuid", volumeUuid);
    } catch (RuntimeException e) {
      for (Throwable t = e; t != null; t = t.getCause()) {
        if (t instanceof java.io.IOException) throw new android.os.ParcelableException(t);
      }
      throw e;
    }
  }

  /**
   * getAllocatableBytes: the free space, less what the system keeps before warning of a low
   * storage (FLAG_ALLOCATE_AGGRESSIVE: before a full one). No cache can be cleared, since the
   * file system has no quota support (StorageStatsManager.isQuotaSupported).
   */
  @Override
  public long getAllocatableBytes(String volumeUuid, int flags, String callingPackage) {
    if ((flags & FLAG_ALLOCATE_AGGRESSIVE) != 0) enforce("android.permission.ALLOCATE_AGGRESSIVE");
    Object storage = storageManager();
    File path = path(storage, volumeUuid);
    if ((flags & FLAG_ALLOCATE_CACHE_ONLY) != 0) return 0;
    long reserved = (Long) aa.host.Reflect.call(storage,
        (flags & FLAG_ALLOCATE_AGGRESSIVE) != 0 ? "getStorageFullBytes" : "getStorageLowBytes", path);
    return Math.max(0, path.getUsableSpace() - reserved);
  }

  /**
   * allocateBytes: refuses what does not fit. What fits is already free, so freeStorage has no
   * cache to clear, and it reserves nothing, as on a phone: StorageManager then allocates the file.
   */
  @Override
  public void allocateBytes(String volumeUuid, long bytes, int flags, String callingPackage) {
    long allocatable = getAllocatableBytes(volumeUuid, flags | FLAG_ALLOCATE_NON_CACHE_ONLY, callingPackage);
    if (bytes > allocatable) {
      throw new android.os.ParcelableException(new java.io.IOException("Failed to allocate " + bytes + " because only "
          + allocatable + " allocatable"));
    }
  }
}
