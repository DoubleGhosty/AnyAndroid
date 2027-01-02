package aa.host.services;

import aa.host.Reflect;
import android.content.AttributionSource;
import android.content.AttributionSourceState;
import android.content.pm.PermissionInfo;
import android.os.Binder;
import android.os.IBinder;
import android.permission.IPermissionManager;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.WeakHashMap;

/**
 * The "permissionmgr" service (ADR-006 J3). Permission state is the package service's: the
 * permissions the manifest requests are granted. The split permissions are the image's
 * (SplitPermissions).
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
  private volatile Map<String, PermissionInfo> registry;

  public PermissionService(PackageService packages) {
    this(packages, new RuntimePermissions());
  }

  PermissionService(PackageService packages, RuntimePermissions runtime) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.runtime = runtime;
    packages.setRuntimePermissions(runtime, this::isRuntime);
    packages.changes.onRemoval(r -> {
      if (r.dataRemoved) runtime.forget(r.packageName);
    });
    packages.changes.onAnyChange(() -> SystemCaches.invalidate(PACKAGE_INFO_CACHE_API));  // checkPermission's answers
  }

  // --- Runtime permissions (PermissionService of com.android.server.permission.access) -------

  /** PackageManager.FLAG_PERMISSION_*. */
  private static final int FLAG_PERMISSION_USER_SET = 1, FLAG_PERMISSION_USER_FIXED = 2,
      FLAG_PERMISSION_POLICY_FIXED = 4, FLAG_PERMISSION_SYSTEM_FIXED = 0x10, FLAG_PERMISSION_GRANTED_BY_DEFAULT = 0x20,
      FLAG_PERMISSION_REVOKE_WHEN_REQUESTED = 0x80, FLAG_PERMISSION_APPLY_RESTRICTION = 0x4000,
      FLAGS_PERMISSION_RESTRICTION_ANY_EXEMPT = 0x3800;
  /** AppIdPermissionPolicy.NO_IMPLICIT_FLAG_PERMISSIONS. */
  private static final List<String> NO_IMPLICIT_FLAG_PERMISSIONS = java.util.Arrays.asList(
      "android.permission.ACCESS_MEDIA_LOCATION", "android.permission.ACTIVITY_RECOGNITION",
      "android.permission.READ_MEDIA_AUDIO", "android.permission.READ_MEDIA_IMAGES",
      "android.permission.READ_MEDIA_VIDEO", "android.permission.READ_MEDIA_VISUAL_USER_SELECTED");
  /** Context.PERMISSION_REQUEST_STATE_GRANTED, REQUESTABLE, UNREQUESTABLE. */
  private static final int REQUEST_STATE_GRANTED = 0, REQUEST_STATE_REQUESTABLE = 1, REQUEST_STATE_UNREQUESTABLE = 2;
  /** PermissionManager.CACHE_KEY_PACKAGE_INFO_CACHE's api: checkPermission's cache in every process. */
  private static final String PACKAGE_INFO_CACHE_API = "package_info_cache";
  private static final int PERMISSION_GRANTED = 0;

  private final RuntimePermissions runtime;
  private final java.util.List<android.permission.IOnPermissionsChangeListener> listeners = new ArrayList<>();
  /** Told of the changes: the operation of a permission follows it. */
  private volatile AppOpsService appOps;

  void setAppOps(AppOpsService service) {
    appOps = service;
  }

  /** Permission.isRuntime: a dangerous permission of the registry. */
  boolean isRuntime(String permName) {
    PermissionInfo p = registry().get(permName);
    return p != null && (p.protectionLevel & PROTECTION_MASK_BASE) == PROTECTION_DANGEROUS;
  }

  /**
   * The package whose runtime permission is changed, checked as setRuntimePermissionGranted
   * checks it: the permission is known and runtime, the package requests it. Null when the
   * change does not apply (unknown package; not the user's to change: an image's package, an
   * application targeting an API below M).
   */
  private android.content.pm.PackageParser.Package changeable(String packageName, String permName) {
    android.content.pm.PackageParser.Package p = packages.parsedPackage(packageName);
    if (p == null) {
      System.err.println("E/PermissionManager: Unknown package: " + packageName);
      return null;
    }
    PermissionInfo info = registry().get(permName);
    if (info == null) throw new IllegalArgumentException("Unknown permission: " + permName);
    if ((info.protectionLevel & PROTECTION_MASK_BASE) != PROTECTION_DANGEROUS) {
      throw new SecurityException("Permission " + permName + " requested by " + packageName
          + " is not a changeable permission type");
    }
    if (p.requestedPermissions == null || !p.requestedPermissions.contains(permName)) {
      throw new SecurityException("Package " + packageName + " has not requested permission " + permName);
    }
    return userControlled(p, permName) ? p : null;
  }

  /**
   * PackageService.isUserControlled, once the state of a permission the package has only by a split
   * is there: PermissionFlags.IMPLICIT, FLAG_PERMISSION_REVOKE_WHEN_REQUESTED
   * (AppIdPermissionPolicy.inheritImplicitPermissionStates).
   */
  private boolean userControlled(android.content.pm.PackageParser.Package p, String permName) {
    if (!packages.isUserControlled(p, permName)) return false;
    if (p.implicitPermissions != null && p.implicitPermissions.contains(permName)
        && !NO_IMPLICIT_FLAG_PERMISSIONS.contains(permName)) {
      runtime.initialFlags(p.packageName, permName, FLAG_PERMISSION_REVOKE_WHEN_REQUESTED);
    }
    return true;
  }

  /** IPermissionManager.grantRuntimePermission (setRuntimePermissionGranted, granted). */
  public void grantRuntimePermission(String packageName, String permName, String persistentDeviceId, int userId) {
    setGranted(packageName, permName, true, "grantRuntimePermission");
  }

  /**
   * IPermissionManager.revokeRuntimePermission. Not done: the application is not killed
   * (killUid "permissions revoked"), the change reaches it through its permission cache.
   */
  public void revokeRuntimePermission(String packageName, String permName, String persistentDeviceId, int userId,
      String reason) {
    setGranted(packageName, permName, false, "revokeRuntimePermission");
  }

  /**
   * `adb shell pm grant` and `pm revoke`, for a probe (ProcessLauncher.permissionFromProbe): the caller is not checked.
   * Static: a public instance method of a binder service must override the framework's interface.
   */
  public static void setFromProbe(PermissionService service, String packageName, String permName, boolean granted) {
    android.content.pm.PackageParser.Package p = service.changeable(packageName, permName);
    if (p != null && service.runtime.setGranted(packageName, permName, granted)) service.changed(p.applicationInfo.uid, permName);
  }

  private void setGranted(String packageName, String permName, boolean granted, String method) {
    enforceCaller(granted ? "android.permission.GRANT_RUNTIME_PERMISSIONS" : "android.permission.REVOKE_RUNTIME_PERMISSIONS",
        method);
    android.content.pm.PackageParser.Package p = changeable(packageName, permName);
    if (p == null) return;
    int flags = runtime.flags(packageName, permName);
    if ((flags & FLAG_PERMISSION_SYSTEM_FIXED) != 0) {
      if (granted) {
        System.err.println("E/PermissionManager: Cannot grant system fixed permission " + permName + " for package " + packageName);
        return;
      }
      throw new SecurityException("Non-System UID cannot revoke system fixed permission " + permName + " for package " + packageName);
    }
    if ((flags & FLAG_PERMISSION_POLICY_FIXED) != 0 && !holds(Binder.getCallingUid(), "android.permission.ADJUST_RUNTIME_PERMISSIONS_POLICY")) {
      if (granted) {
        System.err.println("E/PermissionManager: Cannot grant policy fixed permission " + permName + " for package " + packageName);
        return;
      }
      throw new SecurityException("Cannot revoke policy fixed permission " + permName + " for package " + packageName);
    }
    if (runtime.setGranted(packageName, permName, granted)) changed(p.applicationInfo.uid, permName);
  }

  /** IPermissionManager.getPermissionFlags: 0 for an unknown package or permission. */
  public int getPermissionFlags(String packageName, String permName, String persistentDeviceId, int userId) {
    enforceCallerAny("getPermissionFlags", "android.permission.GRANT_RUNTIME_PERMISSIONS",
        "android.permission.REVOKE_RUNTIME_PERMISSIONS", "android.permission.GET_RUNTIME_PERMISSIONS");
    android.content.pm.PackageParser.Package p = packages.parsedPackage(packageName);
    if (p == null || registry().get(permName) == null) return 0;
    if (!userControlled(p, permName)) {
      // The image's packages hold their runtime permissions by default (DefaultPermissionGrantPolicy).
      return isRuntime(permName) && p.requestedPermissions != null && p.requestedPermissions.contains(permName)
          && (p.applicationInfo.flags & 1) != 0 ? FLAG_PERMISSION_GRANTED_BY_DEFAULT : 0;
    }
    return runtime.flags(packageName, permName);
  }

  /**
   * IPermissionManager.updatePermissionFlags: only the system changes SYSTEM_FIXED and
   * GRANTED_BY_DEFAULT; POLICY_FIXED needs ADJUST_RUNTIME_PERMISSIONS_POLICY.
   */
  public void updatePermissionFlags(String packageName, String permName, int flagMask, int flagValues,
      boolean checkAdjustPolicyFlagPermission, String persistentDeviceId, int userId) {
    int callingUid = Binder.getCallingUid();
    boolean system = callingUid == 1000 || callingUid == 0;
    if (!system && (flagMask & FLAG_PERMISSION_POLICY_FIXED) != 0
        && !holds(callingUid, "android.permission.ADJUST_RUNTIME_PERMISSIONS_POLICY")) {
      throw new SecurityException("updatePermissionFlags requires android.permission.ADJUST_RUNTIME_PERMISSIONS_POLICY");
    }
    enforceCallerAny("updatePermissionFlags", "android.permission.GRANT_RUNTIME_PERMISSIONS",
        "android.permission.REVOKE_RUNTIME_PERMISSIONS");
    if (!system) {
      flagMask &= ~(FLAG_PERMISSION_SYSTEM_FIXED | FLAG_PERMISSION_GRANTED_BY_DEFAULT);
      flagValues &= ~(FLAG_PERMISSION_SYSTEM_FIXED | FLAG_PERMISSION_GRANTED_BY_DEFAULT
          | FLAGS_PERMISSION_RESTRICTION_ANY_EXEMPT | FLAG_PERMISSION_APPLY_RESTRICTION);
    }
    android.content.pm.PackageParser.Package p = packages.parsedPackage(packageName);
    if (p == null) {
      System.err.println("E/PermissionManager: Unknown package: " + packageName);
      return;
    }
    if (registry().get(permName) == null) throw new IllegalArgumentException("Unknown permission: " + permName);
    if (p.requestedPermissions == null || !p.requestedPermissions.contains(permName)) {
      System.err.println("E/PermissionManager: Permission " + permName + " isn't requested by package " + packageName);
      return;
    }
    if (!userControlled(p, permName)) return;
    if (runtime.updateFlags(packageName, permName, flagMask, flagValues)) changed(p.applicationInfo.uid, permName);
  }

  /**
   * IPermissionManager.getPermissionRequestState (PermissionService of the access module): GRANTED
   * when the caller holds it; UNREQUESTABLE for another uid's package, a permission that is not
   * dangerous or not requested, or one fixed by the user, a policy or the system; REQUESTABLE
   * otherwise. Not done: the partial grant of READ_MEDIA_VISUAL_USER_SELECTED.
   */
  public int getPermissionRequestState(String packageName, String permName, int deviceId) {
    java.util.Objects.requireNonNull(permName, "permission can't be null.");
    java.util.Objects.requireNonNull(packageName, "package name can't be null.");
    int callingUid = Binder.getCallingUid();
    if (holds(callingUid, permName)) return REQUEST_STATE_GRANTED;
    android.content.pm.PackageParser.Package p = packages.parsedPackage(packageName);
    if (p == null || p.applicationInfo.uid % 100000 != callingUid % 100000) return REQUEST_STATE_UNREQUESTABLE;
    if (!isRuntime(permName)) return REQUEST_STATE_UNREQUESTABLE;
    if (p.requestedPermissions == null || !p.requestedPermissions.contains(permName)) return REQUEST_STATE_UNREQUESTABLE;
    int flags = packages.isUserControlled(p, permName) ? runtime.flags(packageName, permName) : 0;
    if ((flags & (FLAG_PERMISSION_USER_FIXED | FLAG_PERMISSION_POLICY_FIXED | FLAG_PERMISSION_SYSTEM_FIXED)) != 0) {
      return REQUEST_STATE_UNREQUESTABLE;
    }
    return REQUEST_STATE_REQUESTABLE;
  }

  /**
   * IPermissionManager.shouldShowRequestPermissionRationale: for the caller's own package, a
   * runtime permission denied by the user without "don't ask again" (USER_SET, not fixed).
   */
  public boolean shouldShowRequestPermissionRationale(String packageName, String permName, int deviceId, int userId) {
    int callingUid = Binder.getCallingUid();
    android.content.pm.PackageParser.Package p = packages.parsedPackage(packageName);
    if (p == null || p.applicationInfo.uid % 100000 != callingUid % 100000) return false;
    if (packages.checkPermission(permName, packageName, userId) == PERMISSION_GRANTED) return false;
    if (!packages.isUserControlled(p, permName)) return false;
    int flags = runtime.flags(packageName, permName);
    if ((flags & (FLAG_PERMISSION_SYSTEM_FIXED | FLAG_PERMISSION_POLICY_FIXED | FLAG_PERMISSION_USER_FIXED)) != 0) {
      return false;
    }
    return (flags & FLAG_PERMISSION_USER_SET) != 0;
  }

  /** IPermissionManager.addOnPermissionsChangeListener (OnPermissionChangeListeners). */
  public void addOnPermissionsChangeListener(android.permission.IOnPermissionsChangeListener listener) {
    synchronized (listeners) {
      if (!listeners.contains(listener)) listeners.add(listener);
    }
  }

  public void removeOnPermissionsChangeListener(android.permission.IOnPermissionsChangeListener listener) {
    synchronized (listeners) {
      listeners.remove(listener);
    }
  }

  /**
   * After a change of a uid's permissions: the permission caches of every process are
   * invalidated (PackageManager.invalidatePackageInfoCache), the listeners told
   * (onPermissionsChanged, default device).
   */
  private void changed(int uid, String permName) {
    SystemCaches.invalidate(PACKAGE_INFO_CACHE_API);
    AppOpsService ops = appOps;
    if (ops != null) ops.permissionChanged(uid, permName);
    android.permission.IOnPermissionsChangeListener[] due;
    synchronized (listeners) {
      due = listeners.toArray(new android.permission.IOnPermissionsChangeListener[0]);
    }
    for (android.permission.IOnPermissionsChangeListener l : due) {
      try {
        l.onPermissionsChanged(uid, "default:0");
      } catch (android.os.RemoteException | RuntimeException e) {
        synchronized (listeners) {
          listeners.remove(l);
        }
      }
    }
  }

  private boolean holds(int uid, String permission) {
    int appId = uid % 100000;
    return appId == 0 || appId == 1000 || packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED;
  }

  private void enforceCaller(String permission, String method) {
    int uid = Binder.getCallingUid();
    if (!holds(uid, permission)) {
      throw new SecurityException(method + ": Neither user " + uid + " nor current process has " + permission + ".");
    }
  }

  private void enforceCallerAny(String method, String... permissions) {
    int uid = Binder.getCallingUid();
    for (String p : permissions) if (holds(uid, p)) return;
    throw new SecurityException(method + " requires " + String.join(" or ", permissions));
  }

  /** AttributionSourceRegistry: the chains made by the application at their head, by their token. */
  private final Map<IBinder, AttributionSource> attributions = new WeakHashMap<>();

  /**
   * registerAttributionSource: the caller puts its own node at the head of a chain, which it was given or which is one
   * application. Answers the token that will prove it.
   */
  @Override
  public IBinder registerAttributionSource(AttributionSourceState state) {
    IBinder token = new Binder();
    AttributionSource source = new AttributionSource(state).withToken(token);
    int caller = Binder.getCallingUid();
    if (source.getUid() != caller && !holds(caller, "android.permission.UPDATE_APP_OPS_STATS")) {
      throw new SecurityException("Cannot register attribution source for uid:" + source.getUid() + " from uid:" + caller);
    }
    int owner;
    long identity = Binder.clearCallingIdentity();
    try {
      owner = packages.getPackageUid(source.getPackageName(), 0, source.getUid() / 100000);
    } finally {
      Binder.restoreCallingIdentity(identity);
    }
    if (owner != source.getUid()) {
      throw new SecurityException("Cannot register attribution source for package:" + source.getPackageName()
          + " from uid:" + caller);
    }
    AttributionSource next = source.getNext();
    if (next != null && next.getNext() != null && !isRegistered(next)) {
      throw new SecurityException("Cannot register forged attribution source:" + source);
    }
    // Not with its token, which the map would then keep.
    synchronized (attributions) {
      attributions.put(token, source.withDefaultToken());
    }
    return token;
  }

  @Override
  public boolean isRegisteredAttributionSource(AttributionSourceState state) {
    return isRegistered(new AttributionSource(state));
  }

  private boolean isRegistered(AttributionSource source) {
    synchronized (attributions) {
      AttributionSource known = attributions.get(source.getToken());
      return known != null && known.equalsExceptToken(source);
    }
  }

  @Override
  public List getSplitPermissions(boolean includeDisabled) {
    return SplitPermissions.parcelables(includeDisabled);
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

  /**
   * IPermissionManager.getPermissionGroupInfo: a group of the platform (framework-res's
   * &lt;permission-group&gt;), as PackageInfoUtils.generatePermissionGroupInfo gives it; null for
   * an unknown group.
   */
  public android.content.pm.PermissionGroupInfo getPermissionGroupInfo(String groupName, int flags) {
    registry();
    android.content.pm.PermissionGroupInfo declared = groups.get(groupName);
    if (declared == null) return null;
    android.content.pm.PermissionGroupInfo out = new android.content.pm.PermissionGroupInfo(declared);
    if ((flags & 0x80) == 0) out.metaData = null;  // GET_META_DATA
    return out;
  }

  /** IPermissionManager.getAllPermissionGroups: the platform's groups. */
  public android.content.pm.ParceledListSlice<android.content.pm.PermissionGroupInfo> getAllPermissionGroups(int flags) {
    registry();
    List<android.content.pm.PermissionGroupInfo> out = new ArrayList<>();
    for (String name : groups.keySet()) out.add(getPermissionGroupInfo(name, flags));
    return new android.content.pm.ParceledListSlice<>(out);
  }

  /**
   * IPermissionManager.queryPermissionsByGroup: the permissions of a group (null: those without
   * one); null for an unknown group.
   */
  public android.content.pm.ParceledListSlice<PermissionInfo> queryPermissionsByGroup(String groupName, int flags) {
    registry();
    if (groupName != null && !groups.containsKey(groupName)) return null;
    List<PermissionInfo> out = new ArrayList<>();
    for (PermissionInfo p : new java.util.TreeMap<>(registry()).values()) {
      if (java.util.Objects.equals(groupName, p.group)) out.add(getPermissionInfo(p.name, null, flags));
    }
    return new android.content.pm.ParceledListSlice<>(out);
  }

  private final Map<String, android.content.pm.PermissionGroupInfo> groups = new java.util.LinkedHashMap<>();

  /**
   * Built once. The application's permissions are read before this service's lock is taken: the
   * package service asks this one under its own lock (isUserControlled), never the other way
   * round.
   */
  private Map<String, PermissionInfo> registry() {
    Map<String, PermissionInfo> built = registry;
    if (built != null) return built;
    List<PermissionInfo> declared = packages.declaredPermissions();
    synchronized (this) {
      if (registry != null) return registry;
      Map<String, PermissionInfo> map = new HashMap<>();
      readPlatformPermissions(map, groups);
      for (PermissionInfo p : declared) map.putIfAbsent(p.name, p);
      registry = map;
      return map;
    }
  }

  /** The &lt;permission&gt; elements of /system/framework/framework-res.apk (package "android"). */
  private static void readPlatformPermissions(Map<String, PermissionInfo> map,
      Map<String, android.content.pm.PermissionGroupInfo> groups) {
    Object assets = Reflect.callStatic(Reflect.type("android.content.res.ApkAssets"), "loadFromPath",
        "/system/framework/framework-res.apk");
    try {
      org.xmlpull.v1.XmlPullParser parser =
          (org.xmlpull.v1.XmlPullParser) Reflect.call(assets, "openXml", "AndroidManifest.xml");
      for (int event = parser.next(); event != END_DOCUMENT; event = parser.next()) {
        if (event == START_TAG && "permission-group".equals(parser.getName())) {
          android.content.pm.PermissionGroupInfo g = parsePermissionGroup(parser);
          if (g != null) groups.putIfAbsent(g.name, g);
          continue;
        }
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

  /**
   * ParsedPermissionUtils.parsePermissionGroup and ParsedComponentUtils.parseComponent for
   * "android" (a system package: its priority is kept).
   */
  private static android.content.pm.PermissionGroupInfo parsePermissionGroup(org.xmlpull.v1.XmlPullParser parser) {
    String name = parser.getAttributeValue(ANDROID_NS, "name");
    if (name == null || name.isEmpty()) return null;
    android.content.pm.PermissionGroupInfo g = new android.content.pm.PermissionGroupInfo(
        resource(parser, "requestDetail"), resource(parser, "backgroundRequest"), resource(parser, "backgroundRequestDetail"));
    g.name = name.trim();
    g.packageName = "android";
    int icon = resource(parser, "icon");
    if (icon != 0) g.icon = icon;
    g.descriptionRes = resource(parser, "description");
    int label = resource(parser, "label");
    if (label != 0) {
      g.labelRes = label;
    } else {
      String literal = parser.getAttributeValue(ANDROID_NS, "label");
      if (literal != null) g.nonLocalizedLabel = literal;
    }
    g.requestRes = resource(parser, "request");
    g.flags = integer(parser, "permissionGroupFlags", 0);
    g.priority = integer(parser, "priority", 0);
    return g;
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
