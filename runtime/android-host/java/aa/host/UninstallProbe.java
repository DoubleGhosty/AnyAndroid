package aa.host;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import java.io.File;
import java.lang.reflect.InvocationTargetException;
import java.util.Arrays;
import java.util.Collections;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * An application uninstalled by the one that installed it (e2e process-uninstall), run in the process of installer-demo.
 * leaving-demo is installed from /sdcard/leaving.apk, started, and leaves something everywhere (LeavingApp); it is uninstalled
 * while its activity is in front and its service bound, then installed again: it finds nothing of its own, its uid is another
 * and that of basic-activity, installed after it, has not moved. It is uninstalled again with its data kept: it gets them back,
 * with its uid. What is refused: a package that is not there, one of the image, one whose uninstallation is blocked.
 *
 * <p>{@link Other}, run in share-demo on the same device, has to ask: the dialog of the image's PackageInstaller, cancelled, then
 * that of ACTION_DELETE, accepted. {@link Back}, in installer-demo again, whose system was not running then, installs it: it finds
 * nothing of its own.
 */
public final class UninstallProbe {
  private UninstallProbe() {}

  private static final String APK = "/sdcard/leaving.apk", STATUS = "aa.host.UNINSTALL_STATUS", READY = "aa.host.LEAVING_READY";
  private static final String EXTRA = "android.intent.extra.";

  private static Object app, pm, installer;
  /** Whether the dialog of an uninstallation that the user has to accept is opened. */
  private static boolean asked;
  private static final BlockingQueue<Intent> received = new ArrayBlockingQueue<>(100);

  private interface Scenario {
    void run() throws Exception;
  }

  public static Object run(Object application) throws Exception {
    return start(application, UninstallProbe::uninstalled);
  }

  public static final class Other {
    public static Object run(Object application) throws Exception {
      return start(application, () -> {
        asked = true;
        uninstall(LeavingApp.NAME, 0);
        Intent delete = new Intent("android.intent.action.DELETE");
        delete.setData(android.net.Uri.parse("package:" + LeavingApp.NAME));
        Reflect.call(ShareProbe.sender, "startActivity", delete);
        say(next("android.intent.action.UID_REMOVED"));
        System.out.println("désinstallation : " + LeavingApp.NAME + (there(LeavingApp.NAME) ? " là" : " parti"));
      });
    }
  }

  public static final class Back {
    public static Object run(Object application) throws Exception {
      return start(application, () -> {
        install(APK, LeavingApp.NAME);
        open();
      });
    }
  }

