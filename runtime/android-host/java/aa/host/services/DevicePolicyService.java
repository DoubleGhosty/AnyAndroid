package aa.host.services;

import android.app.admin.FactoryResetProtectionPolicy;
import android.app.admin.ParcelableResource;
import android.content.ComponentName;
import android.os.Bundle;
import android.os.UserHandle;
import java.util.ArrayList;
import java.util.List;

/**
 * The "device_policy" service (DevicePolicyManagerService) of a provisioned, unmanaged device:
 * no device or profile owner, no active admin, no policy (no password requirement, no
 * restriction, nothing disabled), no updated resource (getString and getDrawable null: the
 * framework's defaults). DevicePolicyManagerService's caller checks are not made: every answer
 * is the absence of policy, which reveals nothing.
 */
public final class DevicePolicyService extends android.app.admin.IDevicePolicyManager.Stub {
  public int getPasswordQuality(ComponentName who, int userHandle, boolean parent) {
    return 0;  // PASSWORD_QUALITY_UNSPECIFIED
  }

  public int getPasswordComplexity(boolean parent) {
    return 0;  // PASSWORD_COMPLEXITY_NONE
  }

  public int getAggregatedPasswordComplexityForUser(int userId, boolean deviceWideOnly) {
    return 0;
  }

  public int getProfileWithMinimumFailedPasswordsForWipe(int userHandle, boolean parent) {
    return -10000;  // UserHandle.USER_NULL
  }

  public long getMaximumTimeToLock(ComponentName who, int userHandle, boolean parent) {
    return 0;
  }

  public FactoryResetProtectionPolicy getFactoryResetProtectionPolicy(ComponentName who) {
    return null;
  }

  public boolean isFactoryResetProtectionPolicySupported() {
    return false;
  }

  public int getStorageEncryptionStatus(String callerPackage, int userHandle) {
    return 5;  // ENCRYPTION_STATUS_ACTIVE_PER_USER (file-based encryption)
  }

  public boolean getScreenCaptureDisabled(ComponentName who, int userHandle, boolean parent) {
    return false;
  }

  public int getKeyguardDisabledFeatures(ComponentName who, int userHandle, boolean parent) {
    return 0;
  }

  /**
   * getAccountTypesWithManagementDisabled: the account types an admin forbids to add or remove
   * (DevicePolicyManagerService, accountTypesWithManagementDisabled of each admin): none, as no
   * admin is active.
   */
  public String[] getAccountTypesWithManagementDisabled(String callerPackageName) {
    return new String[0];
  }

  public String[] getAccountTypesWithManagementDisabledAsUser(int userId, String callerPackageName, boolean parent) {
    return new String[0];
  }

  public boolean isAdminActive(ComponentName policyReceiver, int userHandle) {
    return false;
  }

  public List<ComponentName> getActiveAdmins(int userHandle) {
    return null;  // DevicePolicyManagerService: null when the user has no admin
  }

  public ComponentName getDeviceOwnerComponent(boolean callingUserOnly) {
    return null;
  }

  public ComponentName getDeviceOwnerComponentOnUser(int userId) {
    return null;
  }

  public boolean hasDeviceOwner() {
    return false;
  }

  public String getDeviceOwnerName() {
    return null;
  }

  public boolean isDeviceManaged(String packageName) {
    return false;
  }

  public ComponentName getProfileOwnerAsUser(int userHandle) {
    return null;
  }

  public String getProfileOwnerName(int userHandle) {
    return null;
  }

  public boolean isOrganizationOwnedDeviceWithManagedProfile() {
    return false;
  }

  public boolean isPackageSuspended(ComponentName admin, String callerPackage, String packageName) {
    return false;
  }

  public String getAlwaysOnVpnPackage(ComponentName who) {
    return null;
  }

  public String getAlwaysOnVpnPackageForUser(int userHandle) {
    return null;
  }

  public Bundle getUserRestrictions(ComponentName who, String callerPackage, boolean parent) {
    return new Bundle();
  }

  public Bundle getUserRestrictionsGlobally(String callerPackage) {
    return new Bundle();
  }

  public List<String> getPermittedInputMethods(ComponentName admin, String callerPackageName, boolean parent) {
    return null;  // all allowed
  }

  public List<String> getPermittedInputMethodsAsUser(int userId) {
    return null;
  }

  public Bundle getEnforcingAdminAndUserDetails(int userId, String restriction) {
    return null;
  }

  public int getLockTaskFeatures(ComponentName who, String callerPackageName) {
    return 0;
  }

  public boolean getCrossProfileCallerIdDisabled(ComponentName who) {
    return false;
  }

  public boolean getCrossProfileCallerIdDisabledForUser(int userId) {
    return false;
  }

  public boolean getAutoTimeEnabled(ComponentName who, String callerPackageName) {
    return false;
  }

  public boolean getAutoTimeZoneEnabled(ComponentName who, String callerPackageName) {
    return false;
  }

  public boolean isManagedProfile(ComponentName admin) {
    return false;
  }

  public CharSequence getShortSupportMessage(ComponentName admin, String callerPackageName) {
    return null;
  }

  public CharSequence getShortSupportMessageForUser(ComponentName admin, int userHandle) {
    return null;
  }

  public CharSequence getOrganizationName(ComponentName admin, String callerPackageName) {
    return null;
  }

  public CharSequence getDeviceOwnerOrganizationName() {
    return null;
  }

  public CharSequence getOrganizationNameForUser(int userHandle) {
    return null;
  }

  public boolean isDeviceProvisioned() {
    return true;
  }

  public boolean isCommonCriteriaModeEnabled(ComponentName admin) {
    return false;
  }

  public int getDeviceOwnerType(ComponentName admin) {
    return 0;  // DEVICE_OWNER_TYPE_DEFAULT
  }

  public boolean isUsbDataSignalingEnabled(String callerPackage) {
    return true;
  }

  public ParcelableResource getDrawable(String drawableId, String drawableStyle, String drawableSource) {
    return null;
  }

  public ParcelableResource getString(String stringId) {
    return null;
  }

  public List<UserHandle> getPolicyManagedProfiles(UserHandle userHandle) {
    return new ArrayList<>();
  }

  public int getMtePolicy(String callerPackageName) {
    return 0;  // MTE_NOT_CONTROLLED_BY_POLICY
  }

  public int getContentProtectionPolicy(ComponentName who, String callerPackageName, int userId) {
    return 0;  // CONTENT_PROTECTION_DISABLED
  }

  public java.util.List getEnforcingAdminsForPolicy(String policyIdentifier, int userId) {
    return new ArrayList<>();
  }

  /** getSystemUpdatePolicy: the device owner's; there is none, and no permission is asked. */
  @Override
  public android.app.admin.SystemUpdatePolicy getSystemUpdatePolicy() {
    return null;
  }
}
