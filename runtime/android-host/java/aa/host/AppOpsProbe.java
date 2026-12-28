package aa.host;

import android.content.Context;
import java.lang.reflect.Proxy;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * The operation of a runtime permission (e2e process-app-ops), run in the process of platform-demo once its activity is in
 * the foreground (ProcessLauncher --probe): AppOpsManager of the real framework over "appops". The camera's follows the
 * permission as it is granted and revoked, and is allowed in front only; the application is told of each change. One line
 * per check: the mode as it is set, the mode now, whether the operation starts.
 */
public final class AppOpsProbe {
  private static final String CAMERA = "android:camera";

  private AppOpsProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        System.out.println("opérations : échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static Object ops;
  private static int uid;
  private static String pkg;

  private static final String[] MODES = {"autorisée", "ignorée", "refusée", "par défaut", "au premier plan"};

  private static String mode(String method) {
    return MODES[(Integer) Reflect.call(ops, method, CAMERA, uid, pkg)];
  }

  private static void state(String when) {
    System.out.println("opérations : " + when + " : réglée " + mode("unsafeCheckOpRawNoThrow") + ", "
        + mode("unsafeCheckOpNoThrow") + ", notée " + mode("noteOpNoThrow"));
  }

  private static final LinkedBlockingQueue<String> told = new LinkedBlockingQueue<>();

  /** What the watcher is told, within 20 s; what it is told twice for the same change is one. */
  private static String told() throws InterruptedException {
    String e = told.poll(20, TimeUnit.SECONDS);
    Thread.sleep(200);
    told.clear();
    return e == null ? "rien" : e;
  }

  private static void check(Context context) throws Throwable {
    ops = Reflect.call(context, "getSystemService", "appops");
    uid = android.os.Process.myUid();
    pkg = (String) Reflect.call(context, "getPackageName");
    Class<?> type = Reflect.type("android.app.AppOpsManager$OnOpChangedListener");
    Object listener = Proxy.newProxyInstance(type.getClassLoader(), new Class<?>[] {type}, (p, m, args) -> {
      if (m.getDeclaringClass() == Object.class) return m.getName().equals("hashCode") ? (Object) 1 : args[0] == p;
      told.add(args[0] + " de " + (pkg.equals(args[1]) ? "ce paquet" : args[1]));
      return null;
    });
    Reflect.call(ops, "startWatchingMode", CAMERA, pkg, 1, listener);  // WATCH_FOREGROUND_CHANGES

    state("sans la permission");
    ProcessLauncher.permissionFromProbe(pkg, "android.permission.CAMERA", true);
    System.out.println("opérations : accordée, prévenue : " + told());
    state("avec la permission");

    int started = (Integer) Reflect.call(ops, "startOpNoThrow", CAMERA, uid, pkg, null, null);
    boolean during = (Boolean) Reflect.call(ops, "isOpActive", CAMERA, uid, pkg);
    Reflect.call(ops, "finishOp", CAMERA, uid, pkg, null);
    System.out.println("opérations : commencée " + MODES[started] + ", en cours " + during + ", puis "
        + Reflect.call(ops, "isOpActive", CAMERA, uid, pkg));

    long since = android.os.SystemClock.elapsedRealtime();
    ProbeTask.toBack();
    state("en arrière-plan depuis peu");
    String what = told();
    long after = android.os.SystemClock.elapsedRealtime() - since;
    System.out.println("opérations : prévenue : " + what + ", après cinq secondes " + (after >= 5000));
    state("en arrière-plan");
    System.out.println("opérations : commencée en arrière-plan "
        + MODES[(Integer) Reflect.call(ops, "startOpNoThrow", CAMERA, uid, pkg, null, null)] + ", en cours "
        + Reflect.call(ops, "isOpActive", CAMERA, uid, pkg));

    ProbeTask.toFront(context);
    System.out.println("opérations : revenue, prévenue : " + told());
    state("de nouveau au premier plan");

    ProcessLauncher.permissionFromProbe(pkg, "android.permission.CAMERA", false);
    System.out.println("opérations : retirée, prévenue : " + told());
    state("sans la permission");
    Reflect.call(ops, "stopWatchingMode", listener);
    ProcessLauncher.permissionFromProbe(pkg, "android.permission.CAMERA", true);
    Thread.sleep(300);
    System.out.println("opérations : écouteur retiré, prévenue : " + (told.isEmpty() ? "non" : "oui"));
  }
}
