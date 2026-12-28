package aa.host.services;

import android.content.AttributionSourceState;
import android.content.pm.PermissionInfo;
import android.permission.IPermissionChecker;

/**
 * The "permission_checker" service: PermissionCheckerService of PermissionManagerService
 * (android-17.0.0_r1), which PermissionChecker asks, for instance when a content provider of
 * another uid checks its caller's read permission (ContentProvider.enforceReadPermissionInner,
 * checkPermissionForDataDeliveryFromDataSource).
 *
 * <p>checkPermission follows the attribution chain (AttributionSourceState.next): an unknown
 * permission is PERMISSION_HARD_DENIED; each attribution source must hold the permission (the
 * data source itself is not checked, fromDatasource), then the next one is checked. Root and
 * system hold every permission. A runtime permission also takes the mode of its operation, ignored: PERMISSION_SOFT_DENIED,
 * nothing is delivered and nothing is said; started, the operation lasts until finishDataDelivery. The operation of an
 * "app op" permission decides before the permission itself.
 *
 * <p>Not done: whether a source in the middle of the chain is trusted (registerAttributionSource), the renounced permissions.
 */
public final class PermissionCheckerService extends IPermissionChecker.Stub {
  /** PermissionChecker.PERMISSION_GRANTED, PERMISSION_SOFT_DENIED, PERMISSION_HARD_DENIED. */
  static final int PERMISSION_GRANTED = 0, PERMISSION_SOFT_DENIED = 1, PERMISSION_HARD_DENIED = 2;
  /** PermissionInfo.PROTECTION_FLAG_APPOP. */
  private static final int PROTECTION_FLAG_APPOP = 0x40;

  private final PackageService packages;
  private final PermissionService permissions;
  private final AppOpsService ops;

  public PermissionCheckerService(PackageService packages, PermissionService permissions, AppOpsService ops) {
    this.packages = packages;
    this.permissions = permissions;
    this.ops = ops;
  }

  /** IPermissionChecker.checkPermission. */
  public int checkPermission(String permission, AttributionSourceState source, String message,
      boolean forDataDelivery, boolean startDataDelivery, boolean fromDatasource, int attributedOp) {
    java.util.Objects.requireNonNull(permission);
    java.util.Objects.requireNonNull(source);
    PermissionInfo info = permissions.getPermissionInfo(permission, null, 0);
    if (info == null) return PERMISSION_HARD_DENIED;  // NameNotFoundException
    int result;
    if ((info.protectionLevel & PROTECTION_FLAG_APPOP) != 0) {
      result = checkAppOpPermission(permission, source, forDataDelivery, fromDatasource);
    } else if (permissions.isRuntime(permission)) {
      result = checkRuntimePermission(permission, source, forDataDelivery, startDataDelivery, fromDatasource, attributedOp);
    } else {
      result = PERMISSION_GRANTED;
      boolean skip = fromDatasource;
      for (AttributionSourceState s = source; s != null; s = next(s)) {
        if (!skip && !holds(s.uid, permission)) result = PERMISSION_HARD_DENIED;
        skip = false;
      }
    }
    return result;
  }

  private static AttributionSourceState next(AttributionSourceState s) {
    return s.next != null && s.next.length > 0 ? s.next[0] : null;
  }

  private int checkAppOpPermission(String permission, AttributionSourceState source, boolean forDataDelivery,
      boolean fromDatasource) {
    int op = AppOpsService.ofPermission(permission);
    if (op < 0) return PERMISSION_HARD_DENIED;
    boolean skipCurrent = fromDatasource;
    for (AttributionSourceState current = source; ; skipCurrent = true) {
      AttributionSourceState next = next(current);
      int mode = transaction(op, AppOpsService.OP_NONE, source, current, forDataDelivery, false, skipCurrent, fromDatasource);
      if (mode == AppOpsService.MODE_IGNORED || mode == AppOpsService.MODE_ERRORED) return PERMISSION_HARD_DENIED;
      if (mode == AppOpsService.MODE_DEFAULT) {
        if (!skipCurrent && !holds(source.uid, permission)) return PERMISSION_HARD_DENIED;
        if (next != null && !holds(next.uid, permission)) return PERMISSION_HARD_DENIED;
      }
      if (next == null || next(next) == null) return PERMISSION_GRANTED;
      current = next;
    }
  }

