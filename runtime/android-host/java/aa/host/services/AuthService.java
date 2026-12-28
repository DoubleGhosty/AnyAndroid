package aa.host.services;

import android.hardware.biometrics.IAuthService;
import android.os.Binder;

/**
 * The "auth" service (AuthService and BiometricService of Android 17) of a device without
 * biometric sensors (no fingerprint, face or iris HAL) and without a secure lock screen (the
 * lock_settings service sets none): what BiometricManager asks.
 *
 * Not done: authentication sessions (authenticate), sensor properties, enrolment.
 */
public final class AuthService extends IAuthService.Stub {
  /** BiometricManager.Authenticators. */
  private static final int DEVICE_CREDENTIAL = 0x8000, BIOMETRIC_MASK = 0x7fff, IDENTITY_CHECK = 0x10000,
      DEVICE_CREDENTIAL_AND_IDENTITY_CHECK = 0x20000;
  /** BiometricManager.BIOMETRIC_ERROR_NONE_ENROLLED, _NO_HARDWARE, _IDENTITY_CHECK_NOT_ACTIVE. */
  private static final int ERROR_NONE_ENROLLED = 11, ERROR_NO_HARDWARE = 12, ERROR_IDENTITY_CHECK_NOT_ACTIVE = 20;

  private final PackageService packages;

  public AuthService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  /**
   * AuthService.checkPermission: USE_FINGERPRINT, else enforceCallingOrSelfPermission(USE_BIOMETRIC,
   * "Must have USE_BIOMETRIC permission").
   */
  private void checkPermission() {
    int uid = Binder.getCallingUid();
    if (uid == 1000 || uid == 0) return;
    if (packages.checkUidPermission("android.permission.USE_FINGERPRINT", uid) == 0) return;
    if (packages.checkUidPermission("android.permission.USE_BIOMETRIC", uid) != 0) {
      throw new SecurityException("Must have USE_BIOMETRIC permission: Neither user " + uid
          + " nor current process has android.permission.USE_BIOMETRIC.");
    }
  }

  /**
   * canAuthenticate (PreAuthInfo.getInternalStatus): Identity Check asked for, which is off (it needs
   * a biometric sensor and the user's consent): BIOMETRIC_ERROR_IDENTITY_CHECK_NOT_ACTIVE;
   * biometrics asked for, with no sensor at all: BIOMETRIC_ERROR_NO_HARDWARE; the device credential
   * asked for (alone or with biometrics), none set: BIOMETRIC_ERROR_NONE_ENROLLED.
   */
  public int canAuthenticate(String opPackageName, int userId, int authenticators, int displayId) {
    checkPermission();
    if ((authenticators & (IDENTITY_CHECK | DEVICE_CREDENTIAL_AND_IDENTITY_CHECK)) != 0) return ERROR_IDENTITY_CHECK_NOT_ACTIVE;
    boolean credential = (authenticators & DEVICE_CREDENTIAL) != 0;
    boolean biometric = (authenticators & BIOMETRIC_MASK) != 0;
    if (credential) return ERROR_NONE_ENROLLED;
    if (biometric) return ERROR_NO_HARDWARE;
    throw new IllegalArgumentException("Invalid authenticator configuration: " + authenticators);
  }

  /**
   * getAuthenticatorIds: the ids of the strong sensors with an enrolment (BiometricService): no
   * sensor, none. Keystore asks from the applications, so their own user needs no permission.
   */
  @Override
  public long[] getAuthenticatorIds(int userId) {
    int uid = Binder.getCallingUid();
    String permission = "android.permission.USE_BIOMETRIC_INTERNAL";
    if (userId != 0 && uid != 0 && uid != 1000 && packages.checkUidPermission(permission, uid) != 0) {
      throw new SecurityException("Must have " + permission + " permission.: Neither user " + uid
          + " nor current process has " + permission + ".");
    }
    return new long[0];
  }
}
