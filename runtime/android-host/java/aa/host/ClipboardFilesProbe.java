package aa.host;

import android.content.Context;
import java.io.InputStream;
import java.lang.reflect.Proxy;
import java.util.function.BiFunction;

/**
 * A picture then a file copied on the PC, pasted in a text field whose application takes them (setOnReceiveContentListener,
 * as a chat does), then a picture that another application copies, which the PC gets (e2e process-clipboard-files): run in
 * the process of platform-demo (ProcessLauncher --probe). The colour of the field tells the input script where it is.
 */
public final class ClipboardFilesProbe {
  private static final String CONTACTS = "com.android.contacts";
  private static final int WAITING = 0xFF2E7D32, PICTURE = 0xFF1565C0, FILE = 0xFF6A1B9A;

  private ClipboardFilesProbe() {}

  private static void say(String line) {
    System.out.println("collage : " + line);
  }

  private static Object listener(String type, BiFunction<String, Object[], Object> called) throws Exception {
    return Proxy.newProxyInstance(ClipboardFilesProbe.class.getClassLoader(), new Class<?>[] {Class.forName(type)}, (p, m, a) -> {
      switch (m.getName()) {
        case "hashCode":
          return 1;
        case "equals":
          return p == a[0];
        case "toString":
          return type;
        default:
          return called.apply(m.getName(), a);
      }
    });
  }

  private static String open(Object resolver, Object uri, String mode) {
    try {
      Reflect.call(Reflect.call(resolver, "openFileDescriptor", uri, mode), "close");
      return "accordé";
    } catch (Throwable t) {
      while (t.getCause() != null) t = t.getCause();
      return t.getClass().getSimpleName();
    }
  }

  /** What an application learns of it: its type, its name and size (OpenableColumns), and its contents. */
  private static void describe(Object resolver, Object uri, String type) throws Exception {
    Object cursor = Reflect.call(resolver, "query", uri, null, null, null, null);
    Reflect.call(cursor, "moveToFirst");
    String name = Reflect.call(cursor, "getString", Reflect.call(cursor, "getColumnIndexOrThrow", "_display_name"))
        + ", " + Reflect.call(cursor, "getLong", Reflect.call(cursor, "getColumnIndexOrThrow", "_size")) + " octets";
    Reflect.call(cursor, "close");
    String contents;
    try (InputStream in = (InputStream) Reflect.call(resolver, "openInputStream", uri)) {
      if (type.startsWith("image/")) {
        Object bitmap = Reflect.callStatic(Reflect.type("android.graphics.BitmapFactory"), "decodeStream", in);
        contents = "image de " + Reflect.call(bitmap, "getWidth") + "x" + Reflect.call(bitmap, "getHeight") + ", premier pixel #"
            + Integer.toHexString((Integer) Reflect.call(bitmap, "getPixel", 0, 0));
      } else {
        contents = "« " + new String(in.readAllBytes(), "UTF-8").trim() + " »";
      }
    }
    say(type + " : " + name + ", " + contents + ", type du fournisseur " + Reflect.call(resolver, "getType", uri) + ", écriture "
        + open(resolver, uri, "w"));
  }

  public static Object run(Object app) throws Exception {
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object activity = Reflect.get(record, "activity");
    Object resolver = Reflect.call(activity, "getContentResolver");
    Object field = Class.forName("android.widget.EditText").getConstructor(Context.class).newInstance(activity);
    Object receiver = listener("android.view.OnReceiveContentListener", (name, a) -> {
      try {
        Object clip = Reflect.call(a[1], "getClip");
        Object description = Reflect.call(clip, "getDescription");
        int count = (Integer) Reflect.call(clip, "getItemCount");
        for (int i = 0; i < count; i++) {
          describe(resolver, Reflect.call(Reflect.call(clip, "getItemAt", i), "getUri"), (String) Reflect.call(description, "getMimeType", 0));
        }
        boolean picture = (Boolean) Reflect.call(description, "hasMimeType", "image/*");
        Reflect.call(field, "setBackgroundColor", picture ? PICTURE : FILE);
        if (!picture) new Thread(() -> anotherApplication(resolver), "probe").start();
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      return null;  // all of it is taken
    });
    field.getClass().getMethod("setOnReceiveContentListener", String[].class, Class.forName("android.view.OnReceiveContentListener"))
        .invoke(field, new String[] {"image/*", "text/plain"}, receiver);
    Reflect.call(field, "setBackgroundColor", WAITING);
    activity.getClass().getMethod("setContentView", Class.forName("android.view.View")).invoke(activity, field);
    Reflect.call(field, "requestFocus");
    return Boolean.FALSE;  // the input script goes on, and ends the run
  }

  private static void anotherApplication(Object resolver) {
    try {
      Reflect.call(resolver, "acquireUnstableContentProviderClient", Reflect.callStatic(Reflect.type("android.net.Uri"), "parse", Copy.PICTURE));
      for (int i = 0; i < 300 && Reflect.callStatic(android.os.ServiceManager.class, "checkService", "aa.debug:" + CONTACTS) == null; i++) {
        Thread.sleep(100);
      }
      ProcessDebug.runProbe(CONTACTS, Copy.class.getName());
      say("Contacts a copié une image");
    } catch (Throwable t) {
      t.printStackTrace(System.out);
    }
  }

  /** In Contacts' process: a picture of its own, 5x2, that no other application may open unless it is given. */
  public static final class Copy {
    static final String PICTURE = "content://com.android.contacts.files/my_cache/portrait.png";

    private Copy() {}

    public static Object run(Object app) throws Exception {
      Object resolver = Reflect.call(app, "getContentResolver");
      Object uri = Reflect.callStatic(Reflect.type("android.net.Uri"), "parse", PICTURE);
      Object bitmap = Reflect.callStatic(Reflect.type("android.graphics.Bitmap"), "createBitmap", 5, 2,
          Reflect.getStatic(Reflect.type("android.graphics.Bitmap$Config"), "ARGB_8888"));
      try (java.io.OutputStream out = (java.io.OutputStream) Reflect.call(resolver, "openOutputStream", uri)) {
        Reflect.call(bitmap, "compress", Reflect.getStatic(Reflect.type("android.graphics.Bitmap$CompressFormat"), "PNG"), 100, out);
      }
      Reflect.call(Reflect.call(app, "getSystemService", "clipboard"), "setPrimaryClip",
          Reflect.callStatic(Reflect.type("android.content.ClipData"), "newUri", resolver, "portrait", uri));
      return Boolean.FALSE;
    }
  }
}
