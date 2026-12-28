package aa.host;

import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Self-test of the platform services and natives as an application reaches them, run in the
 * process of platform-demo once its activity is in the foreground (ProcessLauncher --probe):
 * ShortcutManager, sync settings and adapters (ContentResolver), the content cache, StatsManager,
 * SubscriptionManager, OverlayManager, StorageManager, SensorManager, DrmManagerClient,
 * Debug.getMemInfo, ContentResolver.getType, FileObserver, the Binder calling identity, SQLite's
 * LOCALIZED and PHONEBOOK collations, ActivityManager.getAppTasks and MediaCodec. Each line is
 * what Android 17 answers on a device like AnyAndroid's (no telephony, no sensor, no DRM engine,
 * no codec, no statsd).
 */
public final class PlatformProbe {
  private PlatformProbe() {}

  interface Check {
    String run() throws Throwable;
  }

  static void check(String what, Check c) {
    String result;
    try {
      result = c.run();
    } catch (Throwable t) {
      while (t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null) t = t.getCause();
      result = "échec : " + t.getClass().getName() + (t.getMessage() == null ? "" : " (" + t.getMessage() + ")");
    }
    System.out.println(what + " : " + result);
  }

  // --- Reflection with explicit parameter types ----------------------------------------------

  static Method method(Class<?> c, String name, Class<?>... types) throws NoSuchMethodException {
    for (Class<?> k = c; k != null; k = k.getSuperclass()) {
      try {
        Method m = k.getDeclaredMethod(name, types);
        m.setAccessible(true);
        return m;
      } catch (NoSuchMethodException e) {
        // the superclass
      }
    }
    return c.getMethod(name, types);
  }

  static Object call(Object target, String name, Class<?>[] types, Object... args) throws Exception {
    return method(target.getClass(), name, types).invoke(target, args);
  }

  static Object call(Object target, String name) throws Exception {
    return call(target, name, new Class<?>[0]);
  }

  static Object stat(String cls, String name, Class<?>[] types, Object... args) throws Exception {
    return method(Class.forName(cls), name, types).invoke(null, args);
  }

  static Class<?> type(String name) throws ClassNotFoundException {
    return Class.forName(name);
  }

  static final Class<?>[] NONE = new Class<?>[0];
  static final Class<?>[] STRING = {String.class};

  static Object context;
  static String pkg;

  static Object service(String name) throws Exception {
    return call(context, "getSystemService", STRING, name);
  }

  public static void run(Object app) {
    context = app;
    try {
      pkg = (String) call(app, "getPackageName");
    } catch (Exception e) {
      throw new IllegalStateException(e);
    }
    check("raccourcis", PlatformProbe::shortcuts);
    check("adaptateurs de synchronisation", PlatformProbe::syncAdapters);
    check("réglages de synchronisation", PlatformProbe::syncSettings);
    check("cache de contenu", PlatformProbe::contentCache);
    check("statistiques", PlatformProbe::stats);
    check("abonnements téléphoniques", PlatformProbe::subscriptions);
    check("overlays", PlatformProbe::overlays);
    check("volumes de stockage", PlatformProbe::volumes);
    check("capteurs", PlatformProbe::sensors);
    check("DRM", PlatformProbe::drm);
    check("mémoire", PlatformProbe::memory);
    check("état du processus", PlatformProbe::processStatus);
    check("batterie", PlatformProbe::battery);
    check("signatures", PlatformProbe::signatures);
    check("composants d'un paquet", PlatformProbe::components);
    check("résolution d'un service", PlatformProbe::resolveService);
    check("configuration de l'appareil", PlatformProbe::deviceConfiguration);
    check("EGL", PlatformProbe::egl);
    check("réseau", PlatformProbe::network);
    check("Wi-Fi", PlatformProbe::wifi);
    check("rappel du réseau par défaut", PlatformProbe::defaultNetworkCallback);
    check("économiseur de données", PlatformProbe::dataSaver);
    check("métriques de fenêtre possibles", PlatformProbe::possibleWindowMetrics);
    check("stockage et USB", PlatformProbe::storageAndUsb);
    check("type d'un contenu", PlatformProbe::contentTypes);
    check("FileObserver", PlatformProbe::fileObserver);
    check("identité Binder", PlatformProbe::identity);
    check("collations SQLite", PlatformProbe::collations);
    check("MediaCodec", PlatformProbe::mediaCodec);
    check("verrou de veille", PlatformProbe::wakeLock);
    check("AudioManager", PlatformProbe::audioDevices);
    check("XML lu jusqu'au bout", PlatformProbe::finishedXml);
    check("tâches de l'application", PlatformProbe::appTasks);
  }

  // --- PowerManager.WakeLock ---------------------------------------------------------------------

  /** The application a held lock works for: anyone may take it back, only the system names another. */
  static String wakeLock() throws Exception {
    Object lock = call(service("power"), "newWakeLock", new Class<?>[] {int.class, String.class}, 1 /* PARTIAL_WAKE_LOCK */,
        "aa:sonde");
    Class<?> source = type("android.os.WorkSource");
    call(lock, "acquire");
    StringBuilder out = new StringBuilder("tenu ").append(call(lock, "isHeld"));
    Object own = source.getConstructor(int.class).newInstance(android.os.Process.myUid());
    try {
      call(lock, "setWorkSource", new Class<?>[] {source}, own);
      out.append(", pour un autre accepté");
    } catch (java.lang.reflect.InvocationTargetException e) {
      out.append(", pour un autre ").append(e.getCause().getClass().getSimpleName());
    }
    call(lock, "setWorkSource", new Class<?>[] {source}, new Object[] {null});
    call(lock, "release");
    return out.append(", repris, tenu ").append(call(lock, "isHeld")).toString();
  }

