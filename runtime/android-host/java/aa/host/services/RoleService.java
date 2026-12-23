package aa.host.services;

import android.app.role.IRoleManager;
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
