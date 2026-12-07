package aa.host.services;

import android.os.IUserManager;

/**
 * The "user" service (UserManagerService): AnyAndroid has a single user, 0, the system user,
 * started and unlocked for as long as the application runs. Other users do not exist.
 */
public final class UserService extends IUserManager.Stub {
  public UserService() {}

  /** UserManagerService.isUserRunning: only user 0 runs. */
  @Override
  public boolean isUserRunning(int userId) {
    return userId == 0;
  }

  /** isUserUnlocked: user 0's storage is unlocked once it runs (no lock screen credential). */
  @Override
  public boolean isUserUnlocked(int userId) {
    return userId == 0;
  }

  @Override
  public boolean isUserUnlockingOrUnlocked(int userId) {
    return userId == 0;
  }
}
