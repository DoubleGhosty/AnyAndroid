package android.hardware.biometrics;

public interface IAuthService {
  abstract class Stub extends android.os.Binder implements IAuthService {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  long authenticate(android.os.IBinder token, long sessionId, int userId, IBiometricServiceReceiver receiver,
      String opPackageName, PromptInfo promptInfo);

  void cancelAuthentication(android.os.IBinder token, String opPackageName, long requestId);

  int canAuthenticate(String opPackageName, int userId, int authenticators, int displayId);

  boolean hasEnrolledBiometrics(int userId, String opPackageName);

  long[] getAuthenticatorIds(int userId);

  long getLastAuthenticationTime(int userId, int authenticators);

  java.util.List getSensorProperties(String opPackageName);

  CharSequence getButtonLabel(int userId, String opPackageName, int authenticators, int displayId);

  CharSequence getPromptMessage(int userId, String opPackageName, int authenticators, int displayId);

  CharSequence getSettingName(int userId, String opPackageName, int authenticators);
}
