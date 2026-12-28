package aa.host;

import java.io.File;
import java.lang.reflect.Method;

/**
 * Packages of one identity (e2e process-shared-user), run in shared-demo's « one »: each APK of /sdcard/install-each in a
 * session of its own, with its status; then what the package manager says of the uid, and who may use whose data directory:
 * NoteProvider, in the process of each package, writes and reads note.txt in that of the package it is given.
 */
public final class SharedUserProbe {
  private SharedUserProbe() {}

  private static final String BASE = "com.anyandroid.samples.sharing", ONE = BASE + ".one", TWO = BASE + ".two",
      APART = BASE + ".apart";
  private static java.util.List<File> left;

  public static Object run(Object app) throws Exception {
    left = InstallProbe.apks("/sdcard/install-each");
    Object thread = Reflect.newInstance(Class.forName("android.os.HandlerThread"), "InstallStatus");
    Reflect.call(thread, "start");
    Object handler = Reflect.newInstance(Class.forName("android.os.Handler"), Reflect.call(thread, "getLooper"));
    android.content.BroadcastReceiver receiver = new android.content.BroadcastReceiver() {
      @Override
      public void onReceive(android.content.Context c, android.content.Intent intent) {
        System.out.println("identité : " + left.remove(0).getName() + ", statut "
            + Reflect.call(intent, "getIntExtra", "android.content.pm.extra.STATUS", -100) + ", "
            + Reflect.call(intent, "getStringExtra", "android.content.pm.extra.STATUS_MESSAGE"));
        next(app);
      }
    };
    Method register = Class.forName("android.content.Context").getMethod("registerReceiver", android.content.BroadcastReceiver.class,
        Class.forName("android.content.IntentFilter"), String.class, Class.forName("android.os.Handler"), int.class);
    register.invoke(app, receiver, Reflect.newInstance(Class.forName("android.content.IntentFilter"), InstallProbe.ACTION), null,
        handler, 4 /* RECEIVER_NOT_EXPORTED */);
    new Thread(() -> next(app), "SharedUser").start();
    return Boolean.FALSE;  // the run goes on until the last status
  }

  private static void next(Object app) {
    try {
      if (!left.isEmpty()) {
        InstallProbe.install(app, java.util.Collections.singletonList(left.get(0)), null);
        return;
      }
      packages(app);
      data(app);
      database(app);
      sound(app);
    } catch (Throwable t) {
      while (t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null) t = t.getCause();
      System.out.println("identité : échec " + t);
    }
    ProcessLauncher.endFromProbe();
  }

  private static void packages(Object app) throws Exception {
    Object pm = Reflect.call(app, "getPackageManager");
    int one = uid(pm, ONE), two = uid(pm, TWO), apart = uid(pm, APART);
    System.out.println("identité : un " + one + ", deux " + two + ", à part " + (apart == one ? "la même" : "une autre")
        + ", ce processus " + android.os.Process.myUid());
    System.out.println("identité : paquets " + java.util.Arrays.toString((String[]) Reflect.call(pm, "getPackagesForUid", one))
        + ", nom " + Reflect.call(pm, "getNameForUid", one) + ", à part "
        + java.util.Arrays.toString((String[]) Reflect.call(pm, "getPackagesForUid", apart)) + ", nom " + Reflect.call(pm, "getNameForUid", apart));
    android.content.pm.IPackageManager service = android.app.ActivityThread.getPackageManager();
    System.out.println("identité : uid de " + BASE + " " + service.getUidForSharedUser(BASE) + ", d'une identité inconnue "
        + service.getUidForSharedUser(BASE + ".absente") + ", noms "
        + java.util.Arrays.toString(service.getNamesForUids(new int[] {one, apart, 9999999})));
    // What one of them holds, they all hold.
    String permission = "android.permission.INSTALL_PACKAGES";
    System.out.println("identité : INSTALL_PACKAGES, un " + Reflect.call(pm, "checkPermission", permission, ONE) + ", deux "
        + Reflect.call(pm, "checkPermission", permission, TWO) + ", à part " + Reflect.call(pm, "checkPermission", permission, APART));
  }

  private static int uid(Object pm, String name) throws Exception {
    return (Integer) pm.getClass().getMethod("getPackageUid", String.class, int.class).invoke(pm, name, 0);
  }

