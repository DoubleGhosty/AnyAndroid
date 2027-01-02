package aa.host;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import java.io.File;
import java.lang.reflect.InvocationTargetException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * An application updated while it runs (e2e process-update), run in the process of installer-demo, which has its resources open.
 * Version 1 of update-demo is installed, started, and its service bound; version 2 replaces it: its process ends, its service with
 * it, the broadcasts come in Android's order, the new version is told in a process of its own, and finds what the first had left but
 * its notification. Version 1 is then refused, and version 2, which ran, has not been stopped. Last, a part is added to it with
 * setDontKillApp: it goes on, and its code is there.
 *
 * <p>{@link Later}, in another run on the same device: the folders of the versions replaced are gone, what was there still is.
 */
public final class UpdateProbe {
  private UpdateProbe() {}

  private static final String EXTRA = "android.intent.extra.";

  private static Object app, pm;
  private static final BlockingQueue<Intent> received = new ArrayBlockingQueue<>(100);

  public static Object run(Object application) throws Exception {
    return start(application, () -> {
      InstallProbe.install(app, Collections.singletonList(new File("/sdcard/v1.apk")), null);
      until(InstallProbe.ACTION, 0);
      describe();
      open();
      Reflect.call(pm, "grantRuntimePermission", UpdatingApp.NAME, "android.permission.CAMERA",
          Reflect.callStatic(Reflect.type("android.os.Process"), "myUserHandle"));
      work();
      bind();

      InstallProbe.install(app, Collections.singletonList(new File("/sdcard/v2.apk")), null);
      until(InstallProbe.ACTION, 1);
      describe();
      open();

      InstallProbe.install(app, Collections.singletonList(new File("/sdcard/v1.apk")), null);
      until(InstallProbe.ACTION, 0);
      work();

      InstallProbe.dontKill = true;
      InstallProbe.install(app, Collections.singletonList(new File("/sdcard/module.apk")), UpdatingApp.NAME);
      until(InstallProbe.ACTION, 1);
      describe();
      work();
    });
  }

  public static final class Later {
    public static Object run(Object application) throws Exception {
      return start(application, () -> {
        String[] there = new File("/data/app").list();
        List<String> its = new ArrayList<>();
        for (String name : there) if (name.startsWith(UpdatingApp.NAME)) its.add(name);
        describe();
        System.out.println("mise à jour : dossiers " + its + ", reste à ôter " + new File("/data/app/leftovers.list").exists());
        open();
      });
    }
  }

  private interface Scenario {
    void run() throws Exception;
  }

