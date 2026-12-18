package aa.host.services;

import android.content.pm.verify.domain.IDomainVerificationManager;
import android.os.Binder;

/**
 * The "domain_verification" service (DomainVerificationService of Android 17), as far as the
 * domain verification agent asks it: the packages whose intent filters declare autoVerify, which
 * the agent (GmsCore's statement service on a GMS image, holder of DOMAIN_VERIFICATION_AGENT)
 * then verifies. Here the installed application is the one package considered; the image's
 * packages are not scanned for their filters.
 *
 * Not done: recording verification results, user selections, link handling.
 */
public final class DomainVerificationService extends IDomainVerificationManager.Stub {
  private final PackageService packages;

  public DomainVerificationService(PackageService packages) {
    this.packages = packages;
  }

  /** DomainVerificationEnforcer.assertApprovedVerifier: the agent (DOMAIN_VERIFICATION_AGENT) only. */
  private void assertApprovedVerifier() {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000) return;
    if (packages.checkUidPermission("android.permission.DOMAIN_VERIFICATION_AGENT", uid) != 0) {
      throw new SecurityException("Caller " + uid + " is not allowed to query domain verification state");
    }
  }

  public java.util.List queryValidVerificationPackageNames() {
    assertApprovedVerifier();
    return packages.autoVerifyPackages();
  }
}
