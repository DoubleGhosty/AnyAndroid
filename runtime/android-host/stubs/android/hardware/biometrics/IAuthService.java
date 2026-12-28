package android.hardware.biometrics;

public interface IAuthService {
  abstract class Stub extends android.os.Binder implements IAuthService {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  long[] getAuthenticatorIds(int userId);
}
