package aa.host.services;

import android.os.IUserManager;

/** The "user" service (UserManagerService): AnyAndroid has a single user, 0. */
public final class UserService extends IUserManager.Stub {
  public UserService() {}
}