  // --- XmlBlock.Parser -----------------------------------------------------------------------------

  /** A compiled XML parser closes itself at the end of its document: its getters then have neutral answers. */
  static String finishedXml() throws Exception {
    Object parser = call(call(context, "getResources"), "getLayout", new Class<?>[] {int.class},
        0x01090003 /* android.R.layout.simple_list_item_1 */);
    String tags = "";
    int event;
    while ((event = (Integer) call(parser, "next")) != 1 /* END_DOCUMENT */) {
      if (event == 2 /* START_TAG */) tags += call(parser, "getName") + " ";
    }
    StringBuilder out = new StringBuilder(tags).append("puis nom ").append(call(parser, "getName")).append(", texte ")
        .append(call(parser, "getText")).append(", espace de noms « ").append(call(parser, "getNamespace"))
        .append(" », suite ").append(call(parser, "next"));
    for (String getter : new String[] {"getLineNumber", "getStyleAttribute"}) {
      try {
        out.append(", ").append(getter).append(' ').append(call(parser, getter));
      } catch (java.lang.reflect.InvocationTargetException e) {
        out.append(' ').append(e.getCause().getClass().getSimpleName()).append(" (").append(e.getCause().getMessage())
            .append(')');
      }
    }
    return out.toString();
  }

  // --- ShortcutManager -------------------------------------------------------------------------

  static Object shortcut(String id, String label) throws Exception {
    Class<?> builder = type("android.content.pm.ShortcutInfo$Builder");
    Object b = builder.getConstructor(type("android.content.Context"), String.class).newInstance(context, id);
    call(b, "setShortLabel", new Class<?>[] {CharSequence.class}, label);
    call(b, "setIntent", new Class<?>[] {type("android.content.Intent")}, new android.content.Intent("android.intent.action.VIEW"));
    return call(b, "build");
  }

  static String ids(Object list) throws Exception {
    List<String> out = new ArrayList<>();
    for (Object s : (List<?>) list) out.add(call(s, "getId") + "=" + call(s, "getShortLabel"));
    return out.toString();
  }

  static String shortcuts() throws Exception {
    Object sm = service("shortcut");
    Class<?>[] list = {List.class};
    StringBuilder out = new StringBuilder();
    out.append("posés ").append(call(sm, "setDynamicShortcuts", list, Arrays.asList(shortcut("a", "A"), shortcut("b", "B"))));
    out.append(" ").append(ids(call(sm, "getDynamicShortcuts")));
    call(sm, "addDynamicShortcuts", list, Arrays.asList(shortcut("c", "C")));
    call(sm, "updateShortcuts", list, Arrays.asList(shortcut("a", "A2"), shortcut("z", "Z")));
    call(sm, "removeDynamicShortcuts", list, Arrays.asList("b"));
    out.append(", après ajout, mise à jour et retrait ").append(ids(call(sm, "getDynamicShortcuts")));
    out.append(", manifeste ").append(((List<?>) call(sm, "getManifestShortcuts")).size());
    out.append(", épinglés ").append(((List<?>) call(sm, "getPinnedShortcuts")).size());
    out.append(", maximum ").append(call(sm, "getMaxShortcutCountPerActivity"));
    out.append(", épinglage ").append(call(sm, "isRequestPinShortcutSupported"));
    out.append(", limité ").append(call(sm, "isRateLimitingActive"));
    out.append(", icône ").append(call(sm, "getIconMaxWidth")).append(" px");
    call(sm, "removeAllDynamicShortcuts");
    out.append(", puis ").append(((List<?>) call(sm, "getDynamicShortcuts")).size());
    return out.toString();
  }

  // --- Sync (ContentResolver, ContentService) ------------------------------------------------

  static final String AUTHORITY = "com.anyandroid.samples.platform.data";
  static final String CR = "android.content.ContentResolver";

  static String syncAdapters() throws Exception {
    StringBuilder out = new StringBuilder();
    Object[] types = (Object[]) stat(CR, "getSyncAdapterTypes", NONE);
    out.append(types.length).append(" : ");
    for (Object t : types) {
      out.append(t.getClass().getField("authority").get(t)).append(" pour ").append(t.getClass().getField("accountType").get(t))
          .append(" (toujours ").append(call(t, "isAlwaysSyncable")).append(", envoi ").append(call(t, "supportsUploading"))
          .append(", visible ").append(call(t, "isUserVisible")).append(", paquet ").append(call(t, "getPackageName")).append(")");
    }
    String[] packages = (String[]) stat(CR, "getSyncAdapterPackagesForAuthorityAsUser", new Class<?>[] {String.class, int.class},
        AUTHORITY, 0);
    return out + ", paquets de l'autorité " + Arrays.toString(packages);
  }

