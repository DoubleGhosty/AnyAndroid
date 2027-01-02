package android.hardware.fingerprint;

public interface IFingerprintService {
  abstract class Stub extends android.os.Binder implements IFingerprintService {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  long authenticate(android.os.IBinder token, long operationId, IFingerprintServiceReceiver receiver,
      FingerprintAuthenticateOptions options);

  java.util.List getSensorPropertiesInternal(String opPackageName);

  java.util.List getEnrolledFingerprints(int userId, String opPackageName, String attributionTag);

  boolean hasEnrolledFingerprintsDeprecated(int userId, String opPackageName, String attributionTag);

  boolean isHardwareDetectedDeprecated(String opPackageName, String attributionTag);
}
