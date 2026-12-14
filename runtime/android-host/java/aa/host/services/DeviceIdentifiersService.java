package aa.host.services;

/**
 * The "device_identifiers" service (DeviceIdentifiersPolicyService): Build.getSerial. The
 * serial number (ro.serialno) goes to a caller that may read device identifiers
 * (TelephonyPermissions.checkCallingOrSelfReadDeviceIdentifiers: READ_PRIVILEGED_PHONE_STATE,
 * the system); another one gets Build.UNKNOWN, or a SecurityException when it targets Android 10
 * or later. Carrier privileges, device owners and the appop of identifier access do not exist
 * here.
 */
public final class DeviceIdentifiersService extends android.os.IDeviceIdentifiersPolicyService.Stub {
  private final PackageService packages;

  public DeviceIdentifiersService(PackageService packages) {
    this.packages = packages;
  }

  public String getSerial() {
    return serialFor(null);
  }

  public String getSerialForPackage(String callingPackage, String callingFeatureId) {
    int uid = android.os.Binder.getCallingUid();
    if (callingPackage != null && !java.util.Arrays.asList(nonNull(packages.getPackagesForUid(uid))).contains(callingPackage)) {
      throw new SecurityException("Package " + callingPackage + " does not belong to " + uid);
    }
    return serialFor(callingPackage);
  }

  private static String[] nonNull(String[] names) {
    return names == null ? new String[0] : names;
  }

  private String serialFor(String callingPackage) {
    int uid = android.os.Binder.getCallingUid();
    boolean allowed = uid == 0 || uid == 1000
        || packages.checkUidPermission("android.permission.READ_PRIVILEGED_PHONE_STATE", uid) == 0;
    if (allowed) return (String) aa.host.Reflect.callStatic(aa.host.Reflect.type("android.os.SystemProperties"), "get", "ro.serialno", "unknown");
    int target = callingPackage == null ? 10000 : packages.getTargetSdkVersion(callingPackage);
    if (target >= 29 || target < 0) {
      throw new SecurityException("getSerial: The uid " + uid + " does not meet the requirements to access device identifiers.");
    }
    return "unknown";
  }
}
