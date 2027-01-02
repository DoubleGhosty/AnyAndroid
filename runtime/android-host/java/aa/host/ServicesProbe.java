package aa.host;

import android.app.ActivityThread;
import android.app.AlarmManager;
import android.app.IAlarmListener;
import android.app.IAlarmManager;
import android.app.INotificationManager;
import android.app.NotificationChannel;
import android.content.ComponentName;
import android.content.ContentResolver;
import android.content.IContentService;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.IPackageManager;
import android.content.pm.ParceledListSlice;
import android.content.pm.ResolveInfo;
import android.database.ContentObserver;
import android.database.IContentObserver;
import android.net.Uri;
import android.os.Binder;
import android.os.Bundle;
import android.os.ServiceManager;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.List;

/** Self-test of the local system services (ADR-006 J3), run on an application's APK. */
public final class ServicesProbe {
  private ServicesProbe() {}

  public static void main(String[] args) throws Exception {
    String pkg = args[0];
    // "netstats": only the traffic counts, for an application holding INTERNET (net-demo).
    if (args.length > 1 && args[1].equals("netstats")) {
      netstats();
      return;
    }
    IPackageManager pm = ActivityThread.getPackageManager();
    ApplicationInfo ai = pm.getApplicationInfo(pkg, 0, 0);
    System.out.println("application : " + ai.packageName + ", uid " + ai.uid + ", cible " + ai.targetSdkVersion
        + ", processus " + ai.processName);
    System.out.println("  code " + ai.sourceDir + ", données " + ai.dataDir);
    Intent launcher = new Intent("android.intent.action.MAIN");
    launcher.addCategory("android.intent.category.LAUNCHER");
    launcher.setPackage(pkg);
    ResolveInfo ri = pm.resolveIntent(launcher, null, 0, 0);
    System.out.println("lanceur : " + (ri == null ? null : ri.activityInfo.name));
    ActivityInfo info = pm.getActivityInfo(new ComponentName(pkg, ri.activityInfo.name), 0, 0);
    System.out.println("activité : " + info.name + ", exportée " + info.exported + ", application "
        + info.applicationInfo.packageName);
    // A method the service does not implement (absent from the javac declaration): neutral value.
    Object installer =
        IPackageManager.class.getMethod("getInstallerPackageName", String.class).invoke(pm, pkg);
    System.out.println("inconnus : " + pm.getApplicationInfo("com.absent", 0, 0) + ", uid "
        + pm.getPackageUid("com.absent", 0, 0) + ", installeur " + installer);
    // setComponentEnabledSetting: a disabled activity is no longer resolved, until reset.
    ComponentName launcherName = new ComponentName(pkg, ri.activityInfo.name);
    IPackageManager.class.getMethod("setComponentEnabledSetting", ComponentName.class, int.class, int.class,
        int.class, String.class).invoke(pm, launcherName, 2, 1, 0, pkg);
    ResolveInfo disabled = pm.resolveIntent(launcher, null, 0, 0);
    int state = pm.getComponentEnabledSetting(launcherName, 0);
    IPackageManager.class.getMethod("setComponentEnabledSetting", ComponentName.class, int.class, int.class,
        int.class, String.class).invoke(pm, launcherName, 0, 1, 0, pkg);
    System.out.println("composant désactivé : état " + state + ", résolu " + (disabled != null) + ", puis état "
        + pm.getComponentEnabledSetting(launcherName, 0) + ", résolu " + (pm.resolveIntent(launcher, null, 0, 0) != null));
    settings(pkg);
    content(pkg);
    alarms(pkg);
    intentSenders(pkg);
    channels(pkg);
    notifications(pkg);
    accounts(pkg);
    systemServices(pkg);
    platformServices17(pkg);
    stickyBattery(pkg);
    permissions(pkg);
    refusals(pkg);
    android.os.IUserManager users = android.os.IUserManager.Stub.asInterface(ServiceManager.getService("user"));
    System.out.println("utilisateurs : 0 démarré " + users.isUserRunning(0) + ", déverrouillé " + users.isUserUnlocked(0)
        + " ; 10 démarré " + users.isUserRunning(10) + ", déverrouillé " + users.isUserUnlockingOrUnlocked(10));
    System.out.println("fournisseurs du processus " + ai.processName + " : "
        + pm.queryContentProviders(ai.processName, ai.uid, 0x400 | 0x800 | 0x10000000L, null).getList().size()
        + ", d'un autre uid : " + pm.queryContentProviders(null, 1000, 0, null).getList().size());
    checkOverrides();
    systemExemptedServices(pkg);  // last: it reads packages of the image
  }

  /**
   * Foreground services of type systemExempted: the image's power-save list, an APEX module, the
   * system's uid (which Settings shares); not an ordinary application, nor a package of the image
   * without an exemption (the clock).
   */
  static void systemExemptedServices(String pkg) {
    aa.host.services.PackageService packages = (aa.host.services.PackageService) ServiceManager.getService("package");
    aa.host.services.SystemExemptedFgsTypePermission exempted =
        new aa.host.services.SystemExemptedFgsTypePermission(packages);
    StringBuilder answers = new StringBuilder("services exemptés par le système :");
    for (String name : new String[] {pkg, "com.android.providers.downloads", "com.android.providers.media.module",
        "com.android.settings", "com.android.deskclock", "android"}) {
      int uid = "android".equals(name) ? 1000 : packages.getPackageUid(name, 0, 0);
      answers.append(' ').append(name).append(exempted.checkPermission(null, uid, 0, name, true) == 0 ? " oui," : " non,");
    }
    System.out.println(answers.substring(0, answers.length() - 1));
  }

