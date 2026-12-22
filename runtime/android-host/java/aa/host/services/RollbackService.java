package aa.host.services;

import android.content.IntentSender;
import android.content.pm.ParceledListSlice;
import android.os.Binder;

/**
 * The "rollback" service (RollbackManagerServiceImpl): a device where no package update was
 * installed with rollback enabled, so none is available or recently committed. The permission
 * checks and messages are AOSP's: MANAGE_ROLLBACKS or TEST_MANAGE_ROLLBACKS for the queries and
 * commitRollback, TEST_MANAGE_ROLLBACKS for the test methods, the system alone for the calls of
 * the package installer. A commit finds no rollback and reports STATUS_FAILURE_ROLLBACK_UNAVAILABLE
 * to its receiver, as commitRollbackInternal does. Not done: AppOpsManager.checkPackage of the
 * caller's package in commitRollback.
 */
public final class RollbackService extends android.content.rollback.IRollbackManager.Stub {
  private static final String MANAGE_ROLLBACKS = "android.permission.MANAGE_ROLLBACKS";
  private static final String TEST_MANAGE_ROLLBACKS = "android.permission.TEST_MANAGE_ROLLBACKS";
  private static final int SYSTEM_UID = 1000;
  // RollbackManager: EXTRA_STATUS, EXTRA_STATUS_MESSAGE, STATUS_FAILURE_ROLLBACK_UNAVAILABLE.
  private static final String EXTRA_STATUS = "android.content.rollback.extra.STATUS";
  private static final String EXTRA_STATUS_MESSAGE = "android.content.rollback.extra.STATUS_MESSAGE";
  private static final int STATUS_FAILURE_ROLLBACK_UNAVAILABLE = 2;

  private final PackageService packages;

  public RollbackService(PackageService packages) {
    this.packages = packages;
  }

  public ParceledListSlice getAvailableRollbacks() {
    enforceManageRollbacks("getAvailableRollbacks");
    return new ParceledListSlice<>(new java.util.ArrayList<>());
  }

  public ParceledListSlice getRecentlyCommittedRollbacks() {
    enforceManageRollbacks("getRecentlyCommittedRollbacks");
    return new ParceledListSlice<>(new java.util.ArrayList<>());
  }

  public void commitRollback(int rollbackId, ParceledListSlice causePackages, String callerPackageName,
      IntentSender statusReceiver) {
    enforceManageRollbacks("commitRollback");
    android.content.Intent fillIn = new android.content.Intent();
    fillIn.putExtra(EXTRA_STATUS, STATUS_FAILURE_ROLLBACK_UNAVAILABLE);
    fillIn.putExtra(EXTRA_STATUS_MESSAGE, "Rollback unavailable");
    if (statusReceiver != null && statusReceiver.getTarget() instanceof PendingIntentController.Record) {
      ActivityTaskService.sIntentSenders.send((PendingIntentController.Record) statusReceiver.getTarget(), 0, fillIn, null);
    }
  }

  public void reloadPersistedData() {
    enforce(TEST_MANAGE_ROLLBACKS, "reloadPersistedData");
  }

  public void expireRollbackForPackage(String packageName) {
    enforce(TEST_MANAGE_ROLLBACKS, "expireRollbackForPackage");
  }

  public int notifyStagedSession(int sessionId) {
    if (Binder.getCallingUid() != SYSTEM_UID) {
      throw new SecurityException("notifyStagedSession may only be called by the system.");
    }
    return -1;
  }

  /** Android 17's signature (jarapi): an int more than main's, after the appId. */
  public void snapshotAndRestoreUserData(String packageName, int[] userIds, int appId, int unused, long ceDataInode,
      String seInfo, int token) {
    if (Binder.getCallingUid() != SYSTEM_UID) {
      throw new SecurityException("snapshotAndRestoreUserData may only be called by the system.");
    }
  }

  public void blockRollbackManager(long millis) {
    enforce(TEST_MANAGE_ROLLBACKS, "blockRollbackManager");
  }

  private boolean granted(String permission) {
    int uid = Binder.getCallingUid();
    return uid == 0 || uid == SYSTEM_UID || packages.checkUidPermission(permission, uid) == 0;
  }

  private void enforceManageRollbacks(String message) {
    if (!granted(MANAGE_ROLLBACKS) && !granted(TEST_MANAGE_ROLLBACKS)) {
      throw new SecurityException(message + " requires " + MANAGE_ROLLBACKS + " or " + TEST_MANAGE_ROLLBACKS);
    }
  }

  /** Context.enforceCallingOrSelfPermission. */
  private void enforce(String permission, String message) {
    if (granted(permission)) return;
    throw new SecurityException(message + ": Neither user " + Binder.getCallingUid() + " nor current process has "
        + permission + ".");
  }
}
