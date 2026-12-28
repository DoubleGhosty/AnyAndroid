package aa.host;

import java.util.Collections;

/**
 * What an application asks of a device without GNSS, widget host, battery history, device owner
 * nor biometric sensor, and the room it asks for its files: the services of position, widgets,
 * battery, network statistics, connectivity, policy, authentication and storage. In platform-demo
 * (e2e process-device-answers) what concerns others is refused; in Settings, of uid 1000, it is
 * answered (process-device-answers-system).
 */
public final class DeviceAnswersProbe {
  private DeviceAnswersProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        probe(app);
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  private interface Work {
    Object run() throws Exception;
  }

  /** The result of the work, or its exception with the uids of this run left out. */
  static String attempt(Work work) {
    try {
      return String.valueOf(work.run());
    } catch (Throwable t) {
      while ((t instanceof java.lang.reflect.InvocationTargetException || t.getClass() == IllegalStateException.class)
          && t.getCause() != null) {
        t = t.getCause();
      }
      return t.getClass().getSimpleName() + " : "
          + String.valueOf(t.getMessage()).replaceAll("(?i)(uid |user |to |:|Caller )1\\d{4}\\b", "$1N");
    }
  }

  private static Object service(Object app, String name) {
    return Reflect.call(app, "getSystemService", name);
  }

  private static void probe(Object app) throws Exception {
    String self = (String) Reflect.call(app, "getPackageName");
    int uid = android.os.Process.myUid();

    Object location = service(app, "location");
    Object status = Reflect.newInstance(Reflect.type("aa.host.DeviceAnswersProbe$Satellites"));
    System.out.println("satellites : " + attempt(() -> Reflect.call(location, "registerGnssStatusCallback", direct(), status)));
    Reflect.call(location, "unregisterGnssStatusCallback", status);
    System.out.println("contrôleur de position : " + attempt(() -> {
      Reflect.call(location, "setExtraLocationControllerPackage", self);
      Reflect.call(location, "setExtraLocationControllerPackageEnabled", true);
      return null;
    }) + ", nommé " + Reflect.call(location, "getExtraLocationControllerPackage") + ", actif "
        + Reflect.call(location, "isExtraLocationControllerPackageEnabled"));

    Object widgets = Reflect.get(service(app, "appwidget"), "mService");
    System.out.println("widgets hérités : " + attempt(() -> inherit(widgets, self)) + ", d'autrui : "
        + attempt(() -> inherit(widgets, "com.android.deskclock")));

    Object health = service(app, "systemhealth");
    System.out.println("santé de l'application : " + attempt(() -> health(Reflect.call(health, "takeMyUidSnapshot"))));
    System.out.println("de deux autres : " + attempt(() -> {
      Object[] all = (Object[]) Reflect.call(health, "takeUidSnapshots", new int[] {uid + 1, uid + 2});
      return all.length + " fois " + health(all[0]);
    }));

    Object stats = service(app, "netstats");
    Object wifi = template(null);
    System.out.println("trafic de l'application : " + attempt(() ->
        rows(Reflect.call(stats, "queryDetailsForUid", wifi, 0L, 1000L, uid))));
    System.out.println("trafic d'une autre : " + attempt(() -> rows(Reflect.call(stats, "queryDetailsForUid", wifi, 0L, 1000L, uid + 1))));
    System.out.println("trafic de l'appareil : " + attempt(() -> {
      Object bucket = Reflect.call(stats, "querySummaryForDevice", wifi, 0L, 1000L);
      return Reflect.call(bucket, "getRxBytes") + " octets";
    }));
    System.out.println("trafic par application : " + attempt(() -> rows(Reflect.call(stats, "querySummary", wifi, 0L, 1000L))));
    System.out.println("sur un réseau nommé : "
        + attempt(() -> rows(Reflect.call(stats, "querySummary", template("\"maison\""), 0L, 1000L))));
    Object statsService = Reflect.call(stats, "getBinder");
    System.out.println("au nom d'autrui : "
        + attempt(() -> Reflect.call(statsService, "openSessionForUsageStats", 0, "com.android.deskclock") != null));

    Object connectivity = service(app, "connectivity");
    Object network = Reflect.call(connectivity, "getActiveNetwork");
    System.out.println("réseau signalé en panne : "
        + attempt(() -> Reflect.call(connectivity, "reportNetworkConnectivity", network, false)));
    System.out.println("politique de mise à jour : "
        + attempt(() -> Reflect.call(service(app, "device_policy"), "getSystemUpdatePolicy")));
    Object biometric = service(app, "biometric");
    System.out.println("capteurs biométriques : " + attempt(() -> ((long[]) Reflect.call(biometric, "getAuthenticatorIds")).length)
        + ", de l'utilisateur 10 : " + attempt(() -> ((long[]) Reflect.call(biometric, "getAuthenticatorIds", 10)).length));

    Object storage = service(app, "storage");
    Object uuid = Reflect.getStatic(Reflect.type("android.os.storage.StorageManager"), "UUID_DEFAULT");
    long room = (Long) Reflect.call(storage, "getAllocatableBytes", uuid);
    System.out.println("place disponible : " + room + ", quota de cache " + Reflect.call(storage, "getCacheQuotaBytes", uuid));
    System.out.println("réserver ce qui tient : " + attempt(() -> Reflect.call(storage, "allocateBytes", uuid, room)));
    System.out.println("réserver un octet de trop : " + attempt(() -> Reflect.call(storage, "allocateBytes", uuid, room + 1)));
    System.out.println("sur un volume absent : "
        + attempt(() -> Reflect.call(storage, "getAllocatableBytes", java.util.UUID.fromString("00000000-0000-0000-0000-000000000001"))));
    System.out.println("réserver à tout prix : " + attempt(() -> (Long) Reflect.call(storage, "getAllocatableBytes", uuid, 1) > room));
    Object mount = Reflect.get(storage, "mStorageManager");
    System.out.println("quota de cache d'une autre : " + attempt(() -> Reflect.call(mount, "getCacheQuotaBytes", null, uid + 1)));
  }

  private static java.util.concurrent.Executor direct() {
    return Runnable::run;
  }

  /** GnssStatus.Callback, never called: the device has no satellite receiver. */
  public static final class Satellites extends android.location.GnssStatus.Callback {}

  private static Object inherit(Object widgets, String pkg) {
    Class<?> name = Reflect.type("android.content.ComponentName");
    Object names = java.lang.reflect.Array.newInstance(name, 1);
    java.lang.reflect.Array.set(names, 0, Reflect.newInstance(name, pkg, pkg + ".Widget"));
    return Reflect.call(widgets, "notifyProviderInheritance", names);
  }

  private static String health(Object stats) {
    return Reflect.call(stats, "getDataType") + ", " + Reflect.call(stats, "getMeasurementKeyCount") + " mesure";
  }

  /** The Wi-Fi networks, all or the one of this key. */
  private static Object template(String key) {
    Object builder = Reflect.newInstance(Reflect.type("android.net.NetworkTemplate$Builder"), 4);  // MATCH_WIFI
    if (key != null) Reflect.call(builder, "setWifiNetworkKeys", Collections.singleton(key));
    return Reflect.call(builder, "build");
  }

  private static String rows(Object stats) {
    int n = 0;
    Object bucket = Reflect.newInstance(Reflect.type("android.app.usage.NetworkStats$Bucket"));
    while ((Boolean) Reflect.call(stats, "hasNextBucket")) {
      Reflect.call(stats, "getNextBucket", bucket);
      n++;
    }
    Reflect.call(stats, "close");
    return n + " ligne";
  }
}
