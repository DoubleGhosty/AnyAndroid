package aa.host.services;

import android.content.ContentResolver;
import android.content.res.Resources;
import android.os.Binder;
import android.provider.Settings;

/** What the services of the clock and of the time zone share: their permissions, their settings, the image's configuration. */
final class DeviceTime {
  static final String MANAGE = "android.permission.MANAGE_TIME_AND_ZONE_DETECTION";
  static final String SUGGEST_MANUAL = "android.permission.SUGGEST_MANUAL_TIME_AND_ZONE";
  static final String SUGGEST_TELEPHONY = "android.permission.SUGGEST_TELEPHONY_TIME_AND_ZONE";
  static final String SUGGEST_EXTERNAL = "android.permission.SUGGEST_EXTERNAL_TIME";

  // android.app.time.Capabilities.
  static final int NOT_SUPPORTED = 10;
  static final int NOT_ALLOWED = 20;
  static final int NOT_APPLICABLE = 30;
  static final int POSSESSED = 40;

  private final PackageService packages;

  DeviceTime(PackageService packages) {
    this.packages = packages;
  }

  /** Context.enforceCallingPermission. */
  void enforce(String permission, String message) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == 0) return;
    throw new SecurityException(message + ": uid " + uid + " does not have " + permission + ".");
  }

  void enforceManage() {
    enforce(MANAGE, "manage time and time zone detection");
  }

  void enforceSuggestManual() {
    enforce(SUGGEST_MANUAL, "suggest manual time and time zone");
  }

  void enforceSuggestTelephony() {
    enforce(SUGGEST_TELEPHONY, "suggest telephony time and time zone");
  }

  boolean hasTelephony() {
    return packages.hasSystemFeature("android.hardware.telephony", 0);
  }

  static boolean config(String name) {
    Resources res = Resources.getSystem();
    int id = res.getIdentifier(name, "bool", "android");
    return id != 0 && res.getBoolean(id);
  }

  private static ContentResolver resolver() {
    return (ContentResolver) aa.host.Reflect.call(android.app.ActivityThread.currentSystemContext(), "getContentResolver");
  }

  /** A global setting, read and written as system_server does. */
  static boolean setting(String name, boolean byDefault) {
    long token = Binder.clearCallingIdentity();
    try {
      return Settings.Global.getInt(resolver(), name, byDefault ? 1 : 0) > 0;
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }

  static void set(String name, boolean value) {
    long token = Binder.clearCallingIdentity();
    try {
      Settings.Global.putInt(resolver(), name, value ? 1 : 0);
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }
}