  static String syncSettings() throws Exception {
    android.accounts.Account account = new android.accounts.Account("sonde", "com.anyandroid.samples.platform");
    Class<?>[] get = {android.accounts.Account.class, String.class};
    StringBuilder out = new StringBuilder();
    out.append("synchronisable ").append(stat(CR, "getIsSyncable", get, account, AUTHORITY));
    out.append(", autre autorité ").append(stat(CR, "getIsSyncable", get, account, "aa.autre"));
    stat(CR, "setIsSyncable", new Class<?>[] {android.accounts.Account.class, String.class, int.class}, account, AUTHORITY, 0);
    out.append(", après 0 : ").append(stat(CR, "getIsSyncable", get, account, AUTHORITY));
    out.append(" ; automatique ").append(stat(CR, "getSyncAutomatically", get, account, AUTHORITY));
    stat(CR, "setSyncAutomatically", new Class<?>[] {android.accounts.Account.class, String.class, boolean.class}, account,
        AUTHORITY, true);
    out.append(" puis ").append(stat(CR, "getSyncAutomatically", get, account, AUTHORITY));
    out.append(" ; global ").append(stat(CR, "getMasterSyncAutomatically", NONE));
    stat(CR, "setMasterSyncAutomatically", new Class<?>[] {boolean.class}, false);
    out.append(" puis ").append(stat(CR, "getMasterSyncAutomatically", NONE));
    stat(CR, "setMasterSyncAutomatically", new Class<?>[] {boolean.class}, true);
    stat(CR, "requestSync", new Class<?>[] {android.accounts.Account.class, String.class, android.os.Bundle.class}, account,
        AUTHORITY, new android.os.Bundle());
    out.append(" ; demandée : active ").append(stat(CR, "isSyncActive", get, account, AUTHORITY));
    out.append(", en attente ").append(stat(CR, "isSyncPending", get, account, AUTHORITY));
    out.append(", en cours ").append(((List<?>) stat(CR, "getCurrentSyncs", NONE)).size());
    return out.toString();
  }

  static String contentCache() throws Exception {
    Object service = stat(CR, "getContentService", NONE);
    Class<?>[] put = {String.class, android.net.Uri.class, android.os.Bundle.class, int.class};
    Class<?>[] get = {String.class, android.net.Uri.class, int.class};
    android.net.Uri key = android.net.Uri.parse("content://" + AUTHORITY + "/n");
    android.os.Bundle value = new android.os.Bundle();
    value.putString("v", "mémorisé");
    call(service, "putCache", put, pkg, key, value, 0);
    android.os.Bundle read = (android.os.Bundle) call(service, "getCache", get, pkg, key, 0);
    Object other = call(service, "getCache", get, "aa.autre", key, 0);
    call(service, "putCache", put, pkg, key, null, 0);
    Object cleared = call(service, "getCache", get, pkg, key, 0);
    return "lu « " + (read == null ? null : read.getString("v")) + " », autre paquet " + other + ", après retrait " + cleared;
  }

  // --- StatsManager ----------------------------------------------------------------------------

  static String stats() throws Exception {
    Object sm = service("stats");
    Class<?> callback = type("android.app.StatsManager$StatsPullAtomCallback");
    Object cb = Proxy.newProxyInstance(callback.getClassLoader(), new Class<?>[] {callback}, (p, m, a) -> 0);
    java.util.concurrent.Executor direct = Runnable::run;
    call(sm, "setPullAtomCallback", new Class<?>[] {int.class, type("android.app.StatsManager$PullAtomMetadata"),
        java.util.concurrent.Executor.class, callback}, 100000, null, direct, cb);
    call(sm, "clearPullAtomCallback", new Class<?>[] {int.class}, 100000);
    String experiments;
    try {
      experiments = Arrays.toString((long[]) call(sm, "getRegisteredExperimentIds"));
    } catch (java.lang.reflect.InvocationTargetException e) {
      experiments = e.getCause().getClass().getName();
    }
    return "rappel enregistré puis retiré, expériences " + experiments;
  }

  // --- SubscriptionManager ---------------------------------------------------------------------

  static String subscriptions() throws Exception {
    Object sm = service("telephony_subscription_service");
    int[] calls = {0};
    android.telephony.SubscriptionManager.OnSubscriptionsChangedListener listener =
        new android.telephony.SubscriptionManager.OnSubscriptionsChangedListener() {
          @Override
          public void onSubscriptionsChanged() {
            calls[0]++;
          }
        };
    Class<?>[] arg = {android.telephony.SubscriptionManager.OnSubscriptionsChangedListener.class};
    call(sm, "addOnSubscriptionsChangedListener", arg, listener);
    Thread.sleep(200);
    call(sm, "removeOnSubscriptionsChangedListener", arg, listener);
    Object tm = service("phone");
    return "écouteur ajouté puis retiré, appels " + calls[0] + ", type de téléphone " + call(tm, "getPhoneType");
  }

  // --- OverlayManager --------------------------------------------------------------------------

  static String overlays() throws Exception {
    Object om = service("overlay");
    StringBuilder out = new StringBuilder();
    // The public method lists the application's own (fabricated) overlays: none.
    out.append("de l'application ").append(((List<?>) call(om, "getOverlayInfosForTarget", STRING, "android")).size()).append(" ; ");
    Object user = stat("android.os.UserHandle", "of", new Class<?>[] {int.class}, 0);
    for (String target : new String[] {"android", "com.android.systemui", pkg}) {
      List<?> infos = (List<?>) call(om, "getOverlayInfosForTarget", new Class<?>[] {String.class, type("android.os.UserHandle")},
          target, user);
      List<String> names = new ArrayList<>();
      for (Object i : infos) names.add(call(i, "getPackageName") + (((Boolean) call(i, "isEnabled")) ? "+" : "-"));
      java.util.Collections.sort(names);
      out.append(target).append(" ").append(names).append(" ; ");
    }
    return out.toString();
  }

  // --- StorageManager --------------------------------------------------------------------------

