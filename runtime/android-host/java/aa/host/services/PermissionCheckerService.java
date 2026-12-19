package aa.host.services;

import android.content.AttributionSourceState;
import android.content.pm.PermissionInfo;
import android.permission.IPermissionChecker;

/**
 * The "permission_checker" service: PermissionCheckerService of PermissionManagerService
 * (android-17.0.0_r1), which PermissionChecker asks, for instance when a content provider of
 * another uid checks its caller's read permission (ContentProvider.enforceReadPermissionInner,
 * checkPermissionForDataDeliveryFromDataSource). PermissionCheckerManager had no service and
 * threw a NullPointerException in the provider.
 *
 * <p>checkPermission follows the attribution chain (AttributionSourceState.next): an unknown
 * permission is PERMISSION_HARD_DENIED; each attribution source must hold the permission (the
 * data source itself is not checked, fromDatasource), then the next one is checked. Root and
 * system hold every permission.
 *
 * <p>Not done: app ops. The runtime and app-op permissions are checked as the others (the
 * permission granted to the uid), without the mode of their op (checkRuntimePermission,
 * checkAppOpPermission); checkOp grants; starting and finishing data delivery (noteOp, startOp,
 * finishOp) records nothing.
 */
public final class PermissionCheckerService extends IPermissionChecker.Stub {
  /** PermissionChecker.PERMISSION_GRANTED, PERMISSION_HARD_DENIED. */
  private static final int PERMISSION_GRANTED = 0;
  private static final int PERMISSION_HARD_DENIED = 2;

  private final PackageService packages;
  private final PermissionService permissions;

  public PermissionCheckerService(PackageService packages, PermissionService permissions) {
    this.packages = packages;
    this.permissions = permissions;
  }

  /** IPermissionChecker.checkPermission. */
  public int checkPermission(String permission, AttributionSourceState source, String message,
      boolean forDataDelivery, boolean startDataDelivery, boolean fromDatasource, int attributedOp) {
    java.util.Objects.requireNonNull(permission);
    java.util.Objects.requireNonNull(source);
    PermissionInfo info = permissions.getPermissionInfo(permission, null, 0);
    if (info == null) return PERMISSION_HARD_DENIED;  // NameNotFoundException
    AttributionSourceState current = source;
    boolean skip = fromDatasource;
    while (current != null) {
      if (!skip && !holds(current.uid, permission)) return PERMISSION_HARD_DENIED;
      skip = false;
      current = current.next != null && current.next.length > 0 ? current.next[0] : null;
    }
    return PERMISSION_GRANTED;
  }

  /** IPermissionChecker.checkOp: app ops are not enforced here. */
  public int checkOp(int op, AttributionSourceState source, String message, boolean forDataDelivery,
      boolean startDataDelivery) {
    return PERMISSION_GRANTED;
  }

  /** IPermissionChecker.finishDataDelivery: no op was started. */
  public void finishDataDelivery(int op, AttributionSourceState source, boolean fromDatasource) {}

  /** checkPermission of one attribution source: PermissionManagerServiceInternal.checkUidPermission. */
  private boolean holds(int uid, String permission) {
    int appId = uid % 100000;
    if (appId == 0 || appId == 1000) return true;
    return packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED;
  }
}