  /**
   * The "account" service as AccountManager calls it, for an application without an
   * authenticator: no type, no account, AccountManagerService's refusals word for word, an empty
   * bundle when no account matches, "bind failure" for a session without authenticator, listeners.
   */
  static void accounts(String pkg) {
    android.accounts.IAccountManager am = (android.accounts.IAccountManager) ServiceManager.getService("account");
    StringBuilder out = new StringBuilder("comptes : types ").append(am.getAuthenticatorTypes(0).length)
        .append(", comptes ").append(am.getAccountsAsUser(null, 0, pkg).length)
        .append(", de com.example ").append(am.getAccountsByTypeForPackage("com.example", pkg, pkg).length);
    android.accounts.Account a = new android.accounts.Account("sonde@example.com", "com.example");
    try {
      boolean added = am.addAccountExplicitly(a, "secret", null, pkg);
      out.append(", ajout ").append(added);
    } catch (SecurityException e) {
      out.append(", ajout refusé (").append(e.getMessage()).append(")");
    }
    try {
      String password = am.getPassword(a);
      out.append(", mot de passe ").append(password);
    } catch (SecurityException e) {
      out.append(", mot de passe refusé (").append(e.getMessage()).append(")");
    }
    try {
      int count = am.getAccountsForPackage(pkg, 10000, pkg).length;
      out.append(", par paquet ").append(count);
    } catch (SecurityException e) {
      out.append(", par paquet refusé (").append(e.getMessage()).append(")");
    }
    System.out.println(out);
    String[] reply = new String[1];
    android.accounts.IAccountManagerResponse response = new android.accounts.IAccountManagerResponse() {
      @Override
      public void onResult(Bundle value) {
        reply[0] = "résultat " + new java.util.TreeSet<>(value.keySet());
      }

      @Override
      public void onError(int errorCode, String errorMessage) {
        reply[0] = "erreur " + errorCode + " (" + errorMessage + ")";
      }

      @Override
      public android.os.IBinder asBinder() {
        return null;
      }
    };
    am.getAccountByTypeAndFeatures(response, "com.example", null, pkg);
    String byType = reply[0];
    String removal;
    try {
      am.removeAccountAsUser(response, a, false, 0);
      removal = "acceptée";
    } catch (SecurityException e) {
      removal = "refusée (" + e.getMessage() + ")";
    }
    am.hasFeatures(response, a, new String[] {"f"}, 0, pkg);
    String features = reply[0];
    String[] types = {"com.example"};
    am.registerAccountListener(types, pkg);
    am.registerAccountListener(types, pkg);
    am.unregisterAccountListener(types, pkg);
    am.unregisterAccountListener(types, pkg);
    String listeners;
    try {
      am.unregisterAccountListener(types, pkg);
      listeners = "retrait de trop accepté";
    } catch (IllegalArgumentException e) {
      listeners = "retrait de trop refusé (" + e.getMessage() + ")";
    }
    System.out.println("comptes, sessions : par type et fonctions " + byType + ", suppression " + removal
        + ", fonctions sans authentificateur " + features + ", écouteurs " + listeners);
  }

  private static String outcome(java.util.concurrent.Callable<Object> body) {
    try {
      Object v = body.call();
      if (v instanceof Object[]) return java.util.Arrays.toString((Object[]) v);
      if (v instanceof int[]) return java.util.Arrays.toString((int[]) v);
      return String.valueOf(v);
    } catch (Throwable t) {
      return t.getClass().getSimpleName() + " (" + t.getMessage() + ")";
    }
  }