  private static Object start(Object application, Scenario scenario) throws Exception {
    app = application;
    pm = Reflect.call(app, "getPackageManager");
    installer = Reflect.call(pm, "getPackageInstaller");
    Object thread = Reflect.newInstance(Reflect.type("android.os.HandlerThread"), "Uninstall");
    Reflect.call(thread, "start");
    Object handler = Reflect.newInstance(Reflect.type("android.os.Handler"), Reflect.call(thread, "getLooper"));
    BroadcastReceiver receiver = new BroadcastReceiver() {
      @Override
      public void onReceive(Context c, Intent intent) {
        received.add(intent);
      }
    };
    Object own = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), STATUS);
    Reflect.call(own, "addAction", READY);
    Object removals = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), "android.intent.action.PACKAGE_REMOVED");
    Reflect.call(removals, "addAction", "android.intent.action.PACKAGE_FULLY_REMOVED");
    Reflect.call(removals, "addDataScheme", "package");
    Object uids = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), "android.intent.action.UID_REMOVED");
    for (Object filter : new Object[] {own, removals, uids}) {
      Reflect.call(app, "registerReceiver", receiver, filter, null, handler, 4 /* RECEIVER_NOT_EXPORTED */);
    }
    Thread t = new Thread(() -> {
      try {
        scenario.run();
      } catch (Throwable e) {
        while ((e instanceof InvocationTargetException || e.getClass() == RuntimeException.class) && e.getCause() != null) e = e.getCause();
        System.out.println("désinstallation : échec " + e);
        e.printStackTrace();
      }
      System.out.println("désinstallation : fini");
      ProcessLauncher.endFromProbe();
    }, "UninstallProbe");
    t.start();
    return Boolean.FALSE;  // the run goes on until the scenario's end
  }

  private static void uninstalled() throws Exception {
    int uid = install(APK, LeavingApp.NAME), other = install("/sdcard/basic.apk", "com.anyandroid.samples.basic");
    open();
    bind();
    uninstall(LeavingApp.NAME, 0);
    System.out.println("désinstallation : uid " + Arrays.toString((String[]) Reflect.call(pm, "getPackagesForUid", uid)) + ", nom "
        + Reflect.call(pm, "getNameForUid", uid) + ", lancement " + Reflect.call(pm, "getLaunchIntentForPackage", LeavingApp.NAME));
    uninstall(LeavingApp.NAME, 0);
    uninstall("com.android.settings", 0);

    int next = install(APK, LeavingApp.NAME);
    System.out.println("désinstallation : uid de Passager " + (next > other ? "nouvel" : "ancien " + next) + ", l'autre "
        + (uid("com.anyandroid.samples.basic") == other ? "le même" : "changé"));
    open();
    System.out.println("désinstallation : bloquée " + block(true));
    uninstall(LeavingApp.NAME, 0);
    System.out.println("désinstallation : bloquée " + block(false));

    uninstall(LeavingApp.NAME, 1 /* DELETE_KEEP_DATA */);
    System.out.println("désinstallation : uid de Passager " + (install(APK, LeavingApp.NAME) == next ? "le même" : "changé"));
    open();
  }

  private static int uid(String name) throws Exception {
    return (Integer) pm.getClass().getMethod("getPackageUid", String.class, int.class).invoke(pm, name, 0);
  }

  private static int install(String apk, String name) throws Exception {
    InstallProbe.install(app, Collections.singletonList(new File(apk)), null);
    InstallProbe.await(app, name);
    return uid(name);
  }

  private static boolean block(boolean blocked) throws Exception {
    Object service = android.app.ActivityThread.getPackageManager();
    Reflect.call(service, "setBlockUninstallForUser", LeavingApp.NAME, blocked, 0);
    return (Boolean) Reflect.call(service, "getBlockUninstallForUser", LeavingApp.NAME, 0);
  }

  /** Starts it; the user gives it the camera once it has said what it found. */
  private static void open() throws Exception {
    Intent intent = new Intent("android.intent.action.MAIN");
    intent.setComponent(new ComponentName(LeavingApp.NAME, LeavingApp.NAME + ".MainActivity"));
    intent.addFlags(0x10000000 /* FLAG_ACTIVITY_NEW_TASK */);
    Reflect.call(intent, "putExtra", LeavingApp.DONE, answer(READY));
    Reflect.call(app, "startActivity", intent);
    next(READY);
    Reflect.call(pm, "grantRuntimePermission", LeavingApp.NAME, "android.permission.CAMERA",
        Reflect.callStatic(Reflect.type("android.os.Process"), "myUserHandle"));
  }

  private static PendingIntent answer(String action) {
    Intent intent = new Intent(action);
    intent.setPackage((String) Reflect.call(app, "getPackageName"));
    return (PendingIntent) Reflect.callStatic(PendingIntent.class, "getBroadcast", app, 0, intent,
        0x02000000 /* FLAG_MUTABLE */ | 0x08000000 /* FLAG_UPDATE_CURRENT */);
  }

  /** The next answer or broadcast; the broadcasts that come before the one of that action are said. */
  private static Intent next(String action) throws Exception {
    while (true) {
      Intent i = received.poll(60, TimeUnit.SECONDS);
      if (i == null) throw new IllegalStateException("rien reçu : " + action);
      if (action.equals(i.getAction())) return i;
      say(i);
    }
  }

  private static void say(Intent i) {
    String action = i.getAction();
    System.out.println("diffusion : " + action.substring(action.lastIndexOf('.') + 1)
        + (i.getData() == null ? "" : ", " + i.getData()) + ", uid " + (i.getIntExtra(EXTRA + "UID", -1) > 10000)
        + ", données " + (i.getBooleanExtra(EXTRA + "DATA_REMOVED", false) ? "ôtées" : "gardées")
        + (i.getBooleanExtra(EXTRA + "REPLACING", false) ? ", remplacé" : "")
        + (i.getBooleanExtra(EXTRA + "REMOVED_FOR_ALL_USERS", false) ? ", pour tous" : ""));
  }

  private static void uninstall(String name, int flags) throws Exception {
    Reflect.call(installer, "uninstall", name, flags, answer(STATUS).getIntentSender());
    Intent status = null;
    // The status comes first or last: the broadcasts are on their way while it is given.
    Intent last = null;
    boolean gone = false;
    while (status == null || (gone && last == null)) {
      Intent i = received.poll(60, TimeUnit.SECONDS);
      if (i == null) throw new IllegalStateException("rien reçu : désinstallation de " + name);
      if (STATUS.equals(i.getAction())) {
        gone = i.getIntExtra("android.content.pm.extra.STATUS", -100) == 0;
        if (i.getIntExtra("android.content.pm.extra.STATUS", -100) == -1 /* STATUS_PENDING_USER_ACTION */) {
          System.out.println("désinstallation : " + name + ", à la personne de dire");
          if (!asked) return;
          Reflect.call(ShareProbe.sender, "startActivity", i.getParcelableExtra("android.intent.extra.INTENT", Intent.class));
          continue;
        }
        status = i;
        continue;
      }
      say(i);
      if (i.getAction().endsWith((flags & 1) != 0 ? "PACKAGE_REMOVED" : "UID_REMOVED")) last = i;
    }
    System.out.println("désinstallation : " + status.getStringExtra("android.content.pm.extra.PACKAGE_NAME") + ", statut "
        + status.getIntExtra("android.content.pm.extra.STATUS", -100) + " ("
        + status.getStringExtra("android.content.pm.extra.STATUS_MESSAGE") + "), "
        + status.getIntExtra("android.content.pm.extra.LEGACY_STATUS", -100) + ", " + (there(name) ? "là" : "parti"));
  }

  private static boolean there(String name) {
    try {
      uid(name);
      return true;
    } catch (Exception e) {
      return false;
    }
  }

  private static void bind() throws Exception {
    Intent work = new Intent();
    work.setComponent(new ComponentName(LeavingApp.NAME, LeavingApp.Work.class.getName()));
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
