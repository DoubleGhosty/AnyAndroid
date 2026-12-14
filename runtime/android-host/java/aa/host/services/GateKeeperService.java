package aa.host.services;

import android.service.gatekeeper.IGateKeeperService;

/**
 * gatekeeperd's "android.service.gatekeeper.IGateKeeperService": no lock screen credential is
 * enrolled on this device (as the lock settings and trust services say), so no user has a
 * secure user id and keys bound to user authentication cannot be made
 * (KeyStore2ParameterUtils.getRootSid: "Secure lock screen must be enabled"). Enrolment and
 * verification are not implemented.
 */
public final class GateKeeperService extends IGateKeeperService.Stub {
  public static final String NAME = "android.service.gatekeeper.IGateKeeperService";

  /** getSecureUserId: 0, no credential enrolled for the user. */
  public long getSecureUserId(int uid) {
    return 0;
  }

  /** clearSecureUserId: nothing enrolled, nothing to clear. */
  public void clearSecureUserId(int uid) {}

  /** reportDeviceSetupComplete: the device is set up from the start here. */
  public void reportDeviceSetupComplete() {}
}
