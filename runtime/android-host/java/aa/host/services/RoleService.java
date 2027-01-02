package aa.host.services;

import android.app.role.IOnRoleHoldersChangedListener;
import android.app.role.IRoleManager;
import android.os.Binder;
import android.os.RemoteCallbackList;
import java.util.ArrayList;
import java.util.List;

/**
 * The "role" service (RoleService of the permission module, android-17.0.0_r1), without roles:
 * RoleManager exists, so that the PermissionController (its PermissionControllerApplication
 * checks the visibility of its roles at start) and the applications asking for a role holder
 * get answers instead of a null manager. No role is ever held: the lists of holders are empty,
 * no role is visible for tests, and the role names that the PermissionController's
 * RoleControllerService would give are not asked for (it is not bound at boot).
 */
public final class RoleService extends IRoleManager.Stub {
  private static final int USER_ALL = -1;

  private final PackageService packages;
  /** The listeners of user 0 and of USER_ALL. No role changes hands here: they are kept, never called. */
  private final RemoteCallbackList<IOnRoleHoldersChangedListener> listeners = new RemoteCallbackList<>();
  private final RemoteCallbackList<IOnRoleHoldersChangedListener> allUsersListeners = new RemoteCallbackList<>();

  public RoleService(PackageService packages) {
    this.packages = packages;
  }

  /** Context.enforceCallingOrSelfPermission. */
  private void enforce(String permission, String message) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == 0) return;
    throw new SecurityException((message == null ? "" : message + ": ") + "Neither user " + uid
        + " nor current process has " + permission + ".");
  }

  /** The common start of the two methods below; null for a user that does not exist. */
  private RemoteCallbackList<IOnRoleHoldersChangedListener> listenersOf(IOnRoleHoldersChangedListener listener,
      int userId, String method) {
    if (userId != 0) {  // UserUtils.enforceCrossUserPermission, allowAll
      if (userId < USER_ALL) throw new IllegalArgumentException("Invalid user " + userId);
      enforce("android.permission.INTERACT_ACROSS_USERS_FULL", method);
      if (userId != USER_ALL) {
        System.err.println("E/RoleService: user " + userId + " does not exist");
        return null;
      }
    }
    enforce("android.permission.OBSERVE_ROLE_HOLDERS", method);
    java.util.Objects.requireNonNull(listener, "listener cannot be null");
    return userId == USER_ALL ? allUsersListeners : listeners;
  }

  @Override
  public void addOnRoleHoldersChangedListenerAsUser(IOnRoleHoldersChangedListener listener, int userId) {
    RemoteCallbackList<IOnRoleHoldersChangedListener> list =
        listenersOf(listener, userId, "addOnRoleHoldersChangedListenerAsUser");
    if (list != null) list.register(listener, null);
  }

  @Override
  public void removeOnRoleHoldersChangedListenerAsUser(IOnRoleHoldersChangedListener listener, int userId) {
    RemoteCallbackList<IOnRoleHoldersChangedListener> list =
        listenersOf(listener, userId, "removeOnRoleHoldersChangedListenerAsUser");
    if (list != null) list.unregister(listener);
  }

  /** getBrowserRoleHolder: nobody holds ROLE_BROWSER. */
  @Override
  public String getBrowserRoleHolder(int userId) {
    if (userId != 0) enforce("android.permission.INTERACT_ACROSS_USERS_FULL", null);
    return null;
  }

  /** getSmsRoleHolder: nobody holds ROLE_SMS. */
  public String getSmsRoleHolder(int userId) {
    if (userId != 0) enforce("android.permission.INTERACT_ACROSS_USERS_FULL", "getSmsRoleHolder");
    return null;
  }

  /** IRoleManager.getRoleHoldersAsUser: nobody holds a role. */
  public List<String> getRoleHoldersAsUser(String roleName, int userId) {
    return new ArrayList<>();
  }

  /** IRoleManager.getHeldRolesFromControllerAsUser: the package holds no role. */
  public List<String> getHeldRolesFromControllerAsUser(String packageName, int userId) {
    return new ArrayList<>();
  }

  /** IRoleManager.getDefaultHoldersForTestAsUser: none set. */
  public List<String> getDefaultHoldersForTestAsUser(String roleName, int userId) {
    return new ArrayList<>();
  }
}
