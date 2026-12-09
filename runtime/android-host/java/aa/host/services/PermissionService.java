package aa.host.services;

import aa.host.Reflect;
import android.content.pm.PermissionInfo;
import android.permission.IPermissionManager;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The "permissionmgr" service (ADR-006 J3). Permission state is the package service's: the
 * permissions the manifest requests are granted. No split permissions are declared (the device
 * configuration's split-permission list is not read yet).
 *
 * <p>The permission registry (PermissionRegistry) holds the platform's permissions, read from the
 * &lt;permission&gt; elements of framework-res's manifest as ParsedPermissionUtils.parsePermission
 * reads them (name, label, description, icon, group, protection level fixed by
 * PermissionInfo.fixProtectionLevel, flags with the restricted ones kept for the platform's
 * runtime permissions only, background permission, request, maxSdkVersion), and the application's
 * own. getPermissionInfo answers as Permission.generatePermissionInfo (FLAG_INSTALLED, protection
 * flags hidden from applications targeting before O except for signature permissions).
 */
public final class PermissionService extends IPermissionManager.Stub {
  private static final String ANDROID_NS = "http://schemas.android.com/apk/res/android";
  private static final int END_DOCUMENT = 1;
  private static final int START_TAG = 2;
  private static final int PROTECTION_NORMAL = 0;
  private static final int PROTECTION_DANGEROUS = 1;
  private static final int PROTECTION_SIGNATURE = 2;
  private static final int PROTECTION_INTERNAL = 4;
  private static final int PROTECTION_MASK_BASE = 0xf;
  private static final int FLAG_HARD_RESTRICTED = 4;
  private static final int FLAG_SOFT_RESTRICTED = 8;
  private static final int FLAG_INSTALLED = 1 << 30;
  private static final int PROTECTION_FLAG_APPOP = 0x40;
  private static final int PROTECTION_FLAG_INSTANT = 0x1000;
  private static final int PROTECTION_FLAG_RUNTIME_ONLY = 0x2000;
  private static final int SDK_INT = 37;
  private static final int O = 26;

  private final PackageService packages;
  private Map<String, PermissionInfo> registry;

  public PermissionService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  @Override
  public List getSplitPermissions(boolean upgrade) {
    return new ArrayList<>();
  }

  @Override
  public int checkPermission(String packageName, String permissionName, String persistentDeviceId, int userId) {
    return packages.checkPermission(permissionName, packageName, userId);
  }

  @Override
  public int checkUidPermission(int uid, String permissionName, int deviceId) {
    return packages.checkUidPermission(permissionName, uid);
  }

  /** PermissionManagerServiceImpl.getPermissionInfo: null for a permission nobody declares. */
  @Override
  public PermissionInfo getPermissionInfo(String permName, String opPackageName, int flags) {
    PermissionInfo declared = registry().get(permName);
    if (declared == null) return null;
    int targetSdk = opPackageName == null || packages.getPackageUid(opPackageName, 0, 0) == -1
        ? SDK_INT : packages.getTargetSdkVersion(opPackageName);
    // Permission.generatePermissionInfo.
    PermissionInfo out = new PermissionInfo(declared);
    if ((flags & 0x80) == 0) out.metaData = null;  // GET_META_DATA
    out.flags |= FLAG_INSTALLED;
    int protection = declared.protectionLevel & PROTECTION_MASK_BASE;
    out.protectionLevel = targetSdk >= O || protection == PROTECTION_SIGNATURE ? declared.protectionLevel : protection;
    return out;
  }

  private synchronized Map<String, PermissionInfo> registry() {
    if (registry != null) return registry;
    Map<String, PermissionInfo> map = new HashMap<>();
    readPlatformPermissions(map);
    for (PermissionInfo p : packages.declaredPermissions()) map.putIfAbsent(p.name, p);
    registry = map;
    return map;
  }

  /** The &lt;permission&gt; elements of /system/framework/framework-res.apk (package "android"). */
  private static void readPlatformPermissions(Map<String, PermissionInfo> map) {
    Object assets = Reflect.callStatic(Reflect.type("android.content.res.ApkAssets"), "loadFromPath",
        "/system/framework/framework-res.apk");
    try {
      org.xmlpull.v1.XmlPullParser parser =
          (org.xmlpull.v1.XmlPullParser) Reflect.call(assets, "openXml", "AndroidManifest.xml");
      for (int event = parser.next(); event != END_DOCUMENT; event = parser.next()) {
        if (event != START_TAG || !"permission".equals(parser.getName())) continue;
        PermissionInfo p = parsePermission(parser);
        if (p != null) map.putIfAbsent(p.name, p);
      }
    } catch (org.xmlpull.v1.XmlPullParserException | java.io.IOException e) {
      throw new IllegalStateException("[AnyAndroid] manifeste de framework-res illisible", e);
    } finally {
      Reflect.call(assets, "close");
    }
  }

  private static int resource(Object parser, String attr) {
    return (Integer) Reflect.call(parser, "getAttributeResourceValue", ANDROID_NS, attr, 0);
  }

  private static int integer(Object parser, String attr, int def) {
    return (Integer) Reflect.call(parser, "getAttributeIntValue", ANDROID_NS, attr, def);
  }

  /** ParsedPermissionUtils.parsePermission and ParsedComponentUtils.parseComponent for "android". */
  private static PermissionInfo parsePermission(org.xmlpull.v1.XmlPullParser parser) {
    String name = parser.getAttributeValue(ANDROID_NS, "name");
    if (name == null || name.isEmpty()) return null;
    int maxSdkVersion = integer(parser, "maxSdkVersion", -1);
    if (maxSdkVersion != -1 && maxSdkVersion < SDK_INT) return null;
    String background = parser.getAttributeValue(ANDROID_NS, "backgroundPermission");
    PermissionInfo p = background != null ? new PermissionInfo(background) : new PermissionInfo();
    p.name = name.trim();
    p.packageName = "android";
    int icon = resource(parser, "icon");
    if (icon != 0) p.icon = icon;
    p.descriptionRes = resource(parser, "description");
    int label = resource(parser, "label");
    if (label != 0) {
      p.labelRes = label;
    } else {
      String literal = parser.getAttributeValue(ANDROID_NS, "label");
      if (literal != null) p.nonLocalizedLabel = literal;
    }
    p.group = parser.getAttributeValue(ANDROID_NS, "permissionGroup");
    p.requestRes = resource(parser, "request");
    p.flags = integer(parser, "permissionFlags", 0);
    p.protectionLevel = PermissionInfo.fixProtectionLevel(integer(parser, "protectionLevel", PROTECTION_NORMAL));
    // The restricted flags only stand for the platform's runtime permissions.
    if ((p.protectionLevel & PROTECTION_MASK_BASE) != PROTECTION_DANGEROUS) {
      p.flags &= ~(FLAG_HARD_RESTRICTED | FLAG_SOFT_RESTRICTED);
    }
    int otherFlags = (p.protectionLevel & ~PROTECTION_MASK_BASE)
        & ~(PROTECTION_FLAG_APPOP | PROTECTION_FLAG_INSTANT | PROTECTION_FLAG_RUNTIME_ONLY);
    int base = p.protectionLevel & PROTECTION_MASK_BASE;
    if (otherFlags != 0 && base != PROTECTION_SIGNATURE && base != PROTECTION_INTERNAL) return null;
    return p;
  }
}
