package aa.host.services;

import android.app.GrantedUriPermission;
import android.app.IUriGrantsManager;
import android.content.UriPermission;
import android.content.pm.ParceledListSlice;
import android.net.Uri;
import android.os.Binder;
import android.os.IBinder;
import java.util.ArrayList;
import java.util.List;
import java.util.Objects;

/**
 * The "uri_grants" service (UriGrantsManagerService, android-17.0.0_r1): the URI permissions an
 * application keeps (ContentResolver.takePersistableUriPermission) and lists. The permissions
 * themselves are {@link UriGrants}'s.
 *
 * <p>grantUriPermissionFromOwner finds no owner: the host gives out no token of one.
 */
public final class UriGrantsService extends IUriGrantsManager.Stub {
  private static final int SYSTEM_UID = 1000, INVALID_UID = -1;
  private static final int READ_WRITE = 0x1 | 0x2;  // Intent.FLAG_GRANT_READ_URI_PERMISSION, WRITE
  private static final String FORCE = "android.permission.FORCE_PERSISTABLE_URI_PERMISSIONS";

  private final PackageService packages;
  private final UriGrants grants;

  public UriGrantsService(PackageService packages, ActivityService activity) {
    this.packages = packages;
    this.grants = activity.uriGrants();
  }

  private static void enforceNotIsolated(String caller) {
    int appId = Binder.getCallingUid() % 100000;
    if (appId >= 90000) throw new SecurityException("Isolated process not allowed to call " + caller);
  }

  /** ActivityManagerService.enforceCallingPermission. */
  private void enforce(String permission, String function) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == SYSTEM_UID || packages.checkUidPermission(permission, uid) == 0) return;
    throw new SecurityException("Permission Denial: " + function + " from pid=" + Binder.getCallingPid() + ", uid=" + uid
        + " requires " + permission);
  }

  /** The uid of `toPackage`, for a caller that may choose it, or the caller's own. */
  private int target(String toPackage, int userId, String function) {
    if (toPackage == null) {
      enforceNotIsolated(function);
      return Binder.getCallingUid();
    }
    enforce(FORCE, function);
    return packages.getPackageUid(toPackage, 0, userId);
  }

  /** Preconditions.checkFlagsArgument. */
  private static void checkFlags(int modeFlags) {
    if ((modeFlags & ~READ_WRITE) != 0) {
      throw new IllegalArgumentException("Requested flags 0x" + Integer.toHexString(modeFlags) + ", but only 0x"
          + Integer.toHexString(READ_WRITE) + " are allowed");
    }
  }

  @Override
  public void takePersistableUriPermission(Uri uri, int modeFlags, String toPackage, int userId) {
    int uid = target(toPackage, userId, "takePersistableUriPermission");
    checkFlags(modeFlags);
    grants.takePersistable(uid, userId, uri, modeFlags);
  }

  @Override
  public void releasePersistableUriPermission(Uri uri, int modeFlags, String toPackage, int userId) {
    int uid = target(toPackage, userId, "releasePersistableUriPermission");
    checkFlags(modeFlags);
    grants.releasePersistable(uid, userId, uri, modeFlags, toPackage == null);
  }

  @Override
  public ParceledListSlice<UriPermission> getUriPermissions(String packageName, boolean incoming, boolean persistedOnly) {
    enforceNotIsolated("getUriPermissions");
    Objects.requireNonNull(packageName, "packageName");
    int uid = Binder.getCallingUid();
    if (packages.getPackageUid(packageName, 0, 0) != uid) {
      throw new SecurityException("Package " + packageName + " does not belong to calling UID " + uid);
    }
    List<UriPermission> out = new ArrayList<>();
    for (UriGrants.Permission p : grants.permissions(p -> (incoming ? p.targetUid == uid && packageName.equals(p.targetPkg)
        : packageName.equals(p.sourcePkg)) && (!persistedOnly || p.persistedModeFlags != 0))) {
      out.add(new UriPermission(p.uri.uri, p.persistedModeFlags, p.persistedCreateTime));
    }
    return new ParceledListSlice<>(out);
  }

  @Override
  public ParceledListSlice<GrantedUriPermission> getGrantedUriPermissions(String packageName, int userId) {
    enforce("android.permission.GET_APP_GRANTED_URI_PERMISSIONS", "getGrantedUriPermissions");
    List<GrantedUriPermission> out = new ArrayList<>();
    for (UriGrants.Permission p : grants.permissions(p -> (packageName == null || packageName.equals(p.targetPkg))
        && p.targetUid / 100000 == userId && p.persistedModeFlags != 0)) {
      out.add(new GrantedUriPermission(p.uri.uri, p.targetPkg));
    }
    return new ParceledListSlice<>(out);
  }

  @Override
  public void clearGrantedUriPermissions(String packageName, int userId) {
    enforce("android.permission.CLEAR_APP_GRANTED_URI_PERMISSIONS", "clearGrantedUriPermissions");
    if (userId == 0) grants.clear(packageName);
  }

  /** For the system only: a privileged application is answered as any other. */
  @Override
  public int checkGrantUriPermission_ignoreNonSystem(int callingUid, String targetPkg, Uri uri, int modeFlags, int userId) {
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != SYSTEM_UID) return INVALID_UID;
    return grants.checkGrant(callingUid, targetPkg, uri, modeFlags, userId);
  }

  @Override
  public void grantUriPermissionFromOwner(IBinder token, int fromUid, String targetPkg, Uri uri, int modeFlags,
      int sourceUserId, int targetUserId) {
    throw new IllegalArgumentException("Unknown owner: " + token);
  }
}
