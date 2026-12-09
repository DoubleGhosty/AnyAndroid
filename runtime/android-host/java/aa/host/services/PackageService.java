package aa.host.services;

import aa.host.Reflect;
import aa.host.SystemServer;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.IPackageManager;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInfoList;
import android.content.pm.PackageParser;
import android.content.pm.ParceledListSlice;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.content.pm.pkg.FrameworkPackageUserState;
import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * The "package" service (ADR-006 J3): the one installed application, parsed from its APK by the
 * framework's own PackageParser on first use. Other packages are unknown (null, -1).
 */
public final class PackageService extends IPackageManager.Stub {
  private static final int PERMISSION_GRANTED = 0;
  private static final int PERMISSION_DENIED = -1;

  private final String apkPath;
  private PackageParser.Package pkg;

  public PackageService(String apkPath) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.apkPath = apkPath;
  }

  private synchronized PackageParser.Package pkg() {
    if (pkg == null) {
      try {
        PackageParser.Package p = new PackageParser().parsePackage(new File(apkPath), 0);
        // What PackageManagerService completes after parsing: uid, paths,
        // process name, data directories of user 0.
        ApplicationInfo ai = p.applicationInfo;
        ai.uid = SystemServer.APP_UID;
        ai.sourceDir = apkPath;
        ai.publicSourceDir = apkPath;
        ai.nativeLibraryDir = new File(new File(apkPath).getParentFile(), "lib/x86_64").getPath();
        if (ai.processName == null) ai.processName = p.packageName;
        // ParsingPackageUtils.fixProcessName: a component without a process of its own runs in
        // the application's (PackageParser leaves it null).
        for (PackageParser.Activity a : p.activities) if (a.info.processName == null) a.info.processName = ai.processName;
        for (PackageParser.Activity r : p.receivers) if (r.info.processName == null) r.info.processName = ai.processName;
        for (PackageParser.Service sv : p.services) if (sv.info.processName == null) sv.info.processName = ai.processName;
        for (PackageParser.Provider pr : p.providers) if (pr.info.processName == null) pr.info.processName = ai.processName;
        ai.initForUser(0);
        pkg = p;
      } catch (PackageParser.PackageParserException e) {
        throw new IllegalStateException("[AnyAndroid] APK illisible par PackageParser : " + apkPath, e);
      }
    }
    return pkg;
  }

  private boolean ours(String packageName) {
    return packageName != null && packageName.equals(pkg().packageName);
  }

  /** The package name of the one installed application. */
  String packageName() {
    return pkg().packageName;
  }

  /**
   * ComputerEngine.queryIntentServicesInternal reduced to resolveService: the explicit component,
   * else the first service of the application whose intent filter matches (the intent must name
   * the application's package, as ContextImpl.validateServiceIntent requires a package).
   */
  ServiceInfo resolveService(Intent intent, String resolvedType, long flags) {
    ComponentName component = intent.getComponent();
    if (component != null) return getServiceInfo(component, flags, 0);
    if (!ours(intent.getPackage())) return null;
    String type = resolvedType != null ? resolvedType : intent.getType();
    for (PackageParser.Service s : pkg().services) {
      if (s.intents == null) continue;
      for (PackageParser.ServiceIntentInfo filter : s.intents) {
        if (filter.match(intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(),
            "AnyAndroid") >= 0) {
          return PackageParser.generateServiceInfo(s, (int) flags, FrameworkPackageUserState.DEFAULT, 0);
        }
      }
    }
    return null;
  }

  /**
   * ComputerEngine.resolveContentProvider: the application's provider declaring the authority
   * (authorities are separated by ';').
   */
  ProviderInfo providerForAuthority(String authority, long flags) {
    if (authority == null) return null;
    for (PackageParser.Provider p : pkg().providers) {
      String authorities = p.info.authority;
      if (authorities == null) continue;
      for (String a : authorities.split(";")) {
        if (a.equals(authority)) {
          return PackageParser.generateProviderInfo(p, (int) flags, FrameworkPackageUserState.DEFAULT, 0);
        }
      }
    }
    return null;
  }

  /** The &lt;permission&gt; elements of the application's manifest, as PackageParser read them. */
  List<android.content.pm.PermissionInfo> declaredPermissions() {
    List<android.content.pm.PermissionInfo> out = new ArrayList<>();
    if (pkg().permissions != null) {
      for (PackageParser.Permission p : pkg().permissions) if (p.info != null) out.add(p.info);
    }
    return out;
  }

  /** PackageManager.GET_META_DATA. */
  private static final int GET_META_DATA = 0x80;

  /**
   * The application's services whose intent filters declare the action, with their meta-data
   * (GET_META_DATA), as RegisteredServicesCache.queryIntentServices finds them.
   */
  List<ServiceInfo> servicesForAction(String action) {
    List<ServiceInfo> out = new ArrayList<>();
    for (PackageParser.Service s : pkg().services) {
      if (s.intents == null) continue;
      boolean found = false;
      for (PackageParser.ServiceIntentInfo filter : s.intents) {
        for (int i = 0; i < filter.countActions() && !found; i++) found = action.equals(filter.getAction(i));
      }
      if (!found) continue;
      ServiceInfo info = PackageParser.generateServiceInfo(s, GET_META_DATA, FrameworkPackageUserState.DEFAULT, 0);
      if (info != null) out.add(info);
    }
    return out;
  }

  private static <C extends PackageParser.Component<?>> C find(List<C> components, ComponentName name) {
    if (name == null || components == null) return null;
    for (C c : components) {
      if (c.className.equals(name.getClassName())) return c;
    }
    return null;
  }

  /**
   * The platform package "android" (framework-res.apk, run by system_server), as
   * PackageManagerService reports it: what PackageItemInfo.loadLabel needs to read the label of
   * a platform permission or resource.
   */
  private static ApplicationInfo platformApplicationInfo() {
    ApplicationInfo ai = new ApplicationInfo();
    ai.packageName = "android";
    ai.uid = 1000;
    ai.sourceDir = "/system/framework/framework-res.apk";
    ai.publicSourceDir = ai.sourceDir;
    ai.processName = "system";
    ai.flags = 0x1 | 0x8;  // FLAG_SYSTEM | FLAG_PERSISTENT
    ai.targetSdkVersion = 37;
    return ai;
  }

  @Override
  public ApplicationInfo getApplicationInfo(String packageName, long flags, int userId) {
    if ("android".equals(packageName)) return platformApplicationInfo();
    if (!ours(packageName)) return null;
    return PackageParser.generateApplicationInfo(pkg(), (int) flags, FrameworkPackageUserState.DEFAULT, userId);
  }

  @Override
  public PackageInfo getPackageInfo(String packageName, long flags, int userId) {
    if (!ours(packageName)) return null;
    return PackageParser.generatePackageInfo(
        pkg(), null, (int) flags, 0L, 0L, Collections.emptySet(), FrameworkPackageUserState.DEFAULT, userId);
  }

  @Override
  public ActivityInfo getActivityInfo(ComponentName className, long flags, int userId) {
    if (className == null || !ours(className.getPackageName())) return null;
    PackageParser.Activity a = find(pkg().activities, className);
    return a == null ? null : PackageParser.generateActivityInfo(a, (int) flags, FrameworkPackageUserState.DEFAULT, userId);
  }

  @Override
  public ActivityInfo getReceiverInfo(ComponentName className, long flags, int userId) {
    if (className == null || !ours(className.getPackageName())) return null;
    PackageParser.Activity a = find(pkg().receivers, className);
    return a == null ? null : PackageParser.generateActivityInfo(a, (int) flags, FrameworkPackageUserState.DEFAULT, userId);
  }

  @Override
  public ServiceInfo getServiceInfo(ComponentName className, long flags, int userId) {
    if (className == null || !ours(className.getPackageName())) return null;
    PackageParser.Service s = find(pkg().services, className);
    return s == null ? null : PackageParser.generateServiceInfo(s, (int) flags, FrameworkPackageUserState.DEFAULT, userId);
  }

  @Override
  public ProviderInfo getProviderInfo(ComponentName className, long flags, int userId) {
    if (className == null || !ours(className.getPackageName())) return null;
    PackageParser.Provider p = find(pkg().providers, className);
    return p == null ? null : PackageParser.generateProviderInfo(p, (int) flags, FrameworkPackageUserState.DEFAULT, userId);
  }

  /**
   * ComputerEngine.queryContentProviders: the application's providers running in the process
   * (all processes for null), carrying metaDataKey when one is given, sorted by initOrder,
   * highest first (ComponentResolver's mProviderInitOrderSorter). ActivityManagerService asks for
   * them to install the process's providers when it binds the application.
   */
  @Override
  public ParceledListSlice queryContentProviders(String processName, int uid, long flags, String metaDataKey) {
    List<ProviderInfo> out = new ArrayList<>();
    if (uid != SystemServer.APP_UID) return new ParceledListSlice<>(out);
    for (PackageParser.Provider p : pkg().providers) {
      ProviderInfo info = PackageParser.generateProviderInfo(p, (int) flags, FrameworkPackageUserState.DEFAULT, 0);
      if (info == null) continue;
      if (processName != null && !processName.equals(info.processName)) continue;
      if (metaDataKey != null && (info.metaData == null || !info.metaData.containsKey(metaDataKey))) continue;
      out.add(info);
    }
    out.sort((a, b) -> Integer.compare(b.initOrder, a.initOrder));
    return new ParceledListSlice<>(out);
  }

  /** Activities of the application matching the intent: by component, else by intent filter. */
  private List<ResolveInfo> activitiesFor(Intent intent, String resolvedType, long flags, int userId) {
    return componentsFor(intent, resolvedType, flags, userId, false);
  }

  /** The activities, or the receivers, of the application matching the intent. */
  private List<ResolveInfo> componentsFor(Intent intent, String resolvedType, long flags, int userId, boolean receivers) {
    List<ResolveInfo> out = new ArrayList<>();
    if (intent == null) return out;
    ComponentName component = intent.getComponent();
    if (component != null) {
      ActivityInfo info = receivers ? getReceiverInfo(component, flags, userId) : getActivityInfo(component, flags, userId);
      if (info != null) {
        ResolveInfo ri = new ResolveInfo();
        ri.activityInfo = info;
        out.add(ri);
      }
      return out;
    }
    if (intent.getPackage() != null && !ours(intent.getPackage())) return out;
    String type = resolvedType != null ? resolvedType : intent.getType();
    for (PackageParser.Activity a : receivers ? pkg().receivers : pkg().activities) {
      if (a.intents == null) continue;
      for (PackageParser.ActivityIntentInfo filter : a.intents) {
        int match = filter.match(
            intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(), "AnyAndroid");
        if (match < 0) continue;
        ResolveInfo ri = new ResolveInfo();
        ri.activityInfo = PackageParser.generateActivityInfo(a, (int) flags, FrameworkPackageUserState.DEFAULT, userId);
        ri.filter = filter;
        ri.match = match;
        ri.priority = filter.getPriority();
        out.add(ri);
        break;
      }
    }
    return out;
  }

  /** ComponentResolver.queryReceivers: the matching receivers, highest priority first. */
  @Override
  public ParceledListSlice queryIntentReceivers(Intent intent, String resolvedType, long flags, int userId) {
    List<ResolveInfo> found = componentsFor(intent, resolvedType, flags, userId, true);
    found.sort((a, b) -> Integer.compare(b.priority, a.priority));
    return new ParceledListSlice<>(found);
  }

  private java.util.Set<String> protectedBroadcasts;
  /** XmlPullParser.END_DOCUMENT, START_TAG. */
  private static final int END_DOCUMENT = 1;
  private static final int START_TAG = 2;

  /**
   * The &lt;protected-broadcast&gt; actions, which only the system may send: those of the
   * platform's manifest (/system/framework/framework-res.apk), as PackageManagerService
   * collects them from the system packages.
   */
  @Override
  public synchronized boolean isProtectedBroadcast(String actionName) {
    if (protectedBroadcasts == null) {
      // The <protected-broadcast> elements of the manifest, read as ParsingPackageUtils reads
      // them (the legacy PackageParser refuses the platform's permissions).
      java.util.Set<String> set = new java.util.HashSet<>();
      Object assets = Reflect.callStatic(Reflect.type("android.content.res.ApkAssets"), "loadFromPath",
          "/system/framework/framework-res.apk");
      try {
        org.xmlpull.v1.XmlPullParser parser =
            (org.xmlpull.v1.XmlPullParser) Reflect.call(assets, "openXml", "AndroidManifest.xml");
        for (int event = parser.next(); event != END_DOCUMENT; event = parser.next()) {
          if (event == START_TAG && "protected-broadcast".equals(parser.getName())) {
            String name = parser.getAttributeValue("http://schemas.android.com/apk/res/android", "name");
            if (name != null) set.add(name);
          }
        }
      } catch (org.xmlpull.v1.XmlPullParserException | java.io.IOException e) {
        throw new IllegalStateException("[AnyAndroid] manifeste de framework-res illisible", e);
      } finally {
        Reflect.call(assets, "close");
      }
      protectedBroadcasts = set;
    }
    return actionName != null && protectedBroadcasts.contains(actionName);
  }

  @Override
  public ResolveInfo resolveIntent(Intent intent, String resolvedType, long flags, int userId) {
    List<ResolveInfo> found = activitiesFor(intent, resolvedType, flags, userId);
    return found.isEmpty() ? null : found.get(0);
  }

  @Override
  public ParceledListSlice queryIntentActivities(Intent intent, String resolvedType, long flags, int userId) {
    return new ParceledListSlice<>(activitiesFor(intent, resolvedType, flags, userId));
  }

  @Override
  public PackageInfoList getInstalledPackages(long flags, int userId) {
    List<PackageInfo> list = new ArrayList<>();
    list.add(getPackageInfo(pkg().packageName, flags, userId));
    return new PackageInfoList(list);
  }

  @Override
  public int getPackageUid(String packageName, long flags, int userId) {
    return ours(packageName) ? SystemServer.APP_UID : -1;
  }

  @Override
  public String[] getPackagesForUid(int uid) {
    return uid == SystemServer.APP_UID ? new String[] {pkg().packageName} : null;
  }

  @Override
  public String getNameForUid(int uid) {
    return uid == SystemServer.APP_UID ? pkg().packageName : null;
  }

  /** Permissions the manifest requests are granted; AnyAndroid has no permission prompt yet. */
  @Override
  public int checkPermission(String permName, String pkgName, int userId) {
    if (!ours(pkgName) || pkg().requestedPermissions == null) return PERMISSION_DENIED;
    return pkg().requestedPermissions.contains(permName) ? PERMISSION_GRANTED : PERMISSION_DENIED;
  }

  @Override
  public int checkUidPermission(String permName, int uid) {
    return uid == SystemServer.APP_UID ? checkPermission(permName, pkg().packageName, 0) : PERMISSION_DENIED;
  }

  @Override
  public boolean hasSystemFeature(String name, int version) {
    return SystemFeatures.has(name);
  }

  @Override
  public ParceledListSlice getSystemAvailableFeatures() {
    return new ParceledListSlice<>(SystemFeatures.list());
  }

  @Override
  public int getTargetSdkVersion(String packageName) {
    return ours(packageName) ? pkg().applicationInfo.targetSdkVersion : -1;
  }

  @Override
  public boolean isPackageAvailable(String packageName, int userId) {
    return ours(packageName);
  }

  @Override
  public int getComponentEnabledSetting(ComponentName componentName, int userId) {
    return 0;  // COMPONENT_ENABLED_STATE_DEFAULT
  }

  @Override
  public int getApplicationEnabledSetting(String packageName, int userId) {
    return 0;  // COMPONENT_ENABLED_STATE_DEFAULT
  }

  @Override
  public boolean isSafeMode() {
    return false;
  }

  @Override
  public boolean isInstantApp(String packageName, int userId) {
    return false;
  }
}