  static String volumes() throws Exception {
    Object sm = service("storage");
    StringBuilder out = new StringBuilder();
    for (Object v : (List<?>) call(sm, "getStorageVolumes")) {
      out.append(call(v, "getDescription", new Class<?>[] {type("android.content.Context")}, context))
          .append(" ").append(call(v, "getDirectory"))
          .append(", principal ").append(call(v, "isPrimary")).append(", émulé ").append(call(v, "isEmulated"))
          .append(", amovible ").append(call(v, "isRemovable")).append(", état ").append(call(v, "getState"));
    }
    Object primary = call(sm, "getPrimaryStorageVolume");
    return out + " ; principal " + call(primary, "getDirectory");
  }

  // --- SensorManager ---------------------------------------------------------------------------

  static String sensors() throws Exception {
    Object sm = service("sensor");
    Class<?> listenerType = type("android.hardware.SensorEventListener");
    Object listener = Proxy.newProxyInstance(listenerType.getClassLoader(), new Class<?>[] {listenerType}, (p, m, a) -> null);
    Object accelerometer = call(sm, "getDefaultSensor", new Class<?>[] {int.class}, 1);
    Object registered = call(sm, "registerListener", new Class<?>[] {listenerType, type("android.hardware.Sensor"), int.class},
        listener, accelerometer, 3);
    return "capteurs " + ((List<?>) call(sm, "getSensorList", new Class<?>[] {int.class}, -1)).size() + ", accéléromètre "
        + accelerometer + ", écoute " + registered;
  }

  // --- DrmManagerClient ------------------------------------------------------------------------

  static String drm() throws Exception {
    java.io.File f = new java.io.File((java.io.File) call(context, "getCacheDir"), "contenu.dcf");
    try (java.io.FileOutputStream o = new java.io.FileOutputStream(f)) {
      o.write(new byte[] {1, 2, 3});
    }
    Object c = type("android.drm.DrmManagerClient").getConstructor(type("android.content.Context")).newInstance(context);
    String mime = "application/vnd.oma.drm.content";
    StringBuilder out = new StringBuilder();
    out.append("moteurs ").append(Arrays.toString((String[]) call(c, "getAvailableDrmEngines")));
    out.append(", gère ").append(call(c, "canHandle", new Class<?>[] {String.class, String.class}, f.getPath(), mime));
    out.append(", type d'objet ").append(call(c, "getDrmObjectType", new Class<?>[] {String.class, String.class}, f.getPath(), mime));
    out.append(", type d'origine « ").append(call(c, "getOriginalMimeType", STRING, f.getPath())).append(" »");
    out.append(", droits ").append(call(c, "checkRightsStatus", STRING, f.getPath()));
    call(c, "close");
    return out.toString();
  }

  // --- Debug.getMemInfo ------------------------------------------------------------------------

  // --- BatteryManager, BatteryStatsManager ---------------------------------------------------

  /**
   * getPackageInfo with GET_SIGNATURES and GET_SIGNING_CERTIFICATES: the certificates
   * PackageManagerService records at installation, of the application and of a system package.
   */
  static String signatures() throws Exception {
    Object pm = call(context, "getPackageManager");
    StringBuilder out = new StringBuilder();
    for (String p : new String[] {pkg, "com.android.settings"}) {
      Object own = call(pm, "getPackageInfo", new Class<?>[] {String.class, int.class}, p, 0x40);
      Object[] sigs = (Object[]) Reflect.get(own, "signatures");
      Object signing = Reflect.get(call(pm, "getPackageInfo", new Class<?>[] {String.class, int.class}, p, 0x8000000), "signingInfo");
      Object[] signers = signing == null ? null : (Object[]) call(signing, "getApkContentsSigners");
      if (out.length() > 0) out.append(", ");
      out.append(p.equals(pkg) ? "application" : p).append(' ')
          .append(sigs == null ? "aucune" : sigs.length + " signature(s)")
          .append(signers == null ? "" : " (" + signers.length + " signataire(s))");
    }
    Object none = call(pm, "getPackageInfo", new Class<?>[] {String.class, int.class}, pkg, 0);
    return out + ", sans drapeau " + (Reflect.get(none, "signatures") == null ? "aucune" : "présentes");
  }

  /**
   * getPackageInfo with GET_ACTIVITIES, GET_SERVICES, GET_RECEIVERS and GET_PROVIDERS: the
   * components of the manifest, less one the application disables, unless MATCH_DISABLED_COMPONENTS.
   */
  static String components() throws Exception {
    Object pm = call(context, "getPackageManager");
    Object service = Reflect.newInstance(Class.forName("android.content.ComponentName"), pkg, pkg + ".SyncService");
    String all = componentsOf(pm, 0x1 | 0x4 | 0x2 | 0x8);
    Reflect.call(pm, "setComponentEnabledSetting", service, 2 /* DISABLED */, 1 /* DONT_KILL_APP */);
    String disabled = componentsOf(pm, 0x4), matched = componentsOf(pm, 0x4 | 0x200);
    Reflect.call(pm, "setComponentEnabledSetting", service, 0 /* DEFAULT */, 1);
    return all + " ; service désactivé : " + disabled + ", demandé quand même : " + matched + " ; rétabli : "
        + componentsOf(pm, 0x4) + " ; sans drapeau : " + componentsOf(pm, 0);
  }

  private static String componentsOf(Object pm, int flags) throws Exception {
    Object info = call(pm, "getPackageInfo", new Class<?>[] {String.class, int.class}, pkg, flags);
    StringBuilder out = new StringBuilder();
    for (String kind : new String[] {"activities", "services", "receivers", "providers"}) {
      Object[] found = (Object[]) Reflect.get(info, kind);
      if (found == null) continue;
      for (Object c : found) out.append(out.length() > 0 ? " " : "").append(((String) Reflect.get(c, "name")).substring(pkg.length()));
    }
    return out.length() == 0 ? "aucun" : out.toString();
  }

