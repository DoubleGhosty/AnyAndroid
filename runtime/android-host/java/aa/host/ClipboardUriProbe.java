package aa.host;

import java.io.InputStream;

/**
 * A file copied by another application (e2e process-clipboard-uri), in basic-activity: Contacts copies one of its own,
 * not exported. Only who reads the clip may read it, until something else is copied; a file that its copier may not
 * give is refused, and the clip stays as it was.
 */
public final class ClipboardUriProbe {
  private ClipboardUriProbe() {}

  private static final String CONTACTS = "com.android.contacts";
  private static final String FILES = "content://com.android.contacts.files/my_cache/";

  private interface Work {
    Object run() throws Exception;
  }

  private static void say(String text) {
    System.out.println("copie : " + text);
  }

  private static Object uri(String name) {
    return Reflect.callStatic(Reflect.type("android.net.Uri"), "parse", FILES + name);
  }

  private static String attempt(Work work) {
    try {
      return String.valueOf(work.run());
    } catch (Throwable t) {
      while ((t instanceof java.lang.reflect.InvocationTargetException || t.getClass() == IllegalStateException.class)
          && t.getCause() != null) {
        t = t.getCause();
      }
      return t.getClass().getSimpleName() + " (" + String.valueOf(t.getMessage()).replaceAll("(?i)\\b(pid|uid)([= ])\\d+", "$1$2N") + ")";
    }
  }

  private static String read(Object app, String name) {
    return attempt(() -> {
      try (InputStream in = (InputStream) Reflect.call(Reflect.call(app, "getContentResolver"), "openInputStream", uri(name))) {
        byte[] b = new byte[64];
        return "« " + new String(b, 0, in.read(b), "UTF-8") + " »";
      }
    });
  }

  private static void copy(Object app, String name) {
    Object clip = Reflect.callStatic(Reflect.type("android.content.ClipData"), "newUri", Reflect.call(app, "getContentResolver"),
        "fichier", uri(name));
    Reflect.call(Reflect.call(app, "getSystemService", "clipboard"), "setPrimaryClip", clip);
  }

  private static String clip(Object app) {
    return attempt(() -> {
      Object clip = Reflect.call(Reflect.call(app, "getSystemService", "clipboard"), "getPrimaryClip");
      if (clip == null) return "rien";
      Object item = Reflect.call(clip, "getItemAt", 0);
      return Reflect.call(item, "getUri") + ", " + Reflect.call(Reflect.call(clip, "getDescription"), "getMimeType", 0);
    });
  }

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        Object client = Reflect.call(Reflect.call(app, "getContentResolver"), "acquireUnstableContentProviderClient", uri(""));
        for (int i = 0; i < 300 && Reflect.callStatic(android.os.ServiceManager.class, "checkService", "aa.debug:" + CONTACTS) == null; i++) {
          Thread.sleep(100);
        }
        ProcessDebug.runProbe(CONTACTS, Copy.class.getName());
        say("avant de lire le presse-papiers : " + read(app, "photo.png"));
        say("presse-papiers : " + clip(app));
        say("après : " + read(app, "photo.png") + ", un autre fichier : " + read(app, "autre.png"));
        say("copier un fichier d'autrui : " + attempt(() -> {
          copy(app, "autre.png");
          return "fait";
        }));
        say("ce qui a été lu peut être recopié : " + attempt(() -> {
          copy(app, "photo.png");
          return "fait";
        }) + ", " + clip(app));
        ProcessDebug.runProbe(CONTACTS, Text.class.getName());
        say("après une autre copie : " + read(app, "photo.png"));
        Reflect.call(client, "close");
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  /** In Contacts' process. */
  public static final class Copy {
    private Copy() {}

    public static Object run(Object app) throws Exception {
      for (String name : new String[] {"photo.png", "autre.png"}) {
        try (java.io.OutputStream out = (java.io.OutputStream) Reflect.call(Reflect.call(app, "getContentResolver"), "openOutputStream",
            uri(name))) {
          out.write(("contenu de " + name).getBytes("UTF-8"));
        }
      }
      copy(app, "photo.png");
      return Boolean.FALSE;
    }
  }

  /** In Contacts' process. */
  public static final class Text {
    private Text() {}

    public static Object run(Object app) {
      Reflect.call(Reflect.call(app, "getSystemService", "clipboard"), "setPrimaryClip",
          Reflect.callStatic(Reflect.type("android.content.ClipData"), "newPlainText", "texte", "un mot"));
      return Boolean.FALSE;
    }
  }
}
