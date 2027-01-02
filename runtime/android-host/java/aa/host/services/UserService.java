package aa.host.services;

import android.os.IUserManager;

/**
 * The "user" service (UserManagerService): AnyAndroid has a single user, 0, the system user,
 * started and unlocked for as long as the application runs. Other users do not exist.
 */
public final class UserService extends IUserManager.Stub {
  private final PackageService packages;

  public UserService(PackageService packages) {
    this.packages = packages;
  }

  private boolean holds(String permission, int uid) {
    return uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == 0;
  }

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

  /** isUserForeground: user 0 is the current user (the caller's own: no permission asked). */
  public boolean isUserForeground(int userId) {
    return userId == 0;
  }

  /** isUserOfType (checkQueryOrCreateUsersPermission): user 0 is the full system user. */
  public boolean isUserOfType(int userId, String userType) {
    int uid = android.os.Binder.getCallingUid();
    if (!holds("android.permission.MANAGE_USERS", uid) && !holds("android.permission.CREATE_USERS", uid)
        && !holds("android.permission.QUERY_USERS", uid)) {
      throw new SecurityException("You either need MANAGE_USERS, CREATE_USERS, or QUERY_USERS permission to: check user type");
    }
    return userId == 0 && "android.os.usertype.full.SYSTEM".equals(userType);
  }

  /** getSeedAccountOptions (MANAGE_USERS): no user was created with a seed account. */
  public android.os.PersistableBundle getSeedAccountOptions(int userId) {
    if (!holds("android.permission.MANAGE_USERS", android.os.Binder.getCallingUid())) {
      throw new SecurityException("You need MANAGE_USERS permission to: Cannot get seed account information");
    }
    return null;
  }