  private static Object start(Object application, Scenario scenario) throws Exception {
    app = application;
    pm = Reflect.call(app, "getPackageManager");
    Object thread = Reflect.newInstance(Reflect.type("android.os.HandlerThread"), "Update");
    Reflect.call(thread, "start");
    Object handler = Reflect.newInstance(Reflect.type("android.os.Handler"), Reflect.call(thread, "getLooper"));
    BroadcastReceiver receiver = new BroadcastReceiver() {
      @Override
      public void onReceive(Context c, Intent intent) {
        received.add(intent);
      }
    };
    Object own = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), InstallProbe.ACTION);
    Object says = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), UpdatingApp.SAYS);
    Object packages = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), "android.intent.action.PACKAGE_REMOVED");
    Reflect.call(packages, "addAction", "android.intent.action.PACKAGE_FULLY_REMOVED");
    Reflect.call(packages, "addAction", "android.intent.action.PACKAGE_ADDED");
    Reflect.call(packages, "addAction", "android.intent.action.PACKAGE_REPLACED");
    Reflect.call(packages, "addAction", "android.intent.action.MY_PACKAGE_REPLACED");
    Reflect.call(packages, "addDataScheme", "package");
    Reflect.call(app, "registerReceiver", receiver, own, null, handler, 4 /* RECEIVER_NOT_EXPORTED */);
    Reflect.call(app, "registerReceiver", receiver, says, null, handler, 2 /* RECEIVER_EXPORTED */);
    Reflect.call(app, "registerReceiver", receiver, packages, null, handler, 4);
    Thread t = new Thread(() -> {
      try {
        scenario.run();
      } catch (Throwable e) {
        while ((e instanceof InvocationTargetException || e.getClass() == RuntimeException.class) && e.getCause() != null) e = e.getCause();
        System.out.println("mise à jour : échec " + e);
        e.printStackTrace();
      }
      System.out.println("mise à jour : fini");
      ProcessLauncher.endFromProbe();
    }, "UpdateProbe");
    t.start();
    return Boolean.FALSE;  // the run goes on until the scenario's end
  }

  /**
   * Waits for that answer and for what the application has to say by then: said once all are there, the broadcasts and the status in
   * their order, then the application's words, which come from another process.
   */
  private static void until(String action, int words) throws Exception {
    List<String> said = new ArrayList<>();
    boolean there = false;
    while (!there || said.size() < words) {
      Intent i = received.poll(90, TimeUnit.SECONDS);
      if (i == null) throw new IllegalStateException("rien reçu : " + action + ", " + said);
      if (UpdatingApp.SAYS.equals(i.getAction())) {
        said.add(i.getStringExtra(UpdatingApp.TEXT));
        continue;
      }
      there |= action.equals(i.getAction());
      if (InstallProbe.ACTION.equals(i.getAction())) {
        System.out.println("mise à jour : statut " + i.getIntExtra("android.content.pm.extra.STATUS", -100) + " ("
            + i.getStringExtra("android.content.pm.extra.STATUS_MESSAGE") + ")");
      } else {
        String name = i.getAction().substring("android.intent.action.".length());
        System.out.println("diffusion : " + name + ", " + i.getData() + (i.getBooleanExtra(EXTRA + "REPLACING", false) ? ", remplacé" : "")
            + (name.equals("PACKAGE_REMOVED") ? (i.getBooleanExtra(EXTRA + "DATA_REMOVED", true) ? ", données ôtées" : ", données gardées")
                + (i.getBooleanExtra(EXTRA + "DONT_KILL_APP", false) ? ", sans arrêt" : "") : ""));
      }
    }
    for (String text : said) System.out.println("application mise à jour : " + text);
  }

  /** What the package manager says, and what this process reads in the resources of the package. */
  private static void describe() throws Exception {
    Object info = pm.getClass().getMethod("getPackageInfo", String.class, int.class).invoke(pm, UpdatingApp.NAME, 0);
    Object ai = Reflect.get(info, "applicationInfo");
    Object resources = Reflect.call(pm, "getResourcesForApplication", UpdatingApp.NAME);
    System.out.println("mise à jour : version " + Reflect.get(info, "versionName") + ", parties "
        + Arrays.toString((String[]) Reflect.get(info, "splitNames")) + ", " + Reflect.get(ai, "sourceDir") + ", nom « "
        + Reflect.call(pm, "getApplicationLabel", ai) + " », lu « "
        + Reflect.call(resources, "getString", (Integer) Reflect.call(resources, "getIdentifier", "name", "string", UpdatingApp.NAME))
        + " », mis à jour " + (((Long) Reflect.get(info, "lastUpdateTime")) > ((Long) Reflect.get(info, "firstInstallTime"))));
  }

  private static void open() throws Exception {
    Intent intent = new Intent("android.intent.action.MAIN");
    intent.setComponent(new ComponentName(UpdatingApp.NAME, UpdatingApp.NAME + ".MainActivity"));
    intent.addFlags(0x10000000 /* FLAG_ACTIVITY_NEW_TASK */);
    Reflect.call(app, "startActivity", intent);
    answer();
  }

  private static void work() throws Exception {
    Intent work = new Intent();
    work.setComponent(new ComponentName(UpdatingApp.NAME, UpdatingApp.Work.class.getName()));
    Reflect.call(app, "startService", work);
    answer();
  }

  private static void answer() throws Exception {
    Intent i = received.poll(90, TimeUnit.SECONDS);
    if (i == null || !UpdatingApp.SAYS.equals(i.getAction())) throw new IllegalStateException("réponse attendue, reçu " + i);
    System.out.println("application mise à jour : " + i.getStringExtra(UpdatingApp.TEXT));
  }

  private static void bind() throws Exception {
    Intent work = new Intent();
    work.setComponent(new ComponentName(UpdatingApp.NAME, UpdatingApp.Work.class.getName()));
    BlockingQueue<String> bound = new ArrayBlockingQueue<>(1);
    android.content.ServiceConnection connection = new android.content.ServiceConnection() {
      @Override
      public void onServiceConnected(ComponentName name, android.os.IBinder service) {
        bound.add("lié");
      }

      @Override
      public void onServiceDisconnected(ComponentName name) {
        System.out.println("service : plus là");
      }
    };
    Reflect.call(app, "bindService", work, connection, 1 /* BIND_AUTO_CREATE */);
    System.out.println("service : " + bound.poll(60, TimeUnit.SECONDS));
  }
}
