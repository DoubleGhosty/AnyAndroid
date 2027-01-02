package aa.host.services;

import android.service.gatekeeper.IGateKeeperService;

/**
 * gatekeeperd's "android.service.gatekeeper.IGateKeeperService": the user has a secure user id
 * while the device has a credential (DeviceCredential); without one, keys bound to user
 * authentication cannot be made (KeyStore2ParameterUtils.getRootSid: "Secure lock screen must be
 * enabled"). Enrolment and verification are not implemented: Windows has the credential.
 */
public final class GateKeeperService extends IGateKeeperService.Stub {
  public static final String NAME = "android.service.gatekeeper.IGateKeeperService";

  /** getSecureUserId: 0 without a credential. */
  public long getSecureUserId(int uid) {
    return uid == 0 ? DeviceCredential.secureUserId() : 0;
  }

  /** clearSecureUserId: nothing enrolled, nothing to clear. */
  public void clearSecureUserId(int uid) {}

  /** reportDeviceSetupComplete: the device is set up from the start here. */
  public void reportDeviceSetupComplete() {}
}
