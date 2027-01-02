package aa.host.services;

import aa.host.Reflect;
import android.os.Binder;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.TreeSet;

/**
 * The "deviceidle" service: the power-save allow lists of DeviceIdleController
 * (android-17.0.0_r1). The system lists are SystemConfig's &lt;allow-in-power-save&gt; and
 * &lt;allow-in-power-save-except-idle&gt; of the image's sysconfig and permissions files,
 * kept for the packages installed (the running application only here), as onStart does. The
 * user's list starts empty and changes need DEVICE_POWER, which only the system holds. The PC
 * never goes idle: no doze state, no temporary allowances. The same files give
 * AppRestrictionController its &lt;bg-restriction-exemption&gt; packages, and the location service its
 * &lt;allow-unthrottled-location&gt; ones.
 */
public final class DeviceIdleService extends android.os.IDeviceIdleController.Stub {
  private static final int END_DOCUMENT = 1;
  private static final int START_TAG = 2;
  private static final String[] CONFIG_DIRS = {
      "/system/etc/sysconfig", "/system/etc/permissions", "/system/system_ext/etc/sysconfig",
      "/system/system_ext/etc/permissions", "/system/product/etc/sysconfig", "/system/product/etc/permissions"};

  private final PackageService packages;
  private TreeSet<String> powerSave;
  private TreeSet<String> powerSaveExceptIdle;
  private final TreeSet<String> bgRestrictionExempted = new TreeSet<>();
  private final TreeSet<String> unthrottledLocation = new TreeSet<>();
  private final TreeSet<String> user = new TreeSet<>();

