package aa.host.services;

/**
 * The "mount" service (StorageManagerService), reduced to the volumes: one, the user's primary
 * shared storage, emulated on /data/media (/storage/emulated/0 in the sandbox), always mounted,
 * as VolumeInfo.buildStorageVolume describes it. No removable or adopted storage.
 */
public final class StorageService extends android.os.storage.IStorageManager.Stub {
  public StorageService() {
    super(LocalPermissionEnforcer.INSTANCE);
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
    try {
      Object res = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.content.res.Resources"), "getSystem");
      int label = (Integer) aa.host.Reflect.call(res, "getIdentifier", "storage_internal", "string", "android");
      String description = (String) aa.host.Reflect.call(res, "getString", label);
      Class<?> type = aa.host.Reflect.type("android.os.storage.StorageVolume");
      Object owner = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.os.UserHandle"), "of", userId);
      Object volume = type.getConstructor(String.class, java.io.File.class, java.io.File.class, String.class,
          boolean.class, boolean.class, boolean.class, boolean.class, boolean.class, long.class,
          aa.host.Reflect.type("android.os.UserHandle"), java.util.UUID.class, String.class, String.class)
          .newInstance("emulated;" + userId, new java.io.File("/storage/emulated/" + userId),
              new java.io.File("/data/media/" + userId), description, true, false, true, false, false, 0L, owner,
              null, null, "mounted");
      android.os.storage.StorageVolume[] out =
          (android.os.storage.StorageVolume[]) java.lang.reflect.Array.newInstance(type, 1);
      out[0] = (android.os.storage.StorageVolume) volume;
      return out;
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

  /**
   * getVolumes: the volumes StorageManagerService knows, as vold reports them for a device
   * with internal storage only: the private internal volume ("private", /data) and the
   * emulated shared one ("emulated;0", /storage/emulated), both mounted (VolumeInfo.STATE_MOUNTED).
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
      aa.host.Reflect.set(emulated, "mountFlags", 1 | 2);  // MOUNT_FLAG_PRIMARY | MOUNT_FLAG_VISIBLE_FOR_READ
      android.os.storage.VolumeInfo[] out = (android.os.storage.VolumeInfo[]) java.lang.reflect.Array.newInstance(type, 2);
      out[0] = (android.os.storage.VolumeInfo) priv;
      out[1] = (android.os.storage.VolumeInfo) emulated;
      return out;
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

}