  /**
   * UserManagerService.getUserPropertiesCopy: user 0, of type FULL_SYSTEM, has that type's
   * default properties (UserTypeFactory sets none: UserProperties.Builder's defaults), copied for
   * a caller that is not SYSTEM_UID and holds neither MANAGE_USERS nor QUERY_USERS. Another user
   * does not exist.
   */
  public android.content.pm.UserProperties getUserPropertiesCopy(int userId) {
    if (userId != 0) throw new IllegalArgumentException("Cannot access properties for user " + userId);
    Class<?> type = aa.host.Reflect.type("android.content.pm.UserProperties");
    Object defaults = aa.host.Reflect.call(aa.host.Reflect.newInstance(aa.host.Reflect.type("android.content.pm.UserProperties$Builder")), "build");
    // What the caller may see: everything for SYSTEM_UID, then MANAGE_USERS (or CREATE_USERS),
    // QUERY_USERS (UserManagerService.hasManageUsersPermission, hasQueryUsersPermission).
    int caller = android.os.Binder.getCallingUid();
    boolean manage = holds("android.permission.MANAGE_USERS", caller) || holds("android.permission.CREATE_USERS", caller);
    boolean query = manage || holds("android.permission.QUERY_USERS", caller);
    try {
      // The user's own properties: new UserProperties(the type's defaults), as UserData holds them.
      Object original = type.getDeclaredConstructor(type).newInstance(defaults);
      return (android.content.pm.UserProperties) type.getDeclaredConstructor(type, boolean.class, boolean.class, boolean.class)
          .newInstance(original, caller == 1000, manage, query);
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

  /** getProfileIds: user 0 has no profile; its group is itself (it is enabled). */
  public int[] getProfileIds(int userId, boolean enabledOnly) {
    return userId == 0 ? new int[] {0} : new int[0];
  }

  public int[] getProfileIdsExcludingHidden(int userId, boolean enabledOnly) {
    return getProfileIds(userId, enabledOnly);
  }

  /** getProfileType: "" for a user that is not a profile, null for an unknown user. */
  public String getProfileType(int userId) {
    return userId == 0 ? "" : null;
  }

  /**
   * User 0 as UserManagerService describes the system user of a phone (not headless): primary,
   * admin, initialized, system, full and main, of type full.SYSTEM, named "Owner".
   */
  private static android.content.pm.UserInfo owner() {
    int flags = 0x1 | 0x2 | 0x10 | 0x400 | 0x800 | 0x4000;  // PRIMARY ADMIN INITIALIZED FULL SYSTEM MAIN
    return new android.content.pm.UserInfo(0, "Owner", null, flags, "android.os.usertype.full.SYSTEM");
  }

  /** getUserInfo: user 0, null for an unknown user. */
  public android.content.pm.UserInfo getUserInfo(int userId) {
    return userId == 0 ? owner() : null;
  }

  /** getProfiles: user 0 is its own only profile. */
  public java.util.List<android.content.pm.UserInfo> getProfiles(int userId, boolean enabledOnly) {
    java.util.List<android.content.pm.UserInfo> out = new java.util.ArrayList<>();
    if (userId == 0) out.add(owner());
    return out;
  }

  /**
   * getUsers (UserManagerService.getUsers, checkQueryOrCreateUsersPermission): the users of the
   * device, user 0 alone (never dying, never pre-created), for a caller holding MANAGE_USERS,
   * CREATE_USERS or QUERY_USERS.
   */
  public java.util.List<android.content.pm.UserInfo> getUsers(boolean excludeDying) {
    int caller = android.os.Binder.getCallingUid();
    if (!holds("android.permission.MANAGE_USERS", caller) && !holds("android.permission.CREATE_USERS", caller)
        && !holds("android.permission.QUERY_USERS", caller)) {
      throw new SecurityException("You either need MANAGE_USERS, CREATE_USERS, or QUERY_USERS permission to: query users");
    }
    java.util.List<android.content.pm.UserInfo> out = new java.util.ArrayList<>();
    out.add(owner());
    return out;
  }

  /**
   * getUserRestrictions: the restrictions in force for the user (UserManager.DISALLOW_*): none, no
   * device administrator or base configuration sets any.
   */
  public android.os.Bundle getUserRestrictions(int userId) {
    return new android.os.Bundle();
  }

  /**
   * hasUserRestriction: none is in force (getUserRestrictions), and another user does not exist;
   * asking for one needs INTERACT_ACROSS_USERS or MANAGE_USERS all the same.
   */
  @Override
  public boolean hasUserRestriction(String restrictionKey, int userId) {
    int uid = android.os.Binder.getCallingUid();
    if (userId != 0 && !holds("android.permission.MANAGE_USERS", uid)
        && !holds("android.permission.INTERACT_ACROSS_USERS", uid)) {
      throw new SecurityException("You need INTERACT_ACROSS_USERS or MANAGE_USERS permission to: check hasUserRestriction");
    }
    return false;
  }

  /** isDemoUser: user 0 is not a retail demo user (UserInfo.FLAG_DEMO). */
  @Override
  public boolean isDemoUser(int userId) {
    if (userId != 0 && !holds("android.permission.MANAGE_USERS", android.os.Binder.getCallingUid())) {
      throw new SecurityException("You need MANAGE_USERS permission to query if u=" + userId + " is a demo user");
    }
    return false;
  }

  /** isRestricted: user 0 is a full user, not a restricted profile. */
  @Override
  public boolean isRestricted(int userId) {
    int uid = android.os.Binder.getCallingUid();
    if (userId != 0 && !holds("android.permission.MANAGE_USERS", uid) && !holds("android.permission.CREATE_USERS", uid)
        && !holds("android.permission.QUERY_USERS", uid)) {
      throw new SecurityException("You either need MANAGE_USERS, CREATE_USERS, or QUERY_USERS permission to: "
          + "query isRestricted for user " + userId);
    }
    return false;
  }

  /** isMainUser: user 0, the system user of a phone that is not headless, is the main user. */
  public boolean isMainUser(int userId) {
    return userId == 0;
  }

  /**
   * getApplicationRestrictionsForUser: the restrictions a device administrator set for the
   * package: none (no administrator), an empty Bundle.
   */
  public android.os.Bundle getApplicationRestrictionsForUser(String packageName, int userId) {
    return new android.os.Bundle();
  }

  /** hasBaseUserRestriction: no restriction is set by the device's base configuration. */
  public boolean hasBaseUserRestriction(String restriction, int userId) {
    return false;
  }

  /** isAdminUser: user 0, the system user, is the admin. */
  public boolean isAdminUser(int userId) {
    return userId == 0;
  }

  /** getUserHandle: the user of a serial number; user 0's is 0, none other exists. */
  public int getUserHandle(int userSerialNumber) {
    return userSerialNumber == 0 ? 0 : -1;
  }

  /** isHeadlessSystemUserMode: the system user is a full user, as on a phone. */
  public boolean isHeadlessSystemUserMode() {
    return false;
  }

  /** UserManagerService.isQuietModeEnabled: a managed profile put to rest; the device has its one user. */
  @Override
  public boolean isQuietModeEnabled(int userId) {
    return false;
  }

  /** isSameProfileGroup: each user with itself; no other exists. */
  public boolean isSameProfileGroup(int userId, int otherUserId) {
    return userId == otherUserId;
  }

  /** getProfileParent: user 0 is not a profile, it has no parent. */
  public android.content.pm.UserInfo getProfileParent(int userId) {
    return null;
  }
}