  public DeviceIdleService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    packages.changes.onRemoval(r -> {
      synchronized (this) {
        user.remove(r.packageName);  // removePowerSaveWhitelistAppInternal
      }
    });
  }

  /** SystemConfig.readPermissionsFromXml for the two allow lists; DeviceIdleController keeps installed packages. */
  private synchronized void load() {
    if (powerSave != null) return;
    TreeSet<String> all = new TreeSet<>();
    TreeSet<String> exceptIdle = new TreeSet<>();
    for (String dir : CONFIG_DIRS) {
      File[] files = new File(dir).listFiles();
      if (files == null) continue;
      java.util.Arrays.sort(files);
      for (File f : files) {
        if (!f.getName().endsWith(".xml")) continue;
        try (FileReader in = new FileReader(f)) {
          org.xmlpull.v1.XmlPullParser parser =
              (org.xmlpull.v1.XmlPullParser) Reflect.callStatic(Reflect.type("android.util.Xml"), "newPullParser");
          parser.setInput(in);
          for (int e = parser.next(); e != END_DOCUMENT; e = parser.next()) {
            if (e != START_TAG) continue;
            String pkg = parser.getAttributeValue(null, "package");
            if (pkg == null) continue;
            if ("allow-in-power-save".equals(parser.getName())) all.add(pkg);
            if ("allow-in-power-save-except-idle".equals(parser.getName())) exceptIdle.add(pkg);
            if ("bg-restriction-exemption".equals(parser.getName())) bgRestrictionExempted.add(pkg);
            if ("allow-unthrottled-location".equals(parser.getName())) unthrottledLocation.add(pkg);
          }
        } catch (IOException | org.xmlpull.v1.XmlPullParserException e) {
          System.err.println("W/SystemConfig: Got exception parsing permissions. " + e);
        }
      }
    }
    powerSave = new TreeSet<>();
    powerSaveExceptIdle = new TreeSet<>();
    for (String p : exceptIdle) if (packages.getPackageUid(p, 0, 0) != -1) powerSaveExceptIdle.add(p);
    for (String p : all) {
      if (packages.getPackageUid(p, 0, 0) == -1) continue;
      powerSaveExceptIdle.add(p);
      powerSave.add(p);
    }
  }

  /** AppRestrictionController.isOnSystemDeviceIdleAllowlist: either system list, by app id. */
  synchronized boolean isSystemAllowlisted(int uid) {
    load();
    return contains(appIds(array(powerSave, powerSaveExceptIdle)), uid);
  }

  /** AppRestrictionController.isOnDeviceIdleAllowlist, for what the user added. */
  synchronized boolean isUserAllowlisted(int uid) {
    return contains(getAppIdUserWhitelist(), uid);
  }

  /** AppRestrictionController.isExemptedFromSysConfig. */
  synchronized boolean isBgRestrictionExempted(String pkg) {
    load();
    return bgRestrictionExempted.contains(pkg);
  }

  /** SystemConfig.getAllowUnthrottledLocation. */
  synchronized boolean isLocationUnthrottled(String pkg) {
    load();
    return unthrottledLocation.contains(pkg);
  }

  private static boolean contains(int[] sortedAppIds, int uid) {
    return java.util.Arrays.binarySearch(sortedAppIds, uid % 100000) >= 0;
  }

  private static String[] array(TreeSet<String> a, TreeSet<String> b) {
    TreeSet<String> out = new TreeSet<>(a);
    if (b != null) out.addAll(b);
    return out.toArray(new String[0]);
  }

  private int[] appIds(String[] names) {
    TreeSet<Integer> ids = new TreeSet<>();
    for (String n : names) {
      int uid = packages.getPackageUid(n, 0, 0);
      if (uid != -1) ids.add(uid % 100000);
    }
    int[] out = new int[ids.size()];
    int i = 0;
    for (int id : ids) out[i++] = id;
    return out;
  }

  public synchronized String[] getSystemPowerWhitelist() {
    load();
    return array(powerSave, null);
  }

  public synchronized String[] getSystemPowerWhitelistExceptIdle() {
    load();
    return array(powerSaveExceptIdle, null);
  }

  public synchronized String[] getUserPowerWhitelist() {
    return array(user, null);
  }

  public synchronized String[] getFullPowerWhitelist() {
    load();
    return array(powerSave, user);
  }

  public synchronized String[] getFullPowerWhitelistExceptIdle() {
    load();
    return array(powerSaveExceptIdle, user);
  }

  public synchronized String[] getRemovedSystemPowerWhitelistApps() {
    return new String[0];
  }

  public synchronized int[] getAppIdWhitelist() {
    return appIds(getFullPowerWhitelist());
  }

  public synchronized int[] getAppIdWhitelistExceptIdle() {
    return appIds(getFullPowerWhitelistExceptIdle());
  }

  public synchronized int[] getAppIdUserWhitelist() {
    return appIds(getUserPowerWhitelist());
  }

  public synchronized int[] getAppIdTempWhitelist() {
    return new int[0];
  }

  public synchronized boolean isPowerSaveWhitelistApp(String name) {
    load();
    return powerSave.contains(name) || user.contains(name);
  }

  public synchronized boolean isPowerSaveWhitelistExceptIdleApp(String name) {
    load();
    return powerSaveExceptIdle.contains(name) || user.contains(name);
  }

  /** Context.enforceCallingOrSelfPermission(DEVICE_POWER, null): the system only. */
  private static void enforceDevicePower() {
    int uid = Binder.getCallingUid();
    if (uid == 1000 || uid == 0) return;
    throw new SecurityException("Neither user " + uid + " nor current process has android.permission.DEVICE_POWER.");
  }

  public synchronized void addPowerSaveWhitelistApp(String name) {
    enforceDevicePower();
    if (packages.getPackageUid(name, 0, 0) != -1) user.add(name);
  }

  public synchronized int addPowerSaveWhitelistApps(List packageNames) {
    enforceDevicePower();
    int added = 0;
    for (Object o : packageNames) {
      String name = (String) o;
      if (packages.getPackageUid(name, 0, 0) != -1 && user.add(name)) added++;
    }
    return added;
  }

  public synchronized void removePowerSaveWhitelistApp(String name) {
    enforceDevicePower();
    user.remove(name);
  }

  public void exitIdle(String reason) {
    enforceDevicePower();
  }
}
