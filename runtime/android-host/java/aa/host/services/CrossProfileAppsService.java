package aa.host.services;

import android.os.Binder;
import java.util.ArrayList;
import java.util.List;

/**
 * The "crossprofileapps" service: CrossProfileAppsServiceImpl (android-17.0.0_r1) on a device
 * with a single user and no work profile. There is no profile to target, so the lists are
 * empty and no interaction across profiles can be requested or done.
 */
public final class CrossProfileAppsService extends android.content.pm.ICrossProfileApps.Stub {
  private final PackageService packages;

  public CrossProfileAppsService(PackageService packages) {
    this.packages = packages;
  }

  /** verifyCallingPackage: AppOpsManager.checkPackage. */
  private void verifyCallingPackage(String callingPackage) {
    int uid = Binder.getCallingUid();
    if (callingPackage == null || packages.getPackageUid(callingPackage, 0, 0) != uid) {
      throw new SecurityException("Package " + callingPackage + " does not belong to " + uid);
    }
  }

  public List getTargetUserProfiles(String callingPackage) {
    verifyCallingPackage(callingPackage);
    return new ArrayList<>();
  }

  public boolean canRequestInteractAcrossProfiles(String callingPackage) {
    verifyCallingPackage(callingPackage);
    return false;
  }

  public boolean canInteractAcrossProfiles(String callingPackage) {
    verifyCallingPackage(callingPackage);
    return false;
  }
}
