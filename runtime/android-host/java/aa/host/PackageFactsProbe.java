package aa.host;

import java.util.List;

/**
 * What an application asks about packages and users: PackageManager.checkSignatures and
 * getSharedLibraries, UserManager.hasUserRestriction, isDemoUser and isRestrictedProfile, the
 * data loader of an install session. In platform-demo (e2e process-package-facts) the questions kept
 * for the system are refused; in Settings, of uid 1000, they are answered
 * (process-package-facts-system).
 */
public final class PackageFactsProbe {
  private PackageFactsProbe() {}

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
          + String.valueOf(t.getMessage()).replaceAll("(?i)(uid |user |:|Caller )1\\d{4}\\b", "$1N");
    }
  }

  private static void probe(Object app) {
    Object pm = Reflect.call(app, "getPackageManager");
    String self = (String) Reflect.call(app, "getPackageName");
    String[][] pairs = {{self, self}, {"com.android.settings", "android"}, {"com.android.deskclock", "com.android.calendar"},
        {"com.android.deskclock", "com.android.settings"}, {self, "com.android.deskclock"}, {self, "paquet.absent"}};
    for (String[] p : pairs) {
      System.out.println("signatures : " + p[0] + ", " + p[1] + " : " + attempt(() -> Reflect.call(pm, "checkSignatures", p[0], p[1])));
    }

    List<?> libraries = (List<?>) Reflect.call(pm, "getSharedLibraries", 0);
    int used = 0;
    for (Object l : libraries) if (!((List<?>) Reflect.call(l, "getDependentPackages")).isEmpty()) used++;
    System.out.println("bibliothèques : plusieurs " + (libraries.size() > 10) + ", utilisées par ce paquet " + used);
    for (Object l : libraries) {
      if (!"org.apache.http.legacy".equals(Reflect.call(l, "getName"))) continue;
      Object declaring = Reflect.call(l, "getDeclaringPackage");
      System.out.println("org.apache.http.legacy : type " + Reflect.call(l, "getType") + ", version "
          + Reflect.call(l, "getLongVersion") + ", native " + Reflect.call(l, "isNative") + ", déclarée par "
          + Reflect.call(declaring, "getPackageName") + " " + Reflect.call(declaring, "getLongVersionCode") + ", "
          + Reflect.call(l, "getAllCodePaths"));
    }

    Object um = Reflect.call(app, "getSystemService", "user");
    Object service = Reflect.get(um, "mService");
    Object resources = Reflect.callStatic(Reflect.type("android.content.res.Resources"), "getSystem");
    int id = (Integer) Reflect.call(resources, "getIdentifier", "config_defaultFirstUserRestrictions", "array", "android");
    System.out.println("restrictions de l'image : " + ((String[]) Reflect.call(resources, "getStringArray", id)).length);
    System.out.println("restriction : " + attempt(() -> Reflect.call(um, "hasUserRestriction", "no_install_apps"))
        + ", démonstration : " + attempt(() -> Reflect.call(um, "isDemoUser")) + ", profil restreint : "
        + attempt(() -> Reflect.call(service, "isRestricted", 0)));
    System.out.println("restriction de l'utilisateur 10 : "
        + attempt(() -> Reflect.call(service, "hasUserRestriction", "no_install_apps", 10)));
    System.out.println("démonstration de l'utilisateur 10 : " + attempt(() -> Reflect.call(service, "isDemoUser", 10)));
    System.out.println("profil restreint de l'utilisateur 10 : " + attempt(() -> Reflect.call(service, "isRestricted", 10)));

    Object installer = Reflect.call(pm, "getPackageInstaller");
    System.out.println("chargeur d'une session : " + attempt(() -> loader(installer, null)));
    System.out.println("chargeur demandé : " + attempt(() -> loader(installer,
        Reflect.callStatic(Reflect.type("android.content.pm.DataLoaderParams"), "forStreaming",
            Reflect.newInstance(Reflect.type("android.content.ComponentName"), self, self + ".Chargeur"), "lieu"))));
  }

  private static Object loader(Object installer, Object asked) {
    Object params = Reflect.newInstance(Reflect.type("android.content.pm.PackageInstaller$SessionParams"), 1);
    if (asked != null) Reflect.call(params, "setDataLoaderParams", asked);
    int id = (Integer) Reflect.call(installer, "createSession", params);
    try {
      Object loader = Reflect.call(Reflect.call(installer, "openSession", id), "getDataLoaderParams");
      return loader == null ? null
          : "type " + Reflect.call(loader, "getType") + ", " + Reflect.call(loader, "getArguments");
    } finally {
      Reflect.call(installer, "abandonSession", id);
    }
  }
}
