package aa.host.services;

import android.hardware.fingerprint.FingerprintAuthenticateOptions;
import android.hardware.fingerprint.IFingerprintService;
import android.hardware.fingerprint.IFingerprintServiceReceiver;
import android.os.Binder;
import android.os.IBinder;
import java.util.ArrayList;
import java.util.List;

/**
 * The "fingerprint" service (FingerprintService of Android 17) without a sensor: nothing detected, nothing enrolled, and a
 * request is refused (-1) without a word, as there. A phone without a sensor often has no such service at all, and applications
 * get no FingerprintManager; here those that do not expect that do not crash.
 */
public final class FingerprintService extends IFingerprintService.Stub {
  private final PackageService packages;

  public FingerprintService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  private boolean holds(String permission) {
    int uid = Binder.getCallingUid();
    return uid == 0 || uid % 100000 == 1000 || packages.checkUidPermission(permission, uid) == 0;
  }

  private void enforce(String permission) {
    if (!holds(permission)) throw new SecurityException("Must have " + permission + " permission.");
  }

  /** canUseFingerprint. */
  private void checkPermission() {
    if (!holds("android.permission.USE_FINGERPRINT")) enforce("android.permission.USE_BIOMETRIC");
  }

  @Override
  public long authenticate(IBinder token, long operationId, IFingerprintServiceReceiver receiver,
      FingerprintAuthenticateOptions options) {
    checkPermission();
    android.util.Log.w("FingerprintService", "Null provider for authenticate");
    return -1;
  }

  @Override
  public List<?> getSensorPropertiesInternal(String opPackageName) {
    if (!holds("android.permission.USE_BIOMETRIC_INTERNAL")) enforce("android.permission.TEST_BIOMETRIC");
    return new ArrayList<>();
  }

  @Override
  public List<?> getEnrolledFingerprints(int userId, String opPackageName, String attributionTag) {
    checkPermission();
    return new ArrayList<>();
  }

  @Override
  public boolean hasEnrolledFingerprintsDeprecated(int userId, String opPackageName, String attributionTag) {
    checkPermission();
    return false;
  }

  @Override
  public boolean isHardwareDetectedDeprecated(String opPackageName, String attributionTag) {
    checkPermission();
    return false;
  }
}
