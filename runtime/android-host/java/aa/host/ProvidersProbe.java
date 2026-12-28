package aa.host;

import android.app.IUidObserver;
import android.os.Binder;
import android.os.IBinder;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * Content providers and processes, in bind-demo (e2e process-providers): the URI permissions
 * given by an application of the image (a file of Contacts, not exported, read before, with and
 * after the grant), the references on a provider of another process and its death, the state a
 * process leaves for its ApplicationExitInfo, the observers of the uids and the pids the
 * application is told. Another application, without PACKAGE_USAGE_STATS, is refused the
 * observers (e2e process-providers-refused, platform-demo).
 */
public final class ProvidersProbe {
  private ProvidersProbe() {}

  private static final String AUTHORITY = "com.anyandroid.samples.bind.remote";
  private static final String REMOTE = "com.anyandroid.samples.bind:remote";
  private static final String CLOCK = "com.android.deskclock";
  private static final int READ = 1, WRITE = 2, PREFIX = 0x80;

  public static Object run(Object application) {
    new Thread(() -> {
      try {
        if ("com.anyandroid.samples.bind".equals(Reflect.call(application, "getPackageName"))) {
          grants(application);
          references(application);
          death(application);
        } else {
          refused(application);
        }
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  private static Object uri(String path) {
    return parse("content://" + AUTHORITY + path);
  }

  private static Object activityManager() {
    return Reflect.callStatic(Reflect.type("android.app.ActivityManager"), "getService");
  }

  private interface Work {
    Object run() throws Exception;
  }

  /** The result of the work, or its exception with the uids and tokens of this run left out. */
  private static String attempt(Work work) {
    try {
      return String.valueOf(work.run());
    } catch (Throwable t) {
      while ((t instanceof java.lang.reflect.InvocationTargetException || t.getClass() == IllegalStateException.class)
          && t.getCause() != null) {
        t = t.getCause();
      }
      return t.getClass().getSimpleName() + " : " + String.valueOf(t.getMessage()).replaceAll("(?i)\\b(pid|uid)([= ])\\d+", "$1$2N")
          .replaceAll("@[0-9a-f]+", "@N");
    }
  }

  // --- URI permissions ---------------------------------------------------------------------------

  /** The FileProvider of Contacts, not exported, which lets its URIs be granted: its cache directory. */
  private static final String FILES = "content://com.android.contacts.files/my_cache";
  private static final String CONTACTS = "com.android.contacts";

  private static Object parse(String uri) {
    return Reflect.callStatic(Reflect.type("android.net.Uri"), "parse", uri);
  }

  private static String checked(Object context, String path, int uid, int mode) {
    int r = (Integer) Reflect.call(context, "checkUriPermission", parse(FILES + path), -1, uid, mode);
    return r == 0 ? "accordé" : "refusé";
  }

  private static void grants(Object app) throws Exception {
    Object resolver = Reflect.call(app, "getContentResolver");
    int uid = android.os.Process.myUid();
    await(CLOCK);  // started for its receiver by the activity in front (PingOtherPackage)
    // Its process, started for its provider; the reference is kept until the end.
    Object client = Reflect.call(resolver, "acquireUnstableContentProviderClient", parse(FILES));
    await(CONTACTS);
    await("android.process.acore");  // ContactsProvider's, which Contacts asks as it starts
    ProcessDebug.runProbe(CONTACTS, Giver.class.getName());
    System.out.println("sans octroi : " + checked(app, "/1", uid, READ) + ", " + read(resolver));
    ProcessDebug.runProbe(CONTACTS, Giver.class.getName());
    System.out.println("octroi en lecture : lecture " + checked(app, "/1", uid, READ) + ", écriture "
        + checked(app, "/1", uid, WRITE) + ", autre adresse " + checked(app, "/2", uid, READ) + ", autre uid "
        + checked(app, "/1", uid + 5000, READ) + ", " + read(resolver));
    ProcessDebug.runProbe(CONTACTS, Giver.class.getName());
    System.out.println("révoqué : " + checked(app, "/1", uid, READ) + ", " + read(resolver));
    ProcessDebug.runProbe(CONTACTS, Giver.class.getName());
    System.out.println("octroi par préfixe : dessous " + checked(app, "/a/2", uid, WRITE) + ", à côté "
        + checked(app, "/b", uid, READ));
    ProcessDebug.runProbe(CONTACTS, Giver.class.getName());
    System.out.println("révoqué pour le paquet : " + checked(app, "/a/2", uid, WRITE));
    Reflect.call(client, "close");

    System.out.println("donner ce qu'on n'a pas : "
        + attempt(() -> Reflect.call(app, "grantUriPermission", CLOCK, parse(FILES + "/1"), READ)));
    System.out.println("fournisseur qui n'accorde pas : "
        + attempt(() -> Reflect.call(app, "grantUriPermission", CLOCK, uri("/a"), READ)));
    System.out.println("drapeau étranger : "
        + attempt(() -> Reflect.call(app, "grantUriPermission", CLOCK, uri("/a"), 0x10000000)));
    // An intent gives its data to the activity it starts: refused as well.
    Object intent = Reflect.newInstance(Reflect.type("android.content.Intent"), "android.intent.action.VIEW", parse(FILES + "/1"));
    Reflect.call(intent, "setClassName", CLOCK, CLOCK + ".DeskClock");
    Reflect.call(intent, "addFlags", READ | 0x10000000);  // FLAG_ACTIVITY_NEW_TASK
    System.out.println("donner par une intention : " + attempt(() -> Reflect.call(app, "startActivity", intent)));
  }

  private static String read(Object resolver) {
    return "lu : " + attempt(() -> {
      try (java.io.InputStream in = (java.io.InputStream) Reflect.call(resolver, "openInputStream", parse(FILES + "/1"))) {
        byte[] b = new byte[64];
        return new String(b, 0, in.read(b), "UTF-8");
      }
    });
  }

  /** In Contacts' process, one step at each run: writes the file, gives it, takes it back. */
  public static final class Giver {
    private static int step;

    private Giver() {}

    public static Object run(Object app) throws Exception {
      String target = "com.anyandroid.samples.bind";
      switch (step++) {
        case 0:
          Object resolver = Reflect.call(app, "getContentResolver");
          try (java.io.OutputStream out = (java.io.OutputStream) Reflect.call(resolver, "openOutputStream", parse(FILES + "/1"))) {
            out.write("carte de Contacts".getBytes("UTF-8"));
          }
          break;
        case 1:
          Reflect.call(app, "grantUriPermission", target, parse(FILES + "/1"), READ);
          break;
        case 2:
          Reflect.call(app, "revokeUriPermission", parse(FILES + "/1"), READ);
          break;
        case 3:
          Reflect.call(app, "grantUriPermission", target, parse(FILES + "/a"), READ | WRITE | PREFIX);
          break;
        default:
          Reflect.call(app, "revokeUriPermission", target, parse(FILES + "/a"), READ | WRITE);
          break;
      }
      return Boolean.FALSE;
    }
  }

  // --- References --------------------------------------------------------------------------------

  private static void references(Object app) throws Exception {
    Object resolver = Reflect.call(app, "getContentResolver");
    Object unstable = Reflect.call(resolver, "acquireUnstableContentProviderClient", uri("/"));
    Object stable = Reflect.call(resolver, "acquireContentProviderClient", uri("/"));
    await(REMOTE);
    Object am = activityManager();
    IBinder connection = connection(unstable);
    System.out.println("connexion donnée : " + (connection != null) + ", la même pour les deux : "
        + (connection == connection(stable)));
    System.out.println("une référence de plus, puis de moins : " + attempt(() -> Reflect.call(am, "refContentProvider", connection, 0, 1))
        + ", " + attempt(() -> Reflect.call(am, "refContentProvider", connection, 0, -1)));
    System.out.println("trop de moins : " + attempt(() -> Reflect.call(am, "refContentProvider", connection, -9, 0)));
    System.out.println("autre objet : " + attempt(() -> Reflect.call(am, "refContentProvider", new Binder(), 1, 0)));
    System.out.println("rien : " + attempt(() -> Reflect.call(am, "refContentProvider", null, 1, 0)));
    // The provider is alive: the caller is not believed.
    attempt(() -> Reflect.call(am, "unstableProviderDied", connection));
    System.out.println("dit mort à tort : " + attempt(() -> Reflect.call(am, "refContentProvider", connection, 0, 0)));
    Reflect.call(stable, "close");
    Reflect.call(unstable, "close");
  }

  /** ContentProviderHolder.connection of a client's provider (ActivityThread's own record). */
  private static IBinder connection(Object client) {
    Object thread = Reflect.callStatic(Reflect.type("android.app.ActivityThread"), "currentActivityThread");
    Object binder = Reflect.call(Reflect.get(client, "mContentProvider"), "asBinder");
    Object count = Reflect.call(Reflect.get(thread, "mProviderRefCountMap"), "get", binder);
    return (IBinder) Reflect.get(Reflect.get(count, "holder"), "connection");
  }

  // --- The death of a process ----------------------------------------------------------------------

  private static final LinkedBlockingQueue<String> seen = new LinkedBlockingQueue<>();

  private static final class Observer extends IUidObserver.Stub {
    @Override
    public void onUidGone(int uid, boolean disabled) {
      seen.add("fini");
    }

    @Override
    public void onUidActive(int uid) {
      seen.add("actif");
    }

    @Override
    public void onUidStateChanged(int uid, int procState, long procStateSeq, int capability) {
      seen.add("état " + procState);
    }

    @Override
    public void onUidIdle(int uid, boolean disabled) {}

    @Override
    public void onUidCachedChanged(int uid, boolean cached) {}

    @Override
    public void onUidProcAdjChanged(int uid, int adj) {}
  }

  private static void death(Object app) throws Exception {
    Object pm = Reflect.call(app, "getPackageManager");
    Object manager = Reflect.call(app, "getSystemService", "activity");
    Object am = activityManager();
    // The pids: this process's own, and the remote one's.
    int own = android.os.Process.myPid();
    int remote = pidOf(manager, REMOTE);
    System.out.println("processus : principal " + (pidOf(manager, "com.anyandroid.samples.bind") == own) + ", distant "
        + (remote != 0 && remote != own));
    Object state = Reflect.newInstance(Reflect.type("android.app.ActivityManager$RunningAppProcessInfo"));
    Reflect.callStatic(Reflect.type("android.app.ActivityManager"), "getMyMemoryState", state);
    System.out.println("getMyMemoryState : " + (Reflect.get(state, "pid").equals(own)));

    Object token = Reflect.call(am, "registerUidObserverForUids", new Observer(), 1 | 2 | 8, -1,
        "com.anyandroid.samples.bind", new int[] {(Integer) Reflect.call(pm, "getPackageUid", CLOCK, 0)});
    System.out.println("observateur : " + (token != null));

    System.out.println("résumé trop long : "
        + attempt(() -> Reflect.call(manager, "setProcessStateSummary", (Object) new byte[129])));
    Object resolver = Reflect.call(app, "getContentResolver");
    Object client = Reflect.call(resolver, "acquireUnstableContentProviderClient", uri("/"));
    IBinder connection = connection(client);
    end(REMOTE);
    for (int i = 0; i < 100 && (pidOf(manager, REMOTE) != 0 || !dead(client)); i++) Thread.sleep(100);
    System.out.println("processus distant fini, fournisseur oublié du client : " + dead(client) + ", référence : "
        + attempt(() -> Reflect.call(am, "refContentProvider", connection, 0, 1)));
    List<?> exits = (List<?>) Reflect.call(manager, "getHistoricalProcessExitReasons", null, 0, 1);
    Object exit = exits.get(0);
    System.out.println("fin de " + Reflect.call(exit, "getProcessName") + ", pid juste : "
        + Reflect.call(exit, "getPid").equals(remote) + ", résumé : "
        + new String((byte[]) Reflect.call(exit, "getProcessStateSummary"), "UTF-8"));
    // Asked again: its process starts again.
    Object cursor = Reflect.call(resolver, "query", uri("/"), null, null, null, null);
    Reflect.call(cursor, "moveToFirst");
    int again = pidOf(manager, REMOTE);
    System.out.println("redemandé : " + Reflect.call(cursor, "getString", 1) + ", nouveau processus : "
        + (again != 0 && again != remote));

    end(CLOCK);
    System.out.println("DeskClock : " + seen.poll(20, TimeUnit.SECONDS));
    System.out.println("dépendance : " + attempt(() -> {
      // LoadedApk tells the system the package whose code this process loads (addPackageDependency).
      Object context = Reflect.call(app, "createPackageContext", CLOCK, 1 | 2);
      return Reflect.call(context, "getPackageName");
    }));
  }

  /** The process's own code ends it, on its main thread, once it has answered. */
  private static void end(String process) throws Exception {
    ProcessDebug.runProbe(process, Ender.class.getName());
  }

  /** In the process that ends: leaves its state, then goes. */
  public static final class Ender {
    private Ender() {}

    public static Object run(Object app) throws Exception {
      Object manager = Reflect.call(app, "getSystemService", "activity");
      Reflect.call(manager, "setProcessStateSummary", (Object) "à l'écran 3".getBytes("UTF-8"));
      new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(
          () -> Reflect.callStatic(android.os.Process.class, "killProcess", android.os.Process.myPid()), 300);
      return Boolean.FALSE;
    }
  }

  /** Whether ActivityThread dropped the client's provider (unstableProviderDied). */
  private static boolean dead(Object client) {
    Object thread = Reflect.callStatic(Reflect.type("android.app.ActivityThread"), "currentActivityThread");
    Object map = Reflect.get(thread, "mProviderMap");
    synchronized (map) {
      Object binder = Reflect.call(Reflect.get(client, "mContentProvider"), "asBinder");
      return Reflect.call(Reflect.get(thread, "mProviderRefCountMap"), "get", binder) == null;
    }
  }

  private static int pidOf(Object manager, String process) {
    for (Object info : (List<?>) Reflect.call(manager, "getRunningAppProcesses")) {
      if (process.equals(Reflect.get(info, "processName"))) return (Integer) Reflect.get(info, "pid");
    }
    return 0;
  }

  /** Waits until the process published itself (its Application exists). */
  private static void await(String process) throws InterruptedException {
    for (int i = 0; i < 300; i++) {
      if (Reflect.callStatic(android.os.ServiceManager.class, "checkService", "aa.debug:" + process) != null) return;
      Thread.sleep(100);
    }
    throw new IllegalStateException("processus " + process + " absent");
  }

  // --- An application without PACKAGE_USAGE_STATS -----------------------------------------------------

  private static void refused(Object app) {
    Object am = activityManager();
    String name = (String) Reflect.call(app, "getPackageName");
    System.out.println("observateur : "
        + attempt(() -> Reflect.call(am, "registerUidObserverForUids", new Observer(), 2, -1, name, new int[] {10001})));
    System.out.println("observateur de tous : "
        + attempt(() -> Reflect.call(am, "registerUidObserver", new Observer(), 2, -1, name)));
  }
}
