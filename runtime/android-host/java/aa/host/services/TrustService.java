package aa.host.services;

/**
 * The "trust" service (TrustManagerService), which KeyguardManager needs to exist: the device is
 * secure when it has a credential (DeviceCredential), but never locked, as it has no lock screen;
 * no trust agent manages it, no active unlock runs. Reports of unlock attempts,
 * listeners and biometric events change nothing: there is no keyguard to update.
 */
public final class TrustService extends android.app.trust.ITrustManager.Stub {
  public TrustService() {
    super(LocalPermissionEnforcer.INSTANCE);
  }

  public boolean isDeviceSecure(int userId, int deviceId) {
    return DeviceCredential.isSet();
  }

  public boolean isDeviceLocked(int userId, int deviceId) {
    return false;
  }

  public boolean isTrustUsuallyManaged(int userId) {
    return false;
  }

  public boolean isActiveUnlockRunning(int userId) {
    return false;
  }

  public boolean isInSignificantPlace() {
    return false;
  }

  public void reportUnlockAttempt(boolean successful, int userId) {}

  public void reportUserRequestedUnlock(int userId, boolean dismissKeyguard) {}

  public void reportUserMayRequestUnlock(int userId) {}

  public void reportUnlockLockout(int timeoutMs, int userId) {}

  public void reportEnabledTrustAgentsChanged(int userId) {}

  public void reportKeyguardShowingChanged() {}

  public void setDeviceLockedForUser(int userId, boolean locked) {}

  public void registerTrustListener(android.app.trust.ITrustListener listener) {}

  public void unregisterTrustListener(android.app.trust.ITrustListener listener) {}
}
