package aa.host.services;

/**
 * The "supervision" service of Android 16 (SupervisionService): no user is supervised, as on a
 * phone whose owner set up no parental supervision. No supervision application is active, no
 * supervision credential is set, no policy applies and no approval activity exists. Changing
 * these (enabling supervision, policies, recovery information) is the supervision
 * application's business and is not done here.
 */
public final class SupervisionService extends android.app.supervision.ISupervisionManager.Stub {
  public boolean isSupervisionEnabledForUser(int userId) {
    return false;
  }

  public String getActiveSupervisionAppPackage(int userId) {
    return null;
  }

  public boolean hasSupervisionCredentials() {
    return false;
  }

  public boolean canLaunchPinRecovery(int userId) {
    return false;
  }

  public boolean hasValidRecoveryMethod(int userId) {
    return false;
  }

  public boolean shouldAllowBypassingSupervisionRoleQualification() {
    return false;
  }

  /** createConfirmSupervisionCredentialsIntent: none without supervision credentials. */
  public android.content.Intent createConfirmSupervisionCredentialsIntent(int userId) {
    return null;
  }

  public java.util.List<Object> getPolicies(int userId) {
    return new java.util.ArrayList<>();
  }

  public java.util.List<Object> getUsersThatRequirePlatformCredential() {
    return new java.util.ArrayList<>();
  }

  public java.util.List<Object> querySupervisionApprovalActivities(int userId) {
    return new java.util.ArrayList<>();
  }
}
