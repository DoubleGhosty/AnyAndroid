package aa.host;

import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * The URI permissions an application keeps (e2e process-uri-grants, then process-uri-grants-restart on
 * the same device started again), in basic-activity: Contacts gives a file of its own, not exported, that may
 * be kept for reading; the application keeps it, reads it after the restart, and lets go of it; one that
 * Contacts takes back is no longer kept either.
 */
public final class UriGrantsProbe {
  private UriGrantsProbe() {}

  private static final String PACKAGE = "com.anyandroid.samples.basic", CONTACTS = "com.android.contacts";
  private static final String FILES = "content://com.android.contacts.files/my_cache/";
  private static final int READ = 1, WRITE = 2, PERSISTABLE = 0x40, PREFIX = 0x80;

  private interface Work {
    Object run() throws Exception;
  }

  private static void say(String text) {
    System.out.println("adresses : " + text);
  }

  private static Object uri(String name) {
    return Reflect.callStatic(Reflect.type("android.net.Uri"), "parse", FILES + name);
  }

  private static String attempt(Work work) {
    try {
      Object out = work.run();
      return out == null ? "fait" : String.valueOf(out);
    } catch (Throwable t) {
      while ((t instanceof java.lang.reflect.InvocationTargetException || t.getClass() == IllegalStateException.class)
          && t.getCause() != null) {
        t = t.getCause();
      }
      return t.getClass().getSimpleName() + " (" + String.valueOf(t.getMessage()).replaceAll("(?i)\\b(pid|uid)([= ])\\d+", "$1$2N") + ")";
    }
  }

  /** Name, modes and whether it has a date, by name. */
  private static String list(Object resolver, String method) {
    List<String> out = new ArrayList<>();
    for (Object p : (List<?>) Reflect.call(resolver, method)) {
      String name = Reflect.call(p, "getUri").toString().substring(FILES.length());
      long age = System.currentTimeMillis() - (Long) Reflect.call(p, "getPersistedTime");
      out.add(name + " " + ((Boolean) Reflect.call(p, "isReadPermission") ? "r" : "-")
          + ((Boolean) Reflect.call(p, "isWritePermission") ? "w" : "-") + (age >= 0 && age < 3_600_000 ? "" : " sans date"));
    }
    java.util.Collections.sort(out);
    return out.toString();
  }

  private static String read(Object resolver, String name) {
    return attempt(() -> {
      try (InputStream in = (InputStream) Reflect.call(resolver, "openInputStream", uri(name))) {
        byte[] b = new byte[64];
        return "« " + new String(b, 0, in.read(b), "UTF-8") + " »";
      }
    });
  }

  private static void ask(Class<?> step) throws Exception {
    ProcessDebug.runProbe(CONTACTS, step.getName());
  }

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        Object resolver = Reflect.call(app, "getContentResolver");
        // Its process is there, and stays.
        Object client = Reflect.call(resolver, "acquireUnstableContentProviderClient", uri(""));
        for (int i = 0; i < 300 && Reflect.callStatic(android.os.ServiceManager.class, "checkService", "aa.debug:" + CONTACTS) == null; i++) {
          Thread.sleep(100);
        }
        if (((List<?>) Reflect.call(resolver, "getPersistedUriPermissions")).isEmpty()) keep(resolver);
        else restarted(resolver);
        Reflect.call(client, "close");
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  private static void keep(Object resolver) throws Exception {
    say("sans octroi : " + attempt(() -> Reflect.call(resolver, "takePersistableUriPermission", uri("carte"), READ)));
    ask(Give.class);
    say("au-delà de l'octroi : " + attempt(() -> Reflect.call(resolver, "takePersistableUriPermission", uri("carte"), READ | WRITE)));
    say("octroi à ne pas garder : " + attempt(() -> Reflect.call(resolver, "takePersistableUriPermission", uri("simple"), READ)));
    say("autre drapeau : " + attempt(() -> Reflect.call(resolver, "takePersistableUriPermission", uri("carte"), READ | PREFIX)));
    say("rien de gardé : " + list(resolver, "getPersistedUriPermissions"));
    for (String name : new String[] {"carte", "reprise", "dossier"}) {
      say("garder " + name + " : " + attempt(() -> Reflect.call(resolver, "takePersistableUriPermission", uri(name), READ)));
    }
    say("gardées : " + list(resolver, "getPersistedUriPermissions"));
    say("données : " + list(resolver, "getOutgoingPersistedUriPermissions"));
    say("le système seul : " + attempt(() -> Reflect.call(Reflect.callStatic(Reflect.type("android.app.UriGrantsManager"), "getService"),
        "getGrantedUriPermissions", null, 0)));
    ask(TakeBack.class);
    say("l'une reprise : " + list(resolver, "getPersistedUriPermissions"));
  }

  private static void restarted(Object resolver) throws Exception {
    say("après le redémarrage : " + list(resolver, "getPersistedUriPermissions"));
    say("carte : " + read(resolver, "carte") + ", dossier/note : " + read(resolver, "dossier/note") + ", simple : "
        + read(resolver, "simple"));
    ask(Outgoing.class);
    say("lâchée : " + attempt(() -> Reflect.call(resolver, "releasePersistableUriPermission", uri("carte"), READ)) + ", "
        + list(resolver, "getPersistedUriPermissions") + ", " + read(resolver, "carte"));
    say("une seconde fois : " + attempt(() -> Reflect.call(resolver, "releasePersistableUriPermission", uri("carte"), READ)));
  }

  // --- In Contacts' process -------------------------------------------------------------------------------

  public static final class Give {
    private Give() {}

    public static Object run(Object app) throws Exception {
      Object resolver = Reflect.call(app, "getContentResolver");
      new java.io.File((java.io.File) Reflect.call(app, "getCacheDir"), "dossier").mkdirs();
      for (String name : new String[] {"carte", "simple", "reprise", "dossier/note"}) {
        try (java.io.OutputStream out = (java.io.OutputStream) Reflect.call(resolver, "openOutputStream", uri(name))) {
          out.write(("contenu de " + name).getBytes("UTF-8"));
        }
      }
      Reflect.call(app, "grantUriPermission", PACKAGE, uri("carte"), READ | PERSISTABLE);
      Reflect.call(app, "grantUriPermission", PACKAGE, uri("reprise"), READ | PERSISTABLE);
      Reflect.call(app, "grantUriPermission", PACKAGE, uri("dossier"), READ | PERSISTABLE | PREFIX);
      Reflect.call(app, "grantUriPermission", PACKAGE, uri("simple"), READ);
      return Boolean.FALSE;
    }
  }

  public static final class TakeBack {
    private TakeBack() {}

    public static Object run(Object app) {
      Reflect.call(app, "revokeUriPermission", uri("reprise"), READ);
      return Boolean.FALSE;
    }
  }

  public static final class Outgoing {
    private Outgoing() {}

    public static Object run(Object app) {
      say("données par Contacts : " + list(Reflect.call(app, "getContentResolver"), "getOutgoingPersistedUriPermissions"));
      return Boolean.FALSE;
    }
  }
}
