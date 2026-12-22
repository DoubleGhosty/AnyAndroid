package aa.host;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;

/**
 * An installation as an application store makes it (e2e process-install), run in the process of
 * installer-demo once its activity is in the foreground: PackageInstaller.createSession, the APK
 * pushed to /sdcard/install-me.apk written through Session.openWrite, commit with a PendingIntent
 * of a receiver of the application, then, on STATUS_SUCCESS, PackageManager.getPackageInfo of the
 * new package and its launch intent started: the installed application runs in its own process.
 * Each line is what the application sees; the run ends 25 s after the launch (endFromProbe).
 */
public final class InstallProbe {
  private InstallProbe() {}

  private static final String ACTION = "aa.host.INSTALL_STATUS";

  public static Object run(Object app) throws Exception {
    Class<?> context = Class.forName("android.content.Context");
    Object handlerThread = Reflect.newInstance(Class.forName("android.os.HandlerThread"), "InstallStatus");
    Reflect.call(handlerThread, "start");
    Object handler = Reflect.newInstance(Class.forName("android.os.Handler"), Reflect.call(handlerThread, "getLooper"));
    android.content.BroadcastReceiver receiver = new android.content.BroadcastReceiver() {
      @Override
      public void onReceive(android.content.Context c, android.content.Intent intent) {
        try {
          status(app, intent);
        } catch (Throwable t) {
          while (t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null) t = t.getCause();
          System.out.println("installation : échec " + t);
          ProcessLauncher.endFromProbe();
        }
      }
    };
    Object filter = Reflect.newInstance(Class.forName("android.content.IntentFilter"), ACTION);
    Method register = context.getMethod("registerReceiver", android.content.BroadcastReceiver.class,
        Class.forName("android.content.IntentFilter"), String.class, Class.forName("android.os.Handler"), int.class);
    register.invoke(app, receiver, filter, null, handler, 4 /* RECEIVER_NOT_EXPORTED */);
    Thread t = new Thread(() -> {
      try {
        install(app);
      } catch (Throwable e) {
        while (e instanceof java.lang.reflect.InvocationTargetException && e.getCause() != null) e = e.getCause();
        System.out.println("installation : échec " + e);
        ProcessLauncher.endFromProbe();
      }
    }, "InstallProbe");
    t.start();
    return Boolean.FALSE;  // the run goes on: the status, then the installed application
  }

  private static void install(Object app) throws Exception {
    Object pm = Reflect.call(app, "getPackageManager");
    Object installer = Reflect.call(pm, "getPackageInstaller");
    Class<?> paramsClass = Class.forName("android.content.pm.PackageInstaller$SessionParams");
    Object params = paramsClass.getConstructor(int.class).newInstance(1 /* MODE_FULL_INSTALL */);
    int id = (Integer) installer.getClass().getMethod("createSession", paramsClass).invoke(installer, params);
    System.out.println("installation : session créée");
    Object session = installer.getClass().getMethod("openSession", int.class).invoke(installer, id);
    File apk = new File("/sdcard/install-me.apk");
    Method openWrite = session.getClass().getMethod("openWrite", String.class, long.class, long.class);
    long size = apk.length();
    try (InputStream in = new FileInputStream(apk);
         OutputStream out = (OutputStream) openWrite.invoke(session, "base.apk", 0L, size)) {
      byte[] buf = new byte[65536];
      for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
      session.getClass().getMethod("fsync", OutputStream.class).invoke(session, out);
    }
    String[] names = (String[]) session.getClass().getMethod("getNames").invoke(session);
    System.out.println("installation : " + size + " octets écrits, fichiers " + String.join(",", names));
    android.content.Intent intent = new android.content.Intent(ACTION);
    Reflect.call(intent, "setPackage", (String) Reflect.call(app, "getPackageName"));
    Object pending = Class.forName("android.app.PendingIntent")
        .getMethod("getBroadcast", Class.forName("android.content.Context"), int.class, android.content.Intent.class, int.class)
        .invoke(null, app, 0, intent, 0x02000000 /* FLAG_MUTABLE */ | 0x08000000 /* FLAG_UPDATE_CURRENT */);
    Object sender = Reflect.call(pending, "getIntentSender");
    session.getClass().getMethod("commit", Class.forName("android.content.IntentSender")).invoke(session, sender);
    System.out.println("installation : validée");
  }

  /** The commit's status (PackageInstaller.EXTRA_*), then the installed application started. */
  private static void status(Object app, android.content.Intent intent) throws Exception {
    int status = (Integer) Reflect.call(intent, "getIntExtra", "android.content.pm.extra.STATUS", -100);
    String message = (String) Reflect.call(intent, "getStringExtra", "android.content.pm.extra.STATUS_MESSAGE");
    String pkg = (String) Reflect.call(intent, "getStringExtra", "android.content.pm.extra.PACKAGE_NAME");
    System.out.println("installation : statut " + status + " (" + message + "), paquet " + pkg);
    if (status != 0) {
      ProcessLauncher.endFromProbe();
      return;
    }
    Object pm = Reflect.call(app, "getPackageManager");
    Object info = pm.getClass().getMethod("getPackageInfo", String.class, int.class).invoke(pm, pkg, 0);
    Object ai = info.getClass().getField("applicationInfo").get(info);
    int flags = (Integer) ai.getClass().getField("flags").get(ai);
    System.out.println("installation : " + pkg + " version " + info.getClass().getField("versionName").get(info) + ", uid "
        + ai.getClass().getField("uid").get(ai) + ", système " + ((flags & 1) != 0) + ", "
        + ai.getClass().getField("sourceDir").get(ai));
    android.content.Intent launch = (android.content.Intent) pm.getClass()
        .getMethod("getLaunchIntentForPackage", String.class).invoke(pm, pkg);
    System.out.println("installation : lancement " + (launch == null ? "introuvable" : "trouvé"));
    if (launch == null) {
      ProcessLauncher.endFromProbe();
      return;
    }
    Reflect.call(launch, "addFlags", 0x10000000 /* FLAG_ACTIVITY_NEW_TASK */);
    app.getClass().getMethod("startActivity", android.content.Intent.class).invoke(app, launch);
    Thread end = new Thread(() -> {
      try {
        Thread.sleep(25000);
      } catch (InterruptedException e) {
        return;
      }
      ProcessLauncher.endFromProbe();
    }, "InstallProbeEnd");
    end.start();
  }
}
