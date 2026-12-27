package aa.host;

import java.io.File;
import java.lang.reflect.Method;

/**
 * What an installation refuses (e2e process-install-signatures): each APK of /sdcard/install-each,
 * in the order of the names, in a session of its own, committed once the previous one has its
 * status. Prints the status and its message, then the installed version, and what the installation
 * dates of the package became: an update keeps the first and moves the last, a refusal neither.
 */
public final class InstallChecksProbe {
  private InstallChecksProbe() {}

  private static java.util.List<File> left;
  private static long first, last;

  public static Object run(Object app) throws Exception {
    left = InstallProbe.apks("/sdcard/install-each");
    Object thread = Reflect.newInstance(Class.forName("android.os.HandlerThread"), "InstallStatus");
    Reflect.call(thread, "start");
    Object handler = Reflect.newInstance(Class.forName("android.os.Handler"), Reflect.call(thread, "getLooper"));
    android.content.BroadcastReceiver receiver = new android.content.BroadcastReceiver() {
      @Override
      public void onReceive(android.content.Context c, android.content.Intent intent) {
        String name = left.remove(0).getName();
        System.out.println("contrôle : " + name + ", statut " + Reflect.call(intent, "getIntExtra", "android.content.pm.extra.STATUS", -100)
            + ", " + String.valueOf(Reflect.call(intent, "getStringExtra", "android.content.pm.extra.STATUS_MESSAGE"))
                .replaceAll("/data/app/vmdl[0-9]+\\.tmp", "<session>").replaceAll("@[0-9a-f]+", "@<objet>") + ", version installée " + version(app));
        next(app);
      }
    };
    Method register = Class.forName("android.content.Context").getMethod("registerReceiver", android.content.BroadcastReceiver.class,
        Class.forName("android.content.IntentFilter"), String.class, Class.forName("android.os.Handler"), int.class);
    register.invoke(app, receiver, Reflect.newInstance(Class.forName("android.content.IntentFilter"), InstallProbe.ACTION), null,
        handler, 4 /* RECEIVER_NOT_EXPORTED */);
    new Thread(() -> next(app), "InstallChecks").start();
    return Boolean.FALSE;  // the run goes on until the last status
  }

  private static String version(Object app) {
    try {
      Object pm = Reflect.call(app, "getPackageManager");
      Object info = pm.getClass().getMethod("getPackageInfo", String.class, int.class).invoke(pm, "com.anyandroid.samples.signed", 0);
      long f = info.getClass().getField("firstInstallTime").getLong(info), l = info.getClass().getField("lastUpdateTime").getLong(info);
      String dates = first == 0 ? (f == l && Math.abs(System.currentTimeMillis() - f) < 600000 ? "du moment" : "fausse " + f + " " + l)
          : f != first ? "changée" : "gardée";
      dates = ", première installation " + dates + ", mise à jour " + (l > last ? "nouvelle" : l == last ? "inchangée" : "reculée");
      first = f;
      last = l;
      return info.getClass().getField("versionName").get(info) + dates;
    } catch (ReflectiveOperationException e) {
      return "aucune";
    }
  }

  private static void next(Object app) {
    try {
      if (left.isEmpty()) ProcessLauncher.endFromProbe();
      else InstallProbe.install(app, java.util.Collections.singletonList(left.get(0)), null);
    } catch (Throwable t) {
      while (t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null) t = t.getCause();
      System.out.println("contrôle : échec " + t);
      ProcessLauncher.endFromProbe();
    }
  }
}