  private static void data(Object app) throws Exception {
    int pid = android.os.Process.myPid();
    Object two = note(app, TWO + ".notes", "write", TWO, "deux chez deux");
    System.out.println("identité : " + text(two) + ", dans un autre processus : " + (number(two, "pid") != pid) + ", uid "
        + number(two, "uid"));
    // This process began before « two » was installed.
    System.out.println("identité : un lit chez deux : " + text(note(app, ONE + ".notes", "read", TWO, null)));
    System.out.println("identité : un écrit chez deux : " + text(note(app, ONE + ".notes", "write", TWO, "un chez deux")));
    System.out.println("identité : deux relit : " + text(note(app, TWO + ".notes", "read", TWO, null)));
    System.out.println("identité : deux écrit chez un : " + text(note(app, TWO + ".notes", "write", ONE, "deux chez un")));
    System.out.println("identité : un relit : " + text(note(app, ONE + ".notes", "read", ONE, null)));
    Object a = note(app, ONE + ".together", "read", TWO, null), b = note(app, TWO + ".together", "read", ONE, null);
    System.out.println("identité : même nom de processus, " + text(a) + ", " + text(b) + ", le même processus : "
        + (number(a, "pid") == number(b, "pid")));
    System.out.println("identité : à part lit chez un : " + text(note(app, APART + ".notes", "read", ONE, null)) + ", écrit : "
        + text(note(app, APART + ".notes", "write", ONE, "à part chez un")) + ", lit chez deux : "
        + text(note(app, APART + ".notes", "read", TWO, null)) + ", écrit chez lui : "
        + text(note(app, APART + ".notes", "write", APART, "à part chez lui")));
    System.out.println("identité : un relit : " + text(note(app, ONE + ".notes", "read", ONE, null)) + ", lit chez à part : "
        + text(note(app, ONE + ".notes", "read", APART, null)));
  }

  /** The locks of a database are its file's, not a package's: one writes in two's, which has to wait to write there too. */
  private static void database(Object app) throws Exception {
    Object context = Reflect.call(app, "createPackageContext", TWO, 0);
    Object db = Class.forName("android.content.Context").getMethod("openOrCreateDatabase", String.class, int.class,
        Class.forName("android.database.sqlite.SQLiteDatabase$CursorFactory")).invoke(context, "notes.db", 0, null);
    Reflect.call(db, "execSQL", "CREATE TABLE note (x)");
    Reflect.call(db, "beginTransaction");
    Reflect.call(db, "execSQL", "INSERT INTO note VALUES (1)");
    String during = text(note(app, TWO + ".notes", "insert", TWO, null));
    Reflect.call(db, "setTransactionSuccessful");
    Reflect.call(db, "endTransaction");
    String after = text(note(app, TWO + ".notes", "insert", TWO, null));
    Object count = Class.forName("android.database.DatabaseUtils").getMethod("queryNumEntries", db.getClass(), String.class)
        .invoke(null, db, "note");
    Reflect.call(db, "close");
    System.out.println("identité : base de deux, un y écrit, deux pendant ce temps : " + during + ", puis : ligne " + after + " sur " + count);
  }

  /** The volumes are the device's, not a package's: the sound of another package is known to system_server, and follows them. */
  private static void sound(Object app) throws Exception {
    Object audio = Reflect.call(app, "getSystemService", "audio");
    boolean before = (Boolean) Reflect.call(audio, "isMusicActive");
    String started = text(note(app, APART + ".notes", "tone", APART, null));
    boolean active = false;
    for (int i = 0; i < 100 && !active; i++) {
      Thread.sleep(100);
      active = (Boolean) Reflect.call(audio, "isMusicActive");
    }
    System.out.println("identité : musique jouée par à part, avant " + before + ", commencée " + started + ", entendue par l'appareil "
        + active);
  }

  private static Object note(Object app, String authority, String method, String packageName, String note) throws Exception {
    Class<?> bundle = Class.forName("android.os.Bundle");
    Object extras = Reflect.newInstance(bundle);
    if (note != null) Reflect.call(extras, "putString", "note", note);
    Object resolver = Reflect.call(app, "getContentResolver");
    return resolver.getClass().getMethod("call", android.net.Uri.class, String.class, String.class, bundle)
        .invoke(resolver, android.net.Uri.parse("content://" + authority), method, packageName, extras);
  }

  private static String text(Object bundle) {
    return (String) Reflect.call(bundle, "getString", "note");
  }

  private static int number(Object bundle, String key) {
    return (Integer) Reflect.call(bundle, "getInt", key);
  }
}