  /** resolveService: the application's sync adapter by its action, nothing for an unknown one. */
  static String resolveService() throws Exception {
    Object pm = call(context, "getPackageManager");
    Class<?> intentClass = Class.forName("android.content.Intent");
    Object intent = call(intentClass.getConstructor(String.class).newInstance("android.content.SyncAdapter"),
        "setPackage", new Class<?>[] {String.class}, pkg);
    Object ri = call(pm, "resolveService", new Class<?>[] {intentClass, int.class}, intent, 0);
    Object none = call(pm, "resolveService", new Class<?>[] {intentClass, int.class},
        call(intentClass.getConstructor(String.class).newInstance("aa.inconnue"), "setPackage", new Class<?>[] {String.class}, pkg), 0);
    return (ri == null ? "null" : String.valueOf(Reflect.get(Reflect.get(ri, "serviceInfo"), "name"))) + ", action inconnue " + none;
  }

  /**
   * ActivityManager.getDeviceConfigurationInfo: touch screen, keyboard, navigation and input
   * features of the global configuration, OpenGL ES version (none: 0).
   */
  static String deviceConfiguration() throws Exception {
    Object info = call(service("activity"), "getDeviceConfigurationInfo");
    return "toucher " + Reflect.get(info, "reqTouchScreen") + ", clavier " + Reflect.get(info, "reqKeyboardType")
        + ", navigation " + Reflect.get(info, "reqNavigation") + ", entrées " + Reflect.get(info, "reqInputFeatures")
        + ", OpenGL ES " + call(info, "getGlEsVersion");
  }

  /**
   * EGL 1.0 (EGLContext.getEGL): with the host's OpenGL driver a display that initializes
   * (ADR-014), without one (the CI) no display and EGL_BAD_DISPLAY; the line is the same on both.
   */
  static String egl() throws Exception {
    Class<?> eglClass = Class.forName("javax.microedition.khronos.egl.EGL10");
    Object egl = Class.forName("javax.microedition.khronos.egl.EGLContext").getMethod("getEGL").invoke(null);
    Object display = eglClass.getMethod("eglGetDisplay", Object.class).invoke(egl, Reflect.getStatic(eglClass, "EGL_DEFAULT_DISPLAY"));
    boolean none = display == Reflect.getStatic(eglClass, "EGL_NO_DISPLAY");
    Class<?> displayClass = Class.forName("javax.microedition.khronos.egl.EGLDisplay");
    Object init = eglClass.getMethod("eglInitialize", displayClass, int[].class).invoke(egl, display, new int[2]);
    int error = (Integer) eglClass.getMethod("eglGetError").invoke(egl);
    boolean coherent = none ? Boolean.FALSE.equals(init) && error == 0x3008 : Boolean.TRUE.equals(init) && error == 0x3000;
    return "affichage et initialisation cohérents " + coherent
        + " (un affichage avec un pilote OpenGL, EGL_NO_DISPLAY et EGL_BAD_DISPLAY sans)";
  }

  /** The device's network as ConnectivityManager reports it: one Ethernet network, connected. */
  static String network() throws Exception {
    Object cm = service("connectivity");
    Object active = call(cm, "getActiveNetwork");
    Object info = call(cm, "getActiveNetworkInfo");
    Object caps = call(cm, "getNetworkCapabilities", new Class<?>[] {Class.forName("android.net.Network")}, active);
    Object lp = call(cm, "getLinkProperties", new Class<?>[] {Class.forName("android.net.Network")}, active);
    return "actif " + active + ", " + call(info, "getTypeName") + " connecté " + call(info, "isConnected")
        + ", Ethernet " + call(caps, "hasTransport", new Class<?>[] {int.class}, 3)
        + ", internet " + call(caps, "hasCapability", new Class<?>[] {int.class}, 12)
        + ", validé " + call(caps, "hasCapability", new Class<?>[] {int.class}, 16)
        + ", facturé " + call(cm, "isActiveNetworkMetered")
        + ", interface " + call(lp, "getInterfaceName");
  }

  /**
   * WifiManager of a phone whose Wi-Fi is off: its state, an empty connection and scan, a lock
   * held then released, and CHANGE_WIFI_STATE, which platform-demo does not hold.
   */
  static String wifi() throws Exception {
    Object wm = service("wifi");
    Object lock = call(wm, "createWifiLock", new Class<?>[] {int.class, String.class}, 3, "aa");
    call(lock, "acquire");
    boolean held = (Boolean) call(lock, "isHeld");
    call(lock, "release");
    return "état " + call(wm, "getWifiState") + ", activé " + call(wm, "isWifiEnabled")
        + ", connexion " + call(call(wm, "getConnectionInfo"), "getSSID")
        + ", résultats " + call(wm, "getScanResults") + ", réseaux " + call(wm, "getConfiguredNetworks")
        + ", 2,4 GHz " + call(wm, "is24GHzBandSupported") + ", 5 GHz " + call(wm, "is5GHzBandSupported")
        + ", verrou " + held + " puis " + call(lock, "isHeld")
        + " ; " + outcome(() -> call(wm, "setWifiEnabled", new Class<?>[] {boolean.class}, true));
  }

