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
 * An application of several APKs (e2e process-install-splits) has /sdcard/install-me-*.apk too, in
 * the same session; those of /sdcard/install-more come in a second one, which inherits the
 * installed APKs (MODE_INHERIT_EXISTING), as a store adds a part of an application.
 * Each line is what the application sees; the run ends 25 s after the launch (endFromProbe).
 */
public final class InstallProbe {
  private InstallProbe() {}

  static final String ACTION = "aa.host.INSTALL_STATUS";
  private static final java.util.List<String> events = new java.util.ArrayList<>();
  private static boolean inherited;
  /** SessionParams.setDontKillApp, for the sessions that complete a package (UpdateProbe). */
  static boolean dontKill;

  /** What PackageInstaller.registerSessionCallback tells, in order; the progress as a percentage. */
  private static final class Events extends android.content.pm.PackageInstaller.SessionCallback {
    private static void add(String event) {
      synchronized (events) {
        events.add(event);
      }
    }

    @Override
    public void onCreated(int sessionId) {
      add("créée");
    }

    @Override
    public void onBadgingChanged(int sessionId) {
      add("présentation");
    }

    @Override
    public void onActiveChanged(int sessionId, boolean active) {
      add(active ? "ouverte" : "refermée");
    }

    @Override
    public void onProgressChanged(int sessionId, float progress) {
      add(Math.round(progress * 100) + " %");
    }

    @Override
    public void onFinished(int sessionId, boolean success) {
      add(success ? "réussie" : "échouée");
    }
  }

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
    Object installer = Reflect.call(Reflect.call(app, "getPackageManager"), "getPackageInstaller");
    // On a thread of their own: the receiver's waits for the last of them.
    Object eventThread = Reflect.newInstance(Class.forName("android.os.HandlerThread"), "InstallEvents");
    Reflect.call(eventThread, "start");
    Reflect.call(installer, "registerSessionCallback", new Events(),
        Reflect.newInstance(Class.forName("android.os.Handler"), Reflect.call(eventThread, "getLooper")));
    Thread t = new Thread(() -> {
      try {
        java.util.List<File> apks = new java.util.ArrayList<>();
        apks.add(new File("/sdcard/install-me.apk"));
        for (File f : apks("/sdcard")) if (f.getName().startsWith("install-me-")) apks.add(f);
        install(app, apks, null);
      } catch (Throwable e) {
        while (e instanceof java.lang.reflect.InvocationTargetException && e.getCause() != null) e = e.getCause();
        System.out.println("installation : échec " + e);
        ProcessLauncher.endFromProbe();
      }
    }, "InstallProbe");
    t.start();
    return Boolean.FALSE;  // the run goes on: the status, then the installed application
  }

  static java.util.List<File> apks(String dir) {
    File[] files = new File(dir).listFiles();
    java.util.List<File> out = new java.util.ArrayList<>();
    if (files != null) for (File f : files) if (f.getName().endsWith(".apk")) out.add(f);
    java.util.Collections.sort(out);
    return out;
  }

  /** A session of these APKs; `inherit`: the installed package it completes, or null. */
  static void install(Object app, java.util.List<File> apks, String inherit) throws Exception {
    Object pm = Reflect.call(app, "getPackageManager");
    Object installer = Reflect.call(pm, "getPackageInstaller");
    Class<?> paramsClass = Class.forName("android.content.pm.PackageInstaller$SessionParams");
    // MODE_FULL_INSTALL, MODE_INHERIT_EXISTING.
    Object params = paramsClass.getConstructor(int.class).newInstance(inherit == null ? 1 : 2);
    if (inherit != null) Reflect.call(params, "setAppPackageName", inherit);
    if (inherit != null && dontKill) Reflect.call(params, "setDontKillApp", true);
    int id = (Integer) installer.getClass().getMethod("createSession", paramsClass).invoke(installer, params);
    System.out.println("installation : session créée");
    Object session = installer.getClass().getMethod("openSession", int.class).invoke(installer, id);
    Method openWrite = session.getClass().getMethod("openWrite", String.class, long.class, long.class);
    for (int i = 0; i < apks.size(); i++) {
      File apk = apks.get(i);
      // The names of the parts are the installer's own.
      String name = apks.size() == 1 && inherit == null ? "base.apk" : i + ".apk";
      try (InputStream in = new FileInputStream(apk);
           OutputStream out = (OutputStream) openWrite.invoke(session, name, 0L, apk.length())) {
        byte[] buf = new byte[65536];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        session.getClass().getMethod("fsync", OutputStream.class).invoke(session, out);
      }
      Reflect.call(session, "setStagingProgress", (i + 1f) / apks.size());
    }
    String[] names = (String[]) session.getClass().getMethod("getNames").invoke(session);
    // Not their size: the signed samples' depends on the keys the build makes.
    System.out.println("installation : écrite, fichiers " + String.join(",", names));
    android.content.Intent intent = new android.content.Intent(ACTION);
    Reflect.call(intent, "setPackage", (String) Reflect.call(app, "getPackageName"));
    Object pending = Class.forName("android.app.PendingIntent")
        .getMethod("getBroadcast", Class.forName("android.content.Context"), int.class, android.content.Intent.class, int.class)
        .invoke(null, app, 0, intent, 0x02000000 /* FLAG_MUTABLE */ | 0x08000000 /* FLAG_UPDATE_CURRENT */);
    Object sender = Reflect.call(pending, "getIntentSender");
    session.getClass().getMethod("commit", Class.forName("android.content.IntentSender")).invoke(session, sender);
    System.out.println("installation : validée");
  }

  /** Until the package is installed: the session's commit does not wait for it. */
  static void await(Object app, String packageName) throws Exception {
    Object pm = Reflect.call(app, "getPackageManager");
    Method packageInfo = pm.getClass().getMethod("getPackageInfo", String.class, int.class);
    for (int i = 0; ; i++) {
      try {
        packageInfo.invoke(pm, packageName, 0);
        return;
      } catch (java.lang.reflect.InvocationTargetException notYet) {
        if (i == 600) throw notYet;
        Thread.sleep(50);
      }
    }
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
    System.out.println("installation : faite pour Android " + Reflect.call(pm, "getTargetSdkVersion", pkg));
    String[] splits = (String[]) info.getClass().getField("splitNames").get(info);
    java.util.List<File> more = apks("/sdcard/install-more");
    if (splits != null || !more.isEmpty()) {
      System.out.println("installation : parties " + String.join(",", splits == null ? new String[0] : splits) + ", chemins "
          + String.join(",", (String[]) ai.getClass().getField("splitSourceDirs").get(ai)) + ", ABI "
          + Reflect.get(ai, "primaryCpuAbi") + ", installateur " + Reflect.call(pm, "getInstallerPackageName", pkg));
    }
    if (!more.isEmpty() && !inherited) {
      inherited = true;
      install(app, more, pkg);
      return;
    }
    Thread.sleep(500);  // the last callback comes after the status
    synchronized (events) {
      System.out.println("installation : événements " + String.join(", ", events));
    }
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