  /**
   * appops, jobscheduler, connectivity, location and deviceidle, called as their managers call
   * them, for an application that declares none of their permissions (basic-activity).
   */
  static void systemServices(String pkg) throws Exception {
    Object ops = ServiceManager.getService("appops");
    Class<?> opsClass = Class.forName("com.android.internal.app.IAppOpsService");
    Method check = opsClass.getMethod("checkOperation", int.class, int.class, String.class);
    Method note = opsClass.getMethod("noteOperation", int.class, int.class, String.class, String.class, boolean.class,
        String.class, boolean.class);
    Method checkPackage = opsClass.getMethod("checkPackage", int.class, String.class);
    Method setMode = opsClass.getMethod("setMode", int.class, int.class, String.class, int.class);
    // OP_CAMERA 26 and OP_COARSE_LOCATION 0 follow their permissions, not held: MODE_IGNORED; OP_GET_USAGE_STATS 43
    // (MODE_DEFAULT).
    System.out.println("appops : caméra " + outcome(() -> check.invoke(ops, 26, 10000, pkg)) + ", statistiques "
        + outcome(() -> check.invoke(ops, 43, 10000, pkg)) + ", noté "
        + outcome(() -> Reflect.call(note.invoke(ops, 0, 10000, pkg, null, false, null, false), "getOpMode"))
        + ", noté pour un autre paquet "
        + outcome(() -> Reflect.call(note.invoke(ops, 0, 10000, "com.absent", null, false, null, false), "getOpMode"))
        + ", paquet " + outcome(() -> checkPackage.invoke(ops, 10000, pkg)) + ", autre "
        + outcome(() -> checkPackage.invoke(ops, 10000, "com.absent")) + ", opération 9999 "
        + outcome(() -> { try { return check.invoke(ops, 9999, 10000, pkg); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", changement de mode " + outcome(() -> { try { setMode.invoke(ops, 26, 10000, pkg, 1); return "accepté"; } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));

    // App standby is off (config_enableAutoPowerModes): its own bucket is EXEMPTED (5).
    Object usage = ServiceManager.getService("usagestats");
    Class<?> usageClass = Class.forName("android.app.usage.IUsageStatsManager");
    Method bucket = usageClass.getMethod("getAppStandbyBucket", String.class, String.class, int.class);
    System.out.println("usage : mise en veille " + outcome(() -> usageClass.getMethod("isAppStandbyEnabled").invoke(usage))
        + ", inactive " + outcome(() -> usageClass.getMethod("isAppInactive", String.class, int.class, String.class).invoke(usage, pkg, 0, pkg))
        + ", niveau " + outcome(() -> bucket.invoke(usage, pkg, pkg, 0)) + ", d'un autre paquet "
        + outcome(() -> { try { return bucket.invoke(usage, "com.absent", pkg, 0); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", statistiques " + outcome(() -> usageClass.getMethod("queryUsageStats", int.class, long.class, long.class, String.class, int.class).invoke(usage, 0, 0L, 1L, pkg, 0)));

    // android.os.Debug, on this process: its private pages and what it can share.
    Class<?> debug = Class.forName("android.os.Debug");
    Object memory = Reflect.newInstance(Class.forName("android.os.Debug$MemoryInfo"));
    debug.getMethod("getMemoryInfo", memory.getClass()).invoke(null, memory);
    int pss = (Integer) Reflect.call(memory, "getTotalPss"), rss = (Integer) Reflect.call(memory, "getTotalRss");
    long now = (Long) debug.getMethod("getPss").invoke(null), resident = (Long) debug.getMethod("getRss").invoke(null);
    System.out.println("mémoire : plus de 10 Mo " + (pss > 10240 && now > 10240) + ", résidente au moins autant "
        + (rss >= pss && resident >= now) + ", résumé natif " + (Reflect.call(memory, "getMemoryStat", "summary.native-heap") != null)
        + ", d'un autre processus " + debug.getMethod("getPss", int.class, long[].class, long[].class).invoke(null, 0x7ffffffc, null, null));

    Object jobs = ServiceManager.getService("jobscheduler");
    Class<?> jobsClass = Class.forName("android.app.job.IJobScheduler");
    Class<?> jobInfo = Class.forName("android.app.job.JobInfo");
    Object builder = Class.forName("android.app.job.JobInfo$Builder").getConstructor(int.class, ComponentName.class)
        .newInstance(7, new ComponentName(pkg, pkg + ".MainActivity"));
    Object job = Reflect.call(builder, "build");
    Method schedule = jobsClass.getMethod("schedule", String.class, jobInfo);
    Method pending = jobsClass.getMethod("getAllPendingJobsInNamespace", String.class);
    System.out.println("tâches : en attente " + outcome(() -> ((ParceledListSlice<?>) pending.invoke(jobs, (Object) null)).getList().size())
        + ", une activité comme service "
        + outcome(() -> { try { return schedule.invoke(jobs, null, job); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", espace vide "
        + outcome(() -> { try { return pending.invoke(jobs, " "); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));

    Object cm = ServiceManager.getService("connectivity");
    Class<?> cmClass = Class.forName("android.net.IConnectivityManager");
    System.out.println("connectivité : proxy " + outcome(() -> cmClass.getMethod("getProxyForNetwork", Class.forName("android.net.Network")).invoke(cm, (Object) null))
        + ", réseau actif "
        + outcome(() -> { try { return cmClass.getMethod("getActiveNetwork").invoke(cm); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));

    Object lm = ServiceManager.getService("location");
    Class<?> lmClass = Class.forName("android.location.ILocationManager");
    System.out.println("position : fournisseurs " + outcome(() -> lmClass.getMethod("getAllProviders").invoke(lm))
        + ", passif " + outcome(() -> lmClass.getMethod("hasProvider", String.class).invoke(lm, "passive"))
        + ", activée " + outcome(() -> lmClass.getMethod("isLocationEnabledForUser", int.class).invoke(lm, 0))
        + ", dernière position "
        + outcome(() -> { try { return lmClass.getMethod("getLastLocation", String.class, Class.forName("android.location.LastLocationRequest"), String.class, String.class).invoke(lm, "passive", null, pkg, null); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));

    Object di = ServiceManager.getService("deviceidle");
    Class<?> diClass = Class.forName("android.os.IDeviceIdleController");
    System.out.println("veille : exemptée " + outcome(() -> diClass.getMethod("isPowerSaveWhitelistApp", String.class).invoke(di, pkg))
        + ", liste complète " + outcome(() -> diClass.getMethod("getFullPowerWhitelist").invoke(di))
        + ", exemption demandée "
        + outcome(() -> { try { diClass.getMethod("addPowerSaveWhitelistApp", String.class).invoke(di, pkg); return "acceptée"; } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
  }

  /**
   * The services GmsCore needs on Android 17, as an application without their permissions reaches
   * them: auth (BiometricManager), app_function, advanced_protection, media_session, statusbar,
   * domain_verification, the package installer, and SET_ALL_config of the settings provider.
   */
  static void platformServices17(String pkg) throws Exception {
    Object auth = ServiceManager.getService("auth");
    Method can = Class.forName("android.hardware.biometrics.IAuthService").getMethod("canAuthenticate", String.class,
        int.class, int.class, int.class);
    System.out.println("auth : " + outcome(() -> { try { return can.invoke(auth, pkg, 0, 0xff, 0); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
    Object ap = ServiceManager.getService("advanced_protection");
    System.out.println("protection avancée : " + outcome(() -> { try { return Class.forName("android.security.advancedprotection.IAdvancedProtectionService").getMethod("isAdvancedProtectionEnabled").invoke(ap); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
    Object ms = ServiceManager.getService("media_session");
    System.out.println("sessions multimédia : " + outcome(() -> { try { return Class.forName("android.media.session.ISessionManager").getMethod("getSessions", ComponentName.class, int.class, String.class).invoke(ms, null, 0, pkg); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
    Object sb = ServiceManager.getService("statusbar");
    System.out.println("barre d'état : tuile d'autrui " + outcome(() -> { try { Class.forName("com.android.internal.statusbar.IStatusBarService").getMethod("requestTileServiceListeningState", ComponentName.class, int.class).invoke(sb, new ComponentName("com.absent", "com.absent.Tile"), 0); return "acceptée"; } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", la sienne " + outcome(() -> { try { Class.forName("com.android.internal.statusbar.IStatusBarService").getMethod("requestTileServiceListeningState", ComponentName.class, int.class).invoke(sb, new ComponentName(pkg, pkg + ".Tile"), 0); return "acceptée"; } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
    Object dv = ServiceManager.getService("domain_verification");
    System.out.println("vérification de domaines : " + outcome(() -> { try { return Class.forName("android.content.pm.verify.domain.IDomainVerificationManager").getMethod("queryValidVerificationPackageNames").invoke(dv); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
    Object ts = ServiceManager.getService("textservices");
    Class<?> its = Class.forName("com.android.internal.textservice.ITextServicesManager");
    System.out.println("correcteur : activé " + outcome(() -> { try { return its.getMethod("isSpellCheckerEnabled", int.class).invoke(ts, 0); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", choisi " + outcome(() -> { try { return its.getMethod("getCurrentSpellChecker", int.class, String.class).invoke(ts, 0, null); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", installés " + outcome(() -> { try { return its.getMethod("getEnabledSpellCheckers", int.class).invoke(ts, 0); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", d'un autre utilisateur " + outcome(() -> { try { return its.getMethod("isSpellCheckerEnabled", int.class).invoke(ts, 10); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
    Object rs = ServiceManager.getService("restrictions");
    Class<?> irm = Class.forName("android.content.IRestrictionsManager");
    System.out.println("restrictions : les siennes " + outcome(() -> { try { Object b = irm.getMethod("getApplicationRestrictions", String.class).invoke(rs, pkg); return b.getClass().getMethod("size").invoke(b); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", d'autrui " + outcome(() -> { try { return irm.getMethod("getApplicationRestrictions", String.class).invoke(rs, "com.absent"); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", fournisseur " + outcome(() -> { try { return irm.getMethod("hasRestrictionsProvider").invoke(rs); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } })
        + ", approbation " + outcome(() -> { try { return irm.getMethod("createLocalApprovalIntent").invoke(rs); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
    Object installer = IPackageManager.class.getMethod("getPackageInstaller").invoke(ActivityThread.getPackageManager());
    System.out.println("installateur : sessions " + outcome(() -> ((ParceledListSlice<?>) installer.getClass().getMethod("getAllSessions", int.class).invoke(installer, 0)).getList().size()));
    Object am = ServiceManager.getService("activity");
    Object holder = am.getClass()
        .getMethod("getContentProvider", Class.forName("android.app.IApplicationThread"), String.class, String.class,
            int.class, boolean.class)
        .invoke(am, null, pkg, "settings", 0, true);
    Object provider = holder.getClass().getField("provider").get(holder);
    Class<?> attribution = Class.forName("android.content.AttributionSource");
    Object source = attribution.getConstructor(int.class, String.class, String.class).newInstance(10000, pkg, null);
    Method call = Class.forName("android.content.IContentProvider")
        .getMethod("call", attribution, String.class, String.class, String.class, Bundle.class);
    android.os.Bundle args = new android.os.Bundle();
    args.putString("_prefix", "sonde/");
    java.util.HashMap<String, String> flags = new java.util.HashMap<>();
    flags.put("sonde/a", "1");
    args.putSerializable("_flags", flags);
    System.out.println("réglages DeviceConfig : SET_ALL_config " + outcome(() -> { try { return call.invoke(provider, source, "settings", "SET_ALL_config", null, args); } catch (java.lang.reflect.InvocationTargetException e) { throw (Exception) e.getCause(); } }));
  }

  /**
   * The sticky ACTION_BATTERY_CHANGED, as registerReceiver(null, filter) returns it. Only what does
   * not depend on the machine is shown (its level and plug state are the host's).
   */
  /**
   * The "netstats" service: a datagram to the loopback is not counted, one to TEST-NET-1
   * (192.0.2.1, documentation addresses, never routed) is: 64 bytes, one packet. No interface.
   */
  static void netstats() throws Exception {
    Object ns = ServiceManager.getService("netstats");
    Method total = ns.getClass().getMethod("getTotalStats");
    Method iface = ns.getClass().getMethod("getIfaceStats", String.class);
    java.net.DatagramSocket socket = new java.net.DatagramSocket();
    byte[] data = new byte[64];
    Object before = total.invoke(ns);
    socket.send(new java.net.DatagramPacket(data, data.length, java.net.InetAddress.getByName("127.0.0.1"), 9));
    Object afterLoopback = total.invoke(ns);
    socket.send(new java.net.DatagramPacket(data, data.length, java.net.InetAddress.getByName("192.0.2.1"), 9));
    Object after = total.invoke(ns);
    socket.close();
    long tx0 = (Long) Reflect.get(before, "txBytes"), tx1 = (Long) Reflect.get(afterLoopback, "txBytes");
    long tx2 = (Long) Reflect.get(after, "txBytes");
    long p0 = (Long) Reflect.get(before, "txPackets"), p2 = (Long) Reflect.get(after, "txPackets");
    System.out.println("netstats : boucle locale +" + (tx1 - tx0) + " octets, 192.0.2.1 +" + (tx2 - tx1)
        + " octets et +" + (p2 - p0) + " paquet, interface wlan0 " + iface.invoke(ns, "wlan0")
        + ", interfaces mobiles " + ((String[]) ns.getClass().getMethod("getMobileIfaces").invoke(ns)).length);
  }

  static void stickyBattery(String pkg) throws Exception {
    Object am = ServiceManager.getService("activity");
    android.content.IntentFilter filter = (android.content.IntentFilter) Class.forName("android.content.IntentFilter")
        .getConstructor(String.class).newInstance("android.intent.action.BATTERY_CHANGED");
    Method register = Class.forName("android.app.IActivityManager").getMethod("registerReceiverWithFeature",
        Class.forName("android.app.IApplicationThread"), String.class, String.class, String.class,
        Class.forName("android.content.IIntentReceiver"), android.content.IntentFilter.class, String.class, int.class,
        int.class);
    Intent sticky = (Intent) register.invoke(am, null, pkg, null, null, null, filter, null, 0, 0);
    Bundle extras = (Bundle) Reflect.call(sticky, "getExtras");
    int level = extras.getInt("level", -1);
    System.out.println("batterie : " + sticky.getAction() + ", drapeaux 0x" + Integer.toHexString(sticky.getFlags())
        + ", échelle " + extras.getInt("scale", -1) + ", niveau entre 0 et 100 " + (level >= 0 && level <= 100)
        + ", clés " + new java.util.TreeSet<>(extras.keySet()).size());
  }

  private static Object unwrap(Method m, Object target, Object... args) throws Exception {
    try {
      return m.invoke(target, args);
    } catch (java.lang.reflect.InvocationTargetException e) {
      throw (Exception) e.getCause();
    }
  }

  /**
   * permissionmgr.getPermissionInfo on the platform's permissions, the platform package for
   * their labels, and legacy_permission, crossprofileapps and uimode as their managers call them.
   */
  static void permissions(String pkg) throws Exception {
    Object pm = ServiceManager.getService("permissionmgr");
    Method info = Class.forName("android.permission.IPermissionManager")
        .getMethod("getPermissionInfo", String.class, String.class, int.class);
    StringBuilder out = new StringBuilder("permissions :");
    for (String name : new String[] {"android.permission.ACCESS_COARSE_LOCATION", "android.permission.INTERNET",
        "android.permission.READ_SMS", "android.permission.INSTALL_PACKAGES", "com.absent.PERMISSION"}) {
      Object p = info.invoke(pm, name, pkg, 0);
      out.append(" ").append(name.substring(name.lastIndexOf('.') + 1)).append(" ");
      if (p == null) {
        out.append("inconnue");
        continue;
      }
      android.content.pm.PermissionInfo pi = (android.content.pm.PermissionInfo) p;
      out.append("niveau 0x").append(Integer.toHexString(pi.protectionLevel)).append(" drapeaux 0x")
          .append(Integer.toHexString(pi.flags)).append(" groupe ").append(pi.group).append(" paquet ")
          .append(pi.packageName).append(" libellé ").append(pi.labelRes != 0 ? "ressource" : "aucun")
          .append(" arrière-plan ").append(Reflect.get(pi, "backgroundPermission")).append(";");
    }
    System.out.println(out);
    // The image's split permissions, as PackageParser and PermissionController read them.
    Method splits = Class.forName("android.permission.IPermissionManager").getMethod("getSplitPermissions", boolean.class);
    StringBuilder derived = new StringBuilder();
    for (Object split : (java.util.List<?>) splits.invoke(pm, false)) {
      if (!"android.permission.WRITE_EXTERNAL_STORAGE".equals(Reflect.call(split, "getSplitPermission"))) continue;
      derived.append(" ").append(Reflect.call(split, "getNewPermissions")).append(" sous ").append(Reflect.call(split, "getTargetSdk"));
    }
    System.out.println("permissions dérivées : " + ((java.util.List<?>) splits.invoke(pm, false)).size() + " règles, "
        + ((java.util.List<?>) splits.invoke(pm, true)).size() + " avec les désactivées ; WRITE_EXTERNAL_STORAGE" + derived);
    ApplicationInfo platform = ActivityThread.getPackageManager().getApplicationInfo("android", 0, 0);
    System.out.println("plateforme : " + platform.packageName + ", uid " + platform.uid + ", " + platform.sourceDir
        + ", processus " + platform.processName);

    Object legacy = ServiceManager.getService("legacy_permission");
    Class<?> lc = Class.forName("android.permission.ILegacyPermissionManager");
    Method ids = lc.getMethod("checkDeviceIdentifierAccess", String.class, String.class, String.class, int.class, int.class);
    Method number = lc.getMethod("checkPhoneNumberAccess", String.class, String.class, String.class, int.class, int.class);
    int pid = android.os.Process.myPid();
    // The pid changes from run to run: shown as <pid>.
    System.out.println(("permissions anciennes : identifiants " + outcome(() -> unwrap(ids, legacy, pkg, "sonde", null, pid, 10000))
        + ", numéro " + outcome(() -> unwrap(number, legacy, pkg, "sonde", null, pid, 10000))
        + ", autre paquet " + outcome(() -> unwrap(ids, legacy, "com.absent", "sonde", null, pid, 10000))
        + ", autre uid " + outcome(() -> unwrap(ids, legacy, pkg, "sonde", null, pid, 10001)))
        .replace("pid " + pid, "pid <pid>").replace("pid=" + pid, "pid=<pid>"));

    Object cross = ServiceManager.getService("crossprofileapps");
    Class<?> cc = Class.forName("android.content.pm.ICrossProfileApps");
    System.out.println("profils : cibles " + outcome(() -> unwrap(cc.getMethod("getTargetUserProfiles", String.class), cross, pkg))
        + ", demande possible " + outcome(() -> unwrap(cc.getMethod("canRequestInteractAcrossProfiles", String.class), cross, pkg))
        + ", autre paquet " + outcome(() -> unwrap(cc.getMethod("canInteractAcrossProfiles", String.class), cross, "com.absent")));

    Object ui = ServiceManager.getService("uimode");
    Class<?> uc = Class.forName("android.app.IUiModeManager");
    System.out.println("mode d'interface : type " + outcome(() -> unwrap(uc.getMethod("getCurrentModeType", int.class), ui, 0))
        + ", nuit " + outcome(() -> unwrap(uc.getMethod("getNightMode", int.class), ui, 0))
        + ", verrouillé " + outcome(() -> unwrap(uc.getMethod("isUiModeLocked"), ui))
        + ", contraste " + outcome(() -> unwrap(uc.getMethod("getContrast", int.class), ui, 0))
        + ", inversion " + outcome(() -> unwrap(uc.getMethod("getForceInvertState", int.class), ui, 0)));

    // Parcel.appendFrom of a range holding a binder (an IAccountManagerResponse in a Bundle, as
    // GmsCore's account picker passes it): the same object comes out of the copy, renumbered.
    android.os.Parcel from = android.os.Parcel.obtain();
    android.os.Binder token = new android.os.Binder();
    from.writeInt(7);
    from.writeStrongBinder(token);
    from.writeInt(9);
    android.os.Parcel to = android.os.Parcel.obtain();
    to.writeInt(1);
    to.writeStrongBinder(new android.os.Binder());
    to.appendFrom(from, 4, from.dataSize() - 4);
    to.setDataPosition(0);
    System.out.println("Parcel : appendFrom " + to.readInt() + ", premier binder " + (to.readStrongBinder() != token)
        + ", binder copié identique " + (to.readStrongBinder() == token) + ", suite " + to.readInt());
    from.recycle();
    to.recycle();

    // Services of recent Android versions GmsCore asks: the serial number (device_identifiers,
    // refused without READ_PRIVILEGED_PHONE_STATE to an application targeting Android 10+),
    // the grammatical gender, supervision; the running services (getServices).
    Object identifiers = ServiceManager.getService("device_identifiers");
    Class<?> ic = Class.forName("android.os.IDeviceIdentifiersPolicyService");
    Object gender = ServiceManager.getService("grammatical_inflection");
    Class<?> gc = Class.forName("android.app.IGrammaticalInflectionManager");
    Class<?> attribution = Class.forName("android.content.AttributionSource");
    Object supervision = ServiceManager.getService("supervision");
    Class<?> sc = Class.forName("android.app.supervision.ISupervisionManager");
    Object am = ServiceManager.getService("activity");
    System.out.println("identifiants : série " + outcome(() -> unwrap(ic.getMethod("getSerialForPackage", String.class, String.class), identifiers, pkg, null))
        + ", genre grammatical " + outcome(() -> unwrap(gc.getMethod("peekSystemGrammaticalGenderByUserId", attribution, int.class), gender, null, 0))
        + ", supervision " + outcome(() -> unwrap(sc.getMethod("isSupervisionEnabledForUser", int.class), supervision, 0))
        + ", services en cours " + outcome(() -> ((java.util.List<?>) unwrap(Class.forName("android.app.IActivityManager")
            .getMethod("getServices", int.class, int.class), am, 10, 0)).size())
        + ", singe " + outcome(() -> unwrap(Class.forName("android.app.IActivityManager").getMethod("isUserAMonkey"), am)));

    // What KeyguardManager.isDeviceSecure and isDeviceLocked ask the "trust" service: no credential.
    Object trust = ServiceManager.getService("trust");
    Class<?> tc = Class.forName("android.app.trust.ITrustManager");
    System.out.println("confiance : sécurisé " + outcome(() -> unwrap(tc.getMethod("isDeviceSecure", int.class, int.class), trust, 0, 0))
        + ", verrouillé " + outcome(() -> unwrap(tc.getMethod("isDeviceLocked", int.class, int.class), trust, 0, 0))
        + ", agents " + outcome(() -> unwrap(tc.getMethod("isTrustUsuallyManaged", int.class), trust, 0)));

    // What GmsCore asks the package manager about installs, and the thermal status of PowerManager.
    Object packageService = ServiceManager.getService("package");
    Class<?> pmc = Class.forName("android.content.pm.IPackageManager");
    Object thermal = ServiceManager.getService("thermalservice");
    Class<?> thc = Class.forName("android.os.IThermalService");
    System.out.println("installations : installateur " + outcome(() -> unwrap(pmc.getMethod("getInstallerPackageName", String.class), packageService, pkg))
        + ", inconnu " + outcome(() -> unwrap(pmc.getMethod("getInstallerPackageName", String.class), packageService, "aa.inconnu"))
        + ", applications installées " + outcome(() -> ((android.content.pm.ParceledListSlice<?>) unwrap(
            pmc.getMethod("getInstalledApplications", long.class, int.class), packageService, 0L, 0)).getList().size())
        + ", source " + outcome(() -> unwrap(pmc.getMethod("getInstallSourceInfo", String.class, int.class), packageService, pkg, 0) != null)
        + ", état thermique " + outcome(() -> unwrap(thc.getMethod("getCurrentThermalStatus"), thermal))
        + ", marge " + outcome(() -> unwrap(thc.getMethod("getThermalHeadroom", int.class), thermal, 10))
        + ", seuils " + outcome(() -> unwrap(thc.getMethod("getThermalHeadroomThresholds"), thermal)));

    // The performance hints of a device without the power HAL: a manager, no session.
    Class<?> phc = Class.forName("android.os.PerformanceHintManager");
    Method create = phc.getDeclaredMethod("create");
    create.setAccessible(true);
    Object hints = create.invoke(null);
    Method session = phc.getMethod("createHintSession", int[].class, long.class);
    System.out.println("performances : cadence " + outcome(() -> unwrap(phc.getMethod("getPreferredUpdateRateNanos"), hints))
        + ", session " + outcome(() -> unwrap(session, hints, new int[] {android.os.Process.myTid()}, 16666666L))
        + ", sans fil " + outcome(() -> unwrap(session, hints, new int[0], 16666666L)));
  }

  /** The notification channels as NotificationManager.createNotificationChannels and getNotificationChannel call them. */
  /** A notification on a channel, as Notification.Builder leaves it for the service. */
  static android.app.Notification notification(String channel, int flags) {
    android.app.Notification n = new android.app.Notification();
    Reflect.set(n, "mChannelId", channel);
    n.flags = flags;
    return n;
  }

  /**
   * Notifications as NotificationManager.notify, cancel and getActiveNotifications call the
   * service: posting, updating (same id), a channel that does not exist, the foreground service
   * flag of an application that is not one, canceling, another package.
   */
  static void notifications(String pkg) {
    INotificationManager service = INotificationManager.Stub.asInterface(ServiceManager.getService("notification"));
    StringBuilder out = new StringBuilder("notifications :");
    service.enqueueNotificationWithTag(pkg, pkg, null, 7, notification("minuteurs", 0), 0);
    service.enqueueNotificationWithTag(pkg, pkg, null, 7, notification("minuteurs", 0), 0);
    service.enqueueNotificationWithTag(pkg, pkg, "t", 8, notification("absent", 0), 0);
    service.enqueueNotificationWithTag(pkg, pkg, null, 9, notification("minuteurs", 0x40 | 0x10), 0);
    List<?> active = service.getAppActiveNotifications(pkg, 0).getList();
    out.append(" actives");
    for (Object o : active) {
      android.service.notification.StatusBarNotification n = (android.service.notification.StatusBarNotification) o;
      out.append(" ").append(n.getId()).append(" (drapeaux 0x").append(Integer.toHexString(n.getNotification().flags))
          .append(")");
    }
    service.cancelNotificationWithTag(pkg, pkg, null, 7, 0);
    out.append(" ; 7 annulée : reste ").append(service.getAppActiveNotifications(pkg, 0).getList().size());
    service.cancelAllNotifications(pkg, 0);
    out.append(", toutes annulées : reste ").append(service.getAppActiveNotifications(pkg, 0).getList().size());
    try {
      service.enqueueNotificationWithTag("com.absent", pkg, null, 1, notification("minuteurs", 0), 0);
      out.append(", autre paquet accepté");
    } catch (RuntimeException e) {
      out.append(", autre paquet ").append(e.getClass().getSimpleName());
    }
    System.out.println(out);
  }

  static void channels(String pkg) {
    INotificationManager service = INotificationManager.Stub.asInterface(ServiceManager.getService("notification"));
    StringBuilder out = new StringBuilder("canaux :");
    NotificationChannel alarms = new NotificationChannel("alarmes", "Alarmes", 4);
    alarms.setDescription("Réveils");
    NotificationChannel timers = new NotificationChannel("minuteurs", "Minuteurs", 3);
    service.createNotificationChannels(pkg, new ParceledListSlice<>(java.util.Arrays.asList(alarms, timers)));
    alarms.setName("modifié par l'application après coup");
    NotificationChannel read = service.getNotificationChannel(pkg, 0, pkg, "alarmes");
    out.append(" créés ").append(service.getNotificationChannels(pkg, pkg, 0).getList().size())
        .append(", lu « ").append(read.getName()).append(" », ").append(read.getDescription())
        .append(", importance ").append(read.getImportance()).append(" (origine ").append(read.getOriginalImportance())
        .append("), copie distincte ").append(read != alarms);
    // Again from the application: importance may only go down, the description follows.
    NotificationChannel again = new NotificationChannel("alarmes", "Alarmes", 5);
    again.setDescription("Réveils et alarmes");
    service.createNotificationChannels(pkg, new ParceledListSlice<>(java.util.Arrays.asList(again)));
    read = service.getNotificationChannel(pkg, 0, pkg, "alarmes");
    out.append(" ; recréé : importance ").append(read.getImportance()).append(", ").append(read.getDescription());
    service.deleteNotificationChannel(pkg, "minuteurs");
    out.append(" ; supprimé : ").append(service.getNotificationChannel(pkg, 0, pkg, "minuteurs"))
        .append(", reste ").append(service.getNotificationChannels(pkg, pkg, 0).getList().size());
    service.createNotificationChannels(pkg, new ParceledListSlice<>(java.util.Arrays.asList(timers)));
    out.append(", restauré ").append(service.getNotificationChannel(pkg, 0, pkg, "minuteurs") != null);
    String[] refusals = {"miscellaneous", "groupe absent", "importance 9", "sans nom", "autre paquet"};
    for (String r : refusals) {
      try {
        NotificationChannel c = new NotificationChannel(r.equals("miscellaneous") ? "miscellaneous" : "x",
            r.equals("sans nom") ? "" : "X", r.equals("importance 9") ? 9 : 3);
        if (r.equals("groupe absent")) c.setGroup("absent");
        if (r.equals("autre paquet")) {
          service.getNotificationChannels(pkg, "com.absent", 0);
        } else {
          service.createNotificationChannels(pkg, new ParceledListSlice<>(java.util.Arrays.asList(c)));
        }
        out.append(", ").append(r).append(" accepté");
      } catch (RuntimeException e) {
        out.append(", ").append(r).append(" ").append(e.getClass().getSimpleName());
      }
    }
    System.out.println(out);
  }

  /** An alarm listener as AlarmManager's ListenerWrapper is seen by the service: a binder. */
  static IAlarmListener listener() {
    return listener(new ArrayList<>(), "");
  }

  /** A listener that writes down its deliveries, then completes them as ListenerWrapper does. */
  static IAlarmListener listener(List<String> fired, String name) {
    Binder binder = new Binder();
    return new IAlarmListener() {
      @Override
      public android.os.IBinder asBinder() {
        return binder;
      }

      @Override
      public void doAlarm(android.app.IAlarmCompleteListener callback) {
        synchronized (fired) {
          fired.add(name);
          fired.notifyAll();
        }
        callback.alarmComplete(binder);
      }
    };
  }

  /** The "alarm" service as AlarmManager.setImpl, remove and getNextAlarmClock call it. */
  static void alarms(String pkg) {
    IAlarmManager service = IAlarmManager.Stub.asInterface(ServiceManager.getService("alarm"));
    StringBuilder out = new StringBuilder("alarmes :");
    long now = System.currentTimeMillis();
    IAlarmListener wake = listener();
    IAlarmListener other = listener();
    AlarmManager.AlarmClockInfo first = new AlarmManager.AlarmClockInfo(now + 7_200_000L, null);
    AlarmManager.AlarmClockInfo later = new AlarmManager.AlarmClockInfo(now + 10_800_000L, null);
    // RTC_WAKEUP alarm clock in 2 h, ELAPSED_REALTIME alarm without clock in 1 h.
    service.set(pkg, 0, now + 7_200_000L, 0, 0, 0, null, wake, "réveil", null, first);
    service.set(pkg, 3, android.os.SystemClock.elapsedRealtime() + 3_600_000L, 0, 0, 0, null, other, "autre", null, null);
    out.append(" prochaine = réveil ").append(service.getNextAlarmClock(0) == first);
    service.set(pkg, 0, now + 10_800_000L, 0, 0, 0, null, wake, "réveil", null, later);
    out.append(", remplacée ").append(service.getNextAlarmClock(0) == later);
    service.remove(null, wake);
    out.append(", retirée ").append(service.getNextAlarmClock(0));
    service.set(pkg, 0, now, 0, 0, 0, null, null, null, null, first);
    out.append(", sans destinataire ").append(service.getNextAlarmClock(0));
    String[] refusals = {"type 7", "répétée avec écouteur", "autre paquet"};
    for (String r : refusals) {
      try {
        if (r.equals("type 7")) service.set(pkg, 7, now, 0, 0, 0, null, other, null, null, null);
        if (r.equals("répétée avec écouteur")) service.set(pkg, 0, now, 0, 60_000L, 0, null, other, null, null, null);
        if (r.equals("autre paquet")) service.set("com.absent", 0, now, 0, 0, 0, null, other, null, null, null);
        out.append(", ").append(r).append(" accepté");
      } catch (RuntimeException e) {
        out.append(", ").append(r).append(" ").append(e.getClass().getSimpleName());
      }
    }
    // Delivery: two ELAPSED_REALTIME listener alarms, in 300 then 100 ms, fire in time order.
    List<String> fired = new ArrayList<>();
    long soon = android.os.SystemClock.elapsedRealtime();
    service.set(pkg, 3, soon + 300, 0, 0, 0, null, listener(fired, "B"), "B", null, null);
    service.set(pkg, 3, soon + 100, 0, 0, 0, null, listener(fired, "A"), "A", null, null);
    synchronized (fired) {
      long deadline = System.currentTimeMillis() + 10_000;
      while (fired.size() < 2 && System.currentTimeMillis() < deadline) {
        try {
          fired.wait(100);
        } catch (InterruptedException e) {
          break;
        }
      }
      out.append(", livrées ").append(fired);
    }
    out.append(", réveil hors veille ").append(service.getNextWakeFromIdleTime() == Long.MAX_VALUE ? "jamais" : "prévu")
        .append(", alarmes exactes (cible 34, sans permission) ").append(service.canScheduleExactAlarms(pkg));
    System.out.println(out);
  }

  /**
   * The intent senders as PendingIntent.getService, cancel and AlarmManager.set use them
   * (PendingIntentController): one record per key, the flags NO_CREATE, CANCEL_CURRENT and
   * IMMUTABLE, the refusals, and a canceled pending intent taking its alarm with it.
   */
  static void intentSenders(String pkg) {
    android.app.IActivityManager am = android.app.IActivityManager.Stub.asInterface(ServiceManager.getService("activity"));
    IAlarmManager alarm = IAlarmManager.Stub.asInterface(ServiceManager.getService("alarm"));
    final int service = 4;  // ActivityManager.INTENT_SENDER_SERVICE
    final int immutable = 1 << 26, noCreate = 1 << 29, cancelCurrent = 1 << 28, mutable = 1 << 25;
    StringBuilder out = new StringBuilder("intentions différées :");
    Intent explicit = new Intent("aa.REVEIL");
    explicit.setComponent(new ComponentName(pkg, pkg + ".Reveil"));
    out.append(" absente ").append(am.getIntentSenderWithFeature(service, pkg, null, null, null, 1,
        new Intent[] {new Intent(explicit)}, null, immutable | noCreate, null, 0));
    android.content.IIntentSender a = am.getIntentSenderWithFeature(service, pkg, null, null, null, 1,
        new Intent[] {new Intent(explicit)}, null, immutable, null, 0);
    android.content.IIntentSender same = am.getIntentSenderWithFeature(service, pkg, null, null, null, 1,
        new Intent[] {new Intent(explicit)}, null, immutable | noCreate, null, 0);
    android.content.IIntentSender code2 = am.getIntentSenderWithFeature(service, pkg, null, null, null, 2,
        new Intent[] {new Intent(explicit)}, null, immutable, null, 0);
    out.append(", même clé ").append(same == a).append(", autre code ").append(code2 != a);
    android.app.ActivityManager.PendingIntentInfo info = am.getInfoForIntentSender(a);
    out.append(", créateur ").append(info.getCreatorPackage()).append(" immuable ").append(info.isImmutable())
        .append(" type ").append(info.getIntentSenderType());
    android.content.IIntentSender replaced = am.getIntentSenderWithFeature(service, pkg, null, null, null, 1,
        new Intent[] {new Intent(explicit)}, null, immutable | cancelCurrent, null, 0);
    out.append(", remplacée ").append(replaced != a);
    long now = System.currentTimeMillis();
    AlarmManager.AlarmClockInfo clock = new AlarmManager.AlarmClockInfo(now + 3_600_000L, null);
    alarm.set(pkg, 0, now + 3_600_000L, 0, 0, 0, new android.app.PendingIntent(replaced), null, null, null, clock);
    out.append(", alarme ").append(alarm.getNextAlarmClock(0) == clock);
    am.cancelIntentSender(replaced);
    out.append(", annulée : alarme ").append(alarm.getNextAlarmClock(0)).append(", relue ")
        .append(am.getIntentSenderWithFeature(service, pkg, null, null, null, 1, new Intent[] {new Intent(explicit)},
            null, immutable | noCreate, null, 0));
    String[] refusals = {"implicite modifiable", "autre paquet", "utilisateur 10", "tableau vide"};
    for (String r : refusals) {
      try {
        if (r.equals("implicite modifiable")) {
          am.getIntentSenderWithFeature(service, pkg, null, null, null, 3, new Intent[] {new Intent("aa.REVEIL")}, null,
              mutable, null, 0);
        }
        if (r.equals("autre paquet")) {
          am.getIntentSenderWithFeature(service, "com.absent", null, null, null, 3, new Intent[] {new Intent(explicit)},
              null, immutable, null, 0);
        }
        if (r.equals("utilisateur 10")) {
          am.getIntentSenderWithFeature(service, pkg, null, null, null, 3, new Intent[] {new Intent(explicit)}, null,
              immutable, null, 10);
        }
        if (r.equals("tableau vide")) {
          am.getIntentSenderWithFeature(service, pkg, null, null, null, 3, new Intent[0], null, immutable, null, 0);
        }
        out.append(", ").append(r).append(" accepté");
      } catch (RuntimeException e) {
        out.append(", ").append(r).append(" ").append(e.getClass().getSimpleName());
      }
    }
    System.out.println(out);
  }

  /** A real ContentObserver that writes down the URIs it is told about. */
  static final class Recorder extends ContentObserver {
    final String name;
    final List<String> seen;

    Recorder(String name, List<String> seen) {
      super(null); // no Handler: ContentObserver.dispatchChange calls onChange at once
      this.name = name;
      this.seen = seen;
    }

    @Override
    public void onChange(boolean selfChange, Uri uri) {
      seen.add(name + (selfChange ? "(soi)" : "") + " " + uri.getPathSegments());
    }
  }

  /**
   * The "content" service as ContentResolver.registerContentObserver and notifyChange call it,
   * with real ContentObservers: the tree of ContentService.ObserverNode decides who is told.
   */
  static void content(String pkg) throws Exception {
    IContentService service = ContentResolver.getContentService();
    List<String> seen = new ArrayList<>();
    Recorder notes = new Recorder("A", seen); // content://aa.probe/notes and its descendants
    Recorder one = new Recorder("B", seen); // content://aa.probe/notes/1 only
    Recorder other = new Recorder("C", seen); // content://aa.probe/other and its descendants
    service.registerContentObserver(Uri.parse("content://aa.probe/notes"), true, notes.getContentObserver(), 0, 34);
    service.registerContentObserver(Uri.parse("content://aa.probe/notes/1"), false, one.getContentObserver(), 0, 34);
    service.registerContentObserver(Uri.parse("content://aa.probe/other"), true, other.getContentObserver(), 0, 34);
    StringBuilder out = new StringBuilder("contenu :");
    String[][] steps = {{"notes/1", "0", "-"}, {"notes", "2", "-"}, {"notes/1", "0", "B"}, {"notes/1", "0", "retrait A"}};
    for (String[] step : steps) {
      seen.clear();
      if (step[2].equals("retrait A")) service.unregisterContentObserver(notes.getContentObserver());
      IContentObserver sender = step[2].equals("B") ? one.getContentObserver() : null;
      service.notifyChange(new Uri[] {Uri.parse("content://aa.probe/" + step[0])}, sender, false,
          Integer.parseInt(step[1]), 0, 34, pkg);
      out.append(" ").append(step[0]).append(" drapeaux ").append(step[1])
          .append(step[2].equals("-") ? "" : " (" + (step[2].equals("B") ? "envoyé par B" : step[2]) + ")")
          .append(" → ").append(seen).append(" ;");
    }
    try {
      service.registerContentObserver(Uri.parse("content://aa.probe/notes"), true, other.getContentObserver(), -1, 34);
      out.append(" tous les utilisateurs : accepté");
    } catch (SecurityException e) {
      out.append(" tous les utilisateurs : SecurityException");
    }
    System.out.println(out);
  }

  /**
   * The "settings" provider as ActivityThread.acquireProvider obtains it from the activity
   * service, called like Settings.NameValueCache does (reflection: IContentProvider and
   * AttributionSource are not declared in stubs/).
   */
  static void settings(String pkg) throws Exception {
    Object am = ServiceManager.getService("activity");
    Object holder = am.getClass()
        .getMethod("getContentProvider", Class.forName("android.app.IApplicationThread"), String.class, String.class,
            int.class, boolean.class)
        .invoke(am, null, pkg, "settings", 0, true);
    Object provider = holder.getClass().getField("provider").get(holder);
    Class<?> attribution = Class.forName("android.content.AttributionSource");
    Object source = attribution.getConstructor(int.class, String.class, String.class).newInstance(10000, pkg, null);
    Method call = Class.forName("android.content.IContentProvider")
        .getMethod("call", attribution, String.class, String.class, String.class, Bundle.class);
    String[] read = new String[6];
    String[][] requests = {{"GET_secure", "android_id"}, {"GET_secure", "android_id"}, {"GET_global", "device_provisioned"},
        {"PUT_system", "aa_probe"}, {"GET_global", "absent"}, {"GET_global", "boot_count"}};
    for (int i = 0; i < requests.length; i++) {
      Bundle extras = null;
      if (requests[i][0].startsWith("PUT")) {
        extras = new Bundle();
        extras.putString("value", "1");
      }
      Bundle out = (Bundle) call.invoke(provider, source, "settings", requests[i][0], requests[i][1], extras);
      read[i] = out == null ? null : out.getString("value");
    }
    Bundle written = (Bundle) call.invoke(provider, source, "settings", "GET_system", "aa_probe", null);
    System.out.println("réglages : android_id "
        + (read[0] != null && read[0].matches("[0-9a-f]{16}") ? "de 16 chiffres hexadécimaux" : read[0]) + ", stable "
        + read[0].equals(read[1]) + ", device_provisioned " + read[2] + ", écrit puis lu " + written.getString("value")
        + ", inconnu " + read[4] + ", démarrages " + read[5]);
  }

  /**
   * Checks that each public method of the services (and of the binder objects they declare)
   * overrides a method of the framework's interface. The host code is compiled against
   * hand-written declarations (stubs/): one out of step with framework.jar compiles, yet its
   * implementation is never called.
   */
  static void checkOverrides() {
    List<Class<?>> classes = new ArrayList<>();
    for (String name : ServiceManager.listServices()) addBinderClasses(ServiceManager.getService(name).getClass(), classes);
    int methods = 0;
    List<String> orphans = new ArrayList<>();
    for (Class<?> cls : classes) {
      for (Method m : cls.getDeclaredMethods()) {
        int mod = m.getModifiers();
        if (!Modifier.isPublic(mod) || Modifier.isStatic(mod) || m.isSynthetic() || m.isBridge()) continue;
        methods++;
        if (!overrides(cls.getSuperclass(), m)) orphans.add(cls.getSimpleName() + "." + m.getName());
      }
    }
    System.out.println("surcharges : " + methods + " méthodes dans " + classes.size() + " classes, "
        + (orphans.isEmpty() ? "toutes reconnues" : "orphelines " + orphans));
  }

  private static void addBinderClasses(Class<?> cls, List<Class<?>> out) {
    if (out.contains(cls) || !Binder.class.isAssignableFrom(cls)) return;
    out.add(cls);
    for (Class<?> inner : cls.getDeclaredClasses()) addBinderClasses(inner, out);
  }

  private static boolean overrides(Class<?> parent, Method m) {
    try {
      return parent.getMethod(m.getName(), m.getParameterTypes()).getReturnType() == m.getReturnType();
    } catch (NoSuchMethodException e) {
      return false;
    }
  }

  /**
   * Calls an application without the permission is refused, with ContentService's and
   * StatsManagerService's messages: sync settings (READ_SYNC_SETTINGS, WRITE_SYNC_SETTINGS), sync
   * state (READ_SYNC_STATS), the content cache (CACHE_CONTENT), a pull atom callback
   * (REGISTER_STATS_PULL_ATOM).
   */
  static void refusals(String pkg) throws Exception {
    Object content = Class.forName("android.content.ContentResolver").getMethod("getContentService").invoke(null);
    android.accounts.Account account = new android.accounts.Account("sonde", "com.example");
    Object stats = ServiceManager.getService("statsmanager");
    Object[][] calls = {
        {content, "getIsSyncable", new Class<?>[] {android.accounts.Account.class, String.class}, new Object[] {account, "aa.data"}},
        {content, "setMasterSyncAutomatically", new Class<?>[] {boolean.class}, new Object[] {false}},
        {content, "isSyncActive", new Class<?>[] {android.accounts.Account.class, String.class, ComponentName.class},
            new Object[] {account, "aa.data", null}},
        {content, "getCache", new Class<?>[] {String.class, Uri.class, int.class}, new Object[] {pkg, Uri.parse("content://aa.data"), 0}},
        {stats, "registerPullAtomCallback", new Class<?>[] {int.class, long.class, long.class, int[].class,
            Class.forName("android.os.IPullAtomCallback")}, new Object[] {100000, 0L, 0L, new int[0], null}},
    };
    StringBuilder out = new StringBuilder("refus :");
    for (Object[] c : calls) {
      try {
        c[0].getClass().getMethod((String) c[1], (Class<?>[]) c[2]).invoke(c[0], (Object[]) c[3]);
        out.append(" ").append(c[1]).append(" accepté ;");
      } catch (java.lang.reflect.InvocationTargetException e) {
        out.append(" ").append(c[1]).append(" : ").append(e.getCause().getMessage()).append(" ;");
      }
    }
    System.out.println(out);
  }
}