  /**
   * The "netpolicy" service as an application reaches it: its own status through ConnectivityManager
   * (data saver off), then NetworkPolicyManager's calls, refused without the system's permissions
   * (platform-demo holds ACCESS_NETWORK_STATE only), with NetworkPolicyManagerService's messages.
   */
  static String dataSaver() throws Exception {
    Object cm = service("connectivity");
    Object npm = service("netpolicy");
    int uid = (Integer) stat("android.os.Process", "myUid", NONE);
    Class<?>[] intType = {int.class};
    return "statut " + call(cm, "getRestrictBackgroundStatus")
        + " ; " + outcome(() -> call(npm, "getRestrictBackground"))
        + " ; " + outcome(() -> call(npm, "setRestrictBackground", new Class<?>[] {boolean.class}, true))
        + " ; " + outcome(() -> call(npm, "getUidPolicy", intType, uid))
        + " ; " + outcome(() -> call(npm, "isUidNetworkingBlocked", new Class<?>[] {int.class, boolean.class}, uid, true));
  }

  /** WindowManager.getPossibleMaximumWindowMetrics (IWindowManager.getPossibleDisplayInfo): one screen. */
  static String possibleWindowMetrics() throws Exception {
    Object wm = service("window");
    java.util.Set<?> all = (java.util.Set<?>) call(wm, "getPossibleMaximumWindowMetrics", new Class<?>[] {int.class}, 0);
    StringBuilder out = new StringBuilder(all.size() + " :");
    for (Object m : all) out.append(" ").append(call(m, "getBounds"));
    java.util.Set<?> other = (java.util.Set<?>) call(wm, "getPossibleMaximumWindowMetrics", new Class<?>[] {int.class}, 7);
    return out + ", écran 7 : " + other.size();
  }

  /** The value, or the exception the call ended with (class and message). */
  static String outcome(java.util.concurrent.Callable<Object> c) {
    try {
      return String.valueOf(c.call());
    } catch (Throwable t) {
      while (t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null) t = t.getCause();
      return t.getClass().getSimpleName() + " (" + t.getMessage() + ")";
    }
  }

  /** registerDefaultNetworkCallback: the callback hears the network, its capabilities and links. */
  static String defaultNetworkCallback() throws Exception {
    Object cm = service("connectivity");
    StringBuffer heard = new StringBuffer();
    java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
    android.net.ConnectivityManager.NetworkCallback cb = new android.net.ConnectivityManager.NetworkCallback() {
      @Override
      public void onAvailable(android.net.Network network) {
        heard.append("disponible ").append(network);
      }

      @Override
      public void onCapabilitiesChanged(android.net.Network network, android.net.NetworkCapabilities nc) {
        heard.append(", capacités");
      }

      @Override
      public void onLinkPropertiesChanged(android.net.Network network, android.net.LinkProperties lp) {
        heard.append(", liens");
      }

      @Override
      public void onBlockedStatusChanged(android.net.Network network, boolean blocked) {
        heard.append(", bloqué ").append(blocked);
        done.countDown();
      }
    };
    call(cm, "registerDefaultNetworkCallback", new Class<?>[] {android.net.ConnectivityManager.NetworkCallback.class}, cb);
    boolean ok = done.await(10, java.util.concurrent.TimeUnit.SECONDS);
    call(cm, "unregisterNetworkCallback", new Class<?>[] {android.net.ConnectivityManager.NetworkCallback.class}, cb);
    return ok ? heard.toString() : "aucun rappel (" + heard + ")";
  }

  static String battery() throws Exception {
    Object bm = service("batterymanager");
    long charge = (Long) call(bm, "computeChargeTimeRemaining");
    Object stats = service("batterystats");
    String usage;
    try {
      usage = String.valueOf(call(stats, "getBatteryUsageStats"));
    } catch (java.lang.reflect.InvocationTargetException e) {
      usage = e.getCause().getClass().getSimpleName() + " (" + e.getCause().getMessage() + ")";
    }
    int status = (Integer) call(bm, "getIntProperty", new Class<?>[] {int.class}, 6);  // BATTERY_PROPERTY_STATUS
    long current = (Long) call(bm, "getLongProperty", new Class<?>[] {int.class}, 2);  // CURRENT_NOW
    return "état connu " + (status >= 1 && status <= 5) + ", courant " + (current == Long.MIN_VALUE ? "inconnu" : "mesuré")
        + ", temps de charge restant " + charge + ", statistiques d'usage : " + usage;
  }

  // --- StorageStatsManager, UsbManager ---------------------------------------------------------

  static String storageAndUsb() throws Exception {
    Object ssm = service("storagestats");
    long total = (Long) call(ssm, "getTotalBytes", new Class<?>[] {java.util.UUID.class},
        type("android.os.storage.StorageManager").getField("UUID_DEFAULT").get(null));
    long free = (Long) call(ssm, "getFreeBytes", new Class<?>[] {java.util.UUID.class},
        type("android.os.storage.StorageManager").getField("UUID_DEFAULT").get(null));
    Object own = call(ssm, "queryStatsForPackage", new Class<?>[] {java.util.UUID.class, String.class, type("android.os.UserHandle")},
        type("android.os.storage.StorageManager").getField("UUID_DEFAULT").get(null), pkg,
        type("android.os.Process").getMethod("myUserHandle").invoke(null));
    String other;
    try {
      call(ssm, "queryStatsForUid", new Class<?>[] {java.util.UUID.class, int.class},
          type("android.os.storage.StorageManager").getField("UUID_DEFAULT").get(null), 1000);
      other = "acceptée";
    } catch (java.lang.reflect.InvocationTargetException e) {
      other = e.getCause().getClass().getSimpleName();
    }
    Object usb = service("usb");
    java.util.Map<?, ?> devices = (java.util.Map<?, ?>) call(usb, "getDeviceList");
    return "total " + total + ", libre " + free + ", données de l'application " + call(own, "getDataBytes")
        + ", autre uid " + other + ", périphériques USB " + devices.size() + ", accessoires " + call(usb, "getAccessoryList");
  }