  private int checkRuntimePermission(String permission, AttributionSourceState source, boolean forDataDelivery,
      boolean startDataDelivery, boolean fromDatasource, int attributedOp) {
    int op = AppOpsService.ofPermission(permission);
    boolean skipCurrent = fromDatasource;
    for (AttributionSourceState current = source; ; skipCurrent = true) {
      AttributionSourceState next = next(current);
      if (!skipCurrent && !holds(current.uid, permission)) return PERMISSION_HARD_DENIED;
      if (next != null && !holds(next.uid, permission)) return PERMISSION_HARD_DENIED;
      if (op >= 0) {
        int mode = transaction(op, attributedOp, source, current, forDataDelivery, startDataDelivery, skipCurrent, fromDatasource);
        if (mode == AppOpsService.MODE_ERRORED) return PERMISSION_HARD_DENIED;
        if (mode == AppOpsService.MODE_IGNORED) return PERMISSION_SOFT_DENIED;
        if (next == null || next(next) == null) return PERMISSION_GRANTED;
      } else if (next == null) {
        return PERMISSION_GRANTED;
      }
      current = next;
    }
  }

  /** The package given, or the first of the uid (resolvePackageName); null: none. */
  private String packageOf(AttributionSourceState s) {
    if (s.packageName != null) return s.packageName;
    if (s.uid == 0) return "root";
    if (s.uid == 1000) return "android";
    String[] names = packages.getPackagesForUid(s.uid);
    return names == null || names.length == 0 ? null : names[0];
  }

  /** performOpTransaction: the mode of the operation for who accesses the data, after that of who hands it on. */
  private int transaction(int op, int attributedOp, AttributionSourceState source, AttributionSourceState current,
      boolean forDataDelivery, boolean startDataDelivery, boolean skipCurrent, boolean fromDatasource) {
    AttributionSourceState next = next(current);
    // A single receiver after the data source, which is not checked itself.
    if (fromDatasource && current == source && next != null && next(next) == null) {
      current = next;
      next = null;
      skipCurrent = false;
    }
    int mode = AppOpsService.MODE_ALLOWED;
    // The end of the chain is always checked.
    if (!skipCurrent || next == null && current == source) {
      mode = operate(op, attributedOp, source, current, forDataDelivery, startDataDelivery && next == null);
    }
    if (mode != AppOpsService.MODE_ALLOWED || next == null) return mode;
    return operate(op, attributedOp, source, next, forDataDelivery, startDataDelivery);
  }

  private int operate(int op, int attributedOp, AttributionSourceState source, AttributionSourceState s,
      boolean forDataDelivery, boolean startDataDelivery) {
    String name = packageOf(s);
    if (name == null) return AppOpsService.MODE_ERRORED;
    if (s.uid == 0 || s.uid == 1000) return AppOpsService.MODE_ALLOWED;
    if (!forDataDelivery) return ops.checkOperationRaw(op, s.uid, name, s.attributionTag);
    int checked = AppOpsService.MODE_ALLOWED;
    if (attributedOp != AppOpsService.OP_NONE && attributedOp != op) {
      checked = ops.checkOperation(op, s.uid, name);
      if (checked == AppOpsService.MODE_ERRORED) return checked;
      op = attributedOp;
    }
    int result = startDataDelivery ? ops.start(source.token, op, s.uid, name) : ops.noteMode(op, s.uid, name);
    return Math.max(checked, result);
  }

  /** IPermissionChecker.checkOp: the operation alone, along the chain. */
  public int checkOp(int op, AttributionSourceState source, String message, boolean forDataDelivery,
      boolean startDataDelivery) {
    if (op < 0 || source.packageName == null) return PERMISSION_HARD_DENIED;
    boolean skipCurrent = false;
    for (AttributionSourceState current = source; ; skipCurrent = true) {
      AttributionSourceState next = next(current);
      int mode = transaction(op, AppOpsService.OP_NONE, source, current, forDataDelivery, startDataDelivery, skipCurrent, false);
      if (mode == AppOpsService.MODE_ERRORED) return PERMISSION_HARD_DENIED;
      if (mode == AppOpsService.MODE_IGNORED) return PERMISSION_SOFT_DENIED;
      if (next == null || next(next) == null) return PERMISSION_GRANTED;
      current = next;
    }
  }

  /** IPermissionChecker.finishDataDelivery: the operation of the end of the chain, which was started. */
  public void finishDataDelivery(int op, AttributionSourceState source, boolean fromDatasource) {
    if (op == AppOpsService.OP_NONE) return;
    AttributionSourceState last = source;
    while (next(last) != null) last = next(last);
    String name = packageOf(last);
    if (name != null) ops.finish(source.token, op, last.uid, name);
  }

  /** checkPermission of one attribution source: PermissionManagerServiceInternal.checkUidPermission. */
  private boolean holds(int uid, String permission) {
    int appId = uid % 100000;
    if (appId == 0 || appId == 1000) return true;
    return packages.checkUidPermission(permission, uid) == 0;
  }
}