  /** /proc/self/status by java.io and by Process, what ActivityThread logs after a collection, and proc lines. */
  static String processStatus() throws Exception {
    List<String> keys = new ArrayList<>();
    String name = null, pid = null;
    try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader("/proc/self/status"))) {
      for (String line; (line = r.readLine()) != null; ) {
        String[] part = line.split(":\\s*", 2);
        keys.add(part[0]);
        if (part[0].equals("Name")) name = part[1];
        if (part[0].equals("Pid")) pid = part[1];
      }
    }
    Object mine = stat("android.os.Process", "myPid", new Class<?>[0]);
    String util = "com.android.internal.os.ProcfsMemoryUtil";
    Object shot = stat(util, "readMemorySnapshotFromProcfs", new Class<?>[0]);
    java.lang.reflect.Field rss = shot.getClass().getDeclaredField("rssInKilobytes"), uid = shot.getClass().getDeclaredField("uid");
    rss.setAccessible(true);
    uid.setAccessible(true);
    stat("com.android.internal.os.logging.MetricsLoggerWrapper", "logPostGcMemorySnapshot", new Class<?>[0]);
    // A line of /proc/<pid>/stat: the number, the name in parentheses, the state's letter, a run of spaces.
    byte[] line = "42 (un nom) S   7 1.5".getBytes("US-ASCII");
    String[] strings = new String[5];
    long[] longs = new long[5];
    float[] floats = new float[5];
    Class<?>[] types = {byte[].class, int.class, int.class, int[].class, String[].class, long[].class, float[].class};
    int[] format = {0x20 | 0x2000, 0x20 | 0x200 | 0x1000, 0x20 | 0x100 | 0x800 | 0x2000, 0x20 | 0x2000, 0x20 | 0x4000};
    Object all = stat("android.os.Process", "parseProcLine", types, line, 0, line.length, format, strings, longs, floats);
    Object more = stat("android.os.Process", "parseProcLine", types, line, 0, line.length, new int[] {0x20, 0x20, 0x20, 0x20 | 0x100, 0x20, 0x20, 0x20},
        null, null, null);
    Object absent = stat("android.os.Process", "readProcFile", new Class<?>[] {String.class, int[].class, String[].class,
        long[].class, float[].class}, "/proc/1/stat", format, strings, longs, floats);
    return keys + ", nom " + name + ", pid juste " + String.valueOf(mine).equals(pid) + ", résident positif " + (rss.getInt(shot) > 0)
        + ", uid " + uid.getInt(shot) + " ; ligne " + all + " " + longs[0] + " « " + strings[1] + " » " + (char) longs[2] + " " + longs[3]
        + " " + floats[4] + ", trop de champs " + more + ", autre processus " + absent;
  }

  static String memory() throws Exception {
    long[] info = new long[40];
    stat("android.os.Debug", "getMemInfo", new Class<?>[] {long[].class}, (Object) info);
    long total = info[0], free = info[1], available = info[19];
    return "total positif " + (total > 0) + ", libre ≤ total " + (free <= total) + ", disponible = libre " + (available == free)
        + ", tampons " + info[2];
  }

  // --- ContentResolver.getType -----------------------------------------------------------------

  static String contentTypes() throws Exception {
    Object cr = call(context, "getContentResolver");
    long start = System.nanoTime();
    Object absent = call(cr, "getType", new Class<?>[] {android.net.Uri.class}, android.net.Uri.parse("content://aa.absent/x"));
    long ms = (System.nanoTime() - start) / 1000000;
    Object settings = call(cr, "getType", new Class<?>[] {android.net.Uri.class},
        android.net.Uri.parse("content://settings/system/volume_ring"));
    return "autorité absente " + absent + (ms < 5000 ? " sans attendre" : " après " + ms + " ms") + ", réglage « " + settings + " »";
  }

  // --- FileObserver ----------------------------------------------------------------------------

  static String fileObserver() throws Exception {
    java.io.File dir = new java.io.File((java.io.File) call(context, "getCacheDir"), "observé");
    dir.mkdirs();
    List<String> events = new ArrayList<>();
    // FileObserver.CREATE | MODIFY | DELETE.
    android.os.FileObserver observer = new android.os.FileObserver(dir, 0x100 | 0x2 | 0x200) {
      @Override
      public void onEvent(int event, String path) {
        synchronized (events) {
          String name = (event & 0x100) != 0 ? "création" : (event & 0x2) != 0 ? "écriture" : (event & 0x200) != 0 ? "suppression" : "0x" + Integer.toHexString(event);
          events.add(name + " " + path);
          events.notifyAll();
        }
      }
    };
    observer.startWatching();
    java.io.File f = new java.io.File(dir, "note.txt");
    try (java.io.FileOutputStream o = new java.io.FileOutputStream(f)) {
      o.write("x".getBytes());
    }
    f.delete();
    synchronized (events) {
      long end = System.currentTimeMillis() + 3000;
      while (events.size() < 3 && System.currentTimeMillis() < end) events.wait(100);
    }
    observer.stopWatching();
    synchronized (events) {
      return events.toString();
    }
  }

  // --- Binder calling identity -----------------------------------------------------------------

  static String identity() throws Exception {
    Class<?> binder = type("android.os.Binder");
    int uid = (Integer) stat("android.os.Binder", "getCallingUid", NONE);
    long first = (Long) stat("android.os.Binder", "clearCallingIdentity", NONE);
    long second = (Long) stat("android.os.Binder", "clearCallingIdentity", NONE);
    int cleared = (Integer) stat("android.os.Binder", "getCallingUid", NONE);
    method(binder, "restoreCallingIdentity", long.class).invoke(null, first);
    return "appelant " + uid + ", après effacement " + cleared + ", jetons identiques " + (first == second)
        + ", jeton de l'uid " + (first >>> 32) + ", rétabli " + stat("android.os.Binder", "getCallingUid", NONE);
  }

  // --- SQLite collations -----------------------------------------------------------------------

  static String collations() throws Exception {
    java.io.File file = new java.io.File((java.io.File) call(context, "getCacheDir"), "collations.db");
    file.delete();
    Object db = stat("android.database.sqlite.SQLiteDatabase", "openOrCreateDatabase",
        new Class<?>[] {java.io.File.class, type("android.database.sqlite.SQLiteDatabase$CursorFactory")}, file, null);
    call(db, "setLocale", new Class<?>[] {java.util.Locale.class}, java.util.Locale.FRANCE);
    Object c = call(db, "rawQuery", new Class<?>[] {String.class, String[].class},
        "SELECT 'été' = 'ete' COLLATE LOCALIZED, 'Abc' = 'abc' COLLATE LOCALIZED, 'b' < 'C' COLLATE LOCALIZED, "
            + "'é' = 'e' COLLATE PHONEBOOK, 'été' = 'ete', 'b' < 'C'", null);
    call(c, "moveToFirst");
    StringBuilder out = new StringBuilder();
    String[] names = {"été = ete", "Abc = abc", "b < C", "é = e (PHONEBOOK)", "été = ete (binaire)", "b < C (binaire)"};
    for (int i = 0; i < names.length; i++) {
      out.append(names[i]).append(" ").append(call(c, "getInt", new Class<?>[] {int.class}, i)).append(i + 1 < names.length ? ", " : "");
    }
    call(c, "close");
    call(db, "close");
    return out.toString();
  }

  // --- MediaCodec ------------------------------------------------------------------------------

  static String mediaCodec() throws Exception {
    String create;
    try {
      Object codec = stat("android.media.MediaCodec", "createDecoderByType", STRING, "audio/3gpp");
      create = "créé " + codec;
    } catch (java.lang.reflect.InvocationTargetException e) {
      create = e.getCause().getClass().getName();
    }
    return "décodeur audio/3gpp : " + create;
  }

  // --- AudioManager.getDevices, registerAudioDeviceCallback ------------------------------------

  private static String devices(Object[] devices) throws Exception {
    StringBuilder out = new StringBuilder();
    for (Object d : devices) {
      out.append(out.length() == 0 ? "" : ", ").append("type ").append(call(d, "getType")).append(" sortie ").append(call(d, "isSink"))
          .append(" fréquences ").append(java.util.Arrays.toString((int[]) call(d, "getSampleRates")))
          .append(" canaux ").append(java.util.Arrays.toString((int[]) call(d, "getChannelCounts")))
          .append(" formats ").append(java.util.Arrays.toString((int[]) call(d, "getEncodings")));
    }
    return devices.length + (devices.length == 0 ? "" : " (" + out + ")");
  }

  static String audioDevices() throws Exception {
    Object audio = service("audio");
    Object[] outputs = (Object[]) call(audio, "getDevices", new Class<?>[] {int.class}, 2);
    Object[] inputs = (Object[]) call(audio, "getDevices", new Class<?>[] {int.class}, 1);
    java.util.concurrent.SynchronousQueue<Integer> added = new java.util.concurrent.SynchronousQueue<>();
    android.os.HandlerThread thread = new android.os.HandlerThread("audio");
    thread.start();
    android.media.AudioDeviceCallback callback = new android.media.AudioDeviceCallback() {
      @Override
      public void onAudioDevicesAdded(android.media.AudioDeviceInfo[] devices) {
        try {
          added.offer(devices.length, 30, java.util.concurrent.TimeUnit.SECONDS);
        } catch (InterruptedException e) {
          throw new IllegalStateException(e);
        }
      }
    };
    Class<?>[] types = {type("android.media.AudioDeviceCallback"), type("android.os.Handler")};
    call(audio, "registerAudioDeviceCallback", types, callback, new android.os.Handler(thread.getLooper()));
    Integer first = added.poll(30, java.util.concurrent.TimeUnit.SECONDS);
    call(audio, "unregisterAudioDeviceCallback", new Class<?>[] {types[0]}, callback);
    return "sorties " + devices(outputs) + ", entrées " + devices(inputs) + ", annoncées à l'écouteur " + first;
  }

  // --- ActivityManager.getAppTasks -------------------------------------------------------------

  static String appTasks() throws Exception {
    Object am = service("activity");
    List<?> tasks = (List<?>) call(am, "getAppTasks");
    Object task = tasks.get(0);
    Object info = call(task, "getTaskInfo");
    StringBuilder out = new StringBuilder("tâches " + tasks.size());
    out.append(", base ").append(call(type("android.app.TaskInfo").getField("baseActivity").get(info), "getShortClassName"));
    out.append(", activités ").append(type("android.app.TaskInfo").getField("numActivities").get(info));
    call(task, "moveToFront");
    call(task, "setExcludeFromRecents", new Class<?>[] {boolean.class}, true);
    // Last: the task ends, its activity finishes and the process with it (ProcessLauncher).
    call(task, "finishAndRemoveTask");
    return out.append(", au premier plan, exclue des récentes, puis terminée").toString();
  }
}
