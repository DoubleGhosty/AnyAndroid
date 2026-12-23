package aa.host;

import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * The clipboard as an application uses it (e2e process-clipboard), run in the process of
 * platform-demo once its activity is in the foreground (ProcessLauncher --probe): the public
 * ClipboardManager of the real framework over the "clipboard" service (ClipboardService).
 * A listener is added, a text clip is set and read back (hasPrimaryClip, hasText, getText, its
 * description), a clip without item is refused, the system-only methods and a package that is
 * not the caller's are refused, the clip is cleared; the listener is called for the change and
 * the clearing (on the main Looper, as ClipboardManager posts it), then no more once removed.
 * One line per check.
 */
public final class ClipboardProbe {
  private ClipboardProbe() {}

  private static final String LISTENER = "android.content.ClipboardManager$OnPrimaryClipChangedListener";

  private interface Check {
    String run() throws Throwable;
  }

  private interface Action {
    void run() throws Throwable;
  }

  private static void check(String what, Check c) {
    String result;
    try {
      result = c.run();
    } catch (Throwable t) {
      result = failure(t);
    }
    System.out.println("presse-papiers : " + what + " : " + result);
  }

  private static String failure(Throwable t) {
    while (t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null) t = t.getCause();
    return "échec : " + t.getClass().getName() + (t.getMessage() == null ? "" : " (" + t.getMessage() + ")");
  }

  /** The exception a call throws, as "Class (message)", or "aucune". */
  private static String thrown(Action c) {
    try {
      c.run();
      return "aucune";
    } catch (Throwable t) {
      while (t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null) t = t.getCause();
      return t.getClass().getSimpleName() + " (" + t.getMessage() + ")";
    }
  }

  private static Object call(Object target, String name, Class<?>[] types, Object... args) throws Exception {
    Method m = target.getClass().getMethod(name, types);
    m.setAccessible(true);
    return m.invoke(target, args);
  }

  private static Object call(Object target, String name) throws Exception {
    return call(target, name, new Class<?>[0]);
  }

  private static Class<?> type(String name) throws ClassNotFoundException {
    return Class.forName(name);
  }

  public static Object run(Object app) throws Exception {
    Object cm = call(app, "getSystemService", new Class<?>[] {String.class}, "clipboard");
    Class<?> clipData = type("android.content.ClipData");
    Class<?> listenerType = type(LISTENER);
    AtomicInteger calls = new AtomicInteger();
    CountDownLatch twoCalls = new CountDownLatch(2);
    boolean[] onMain = {true};
    Object listener = Proxy.newProxyInstance(listenerType.getClassLoader(), new Class<?>[] {listenerType}, (proxy, m, args) -> {
      if (m.getName().equals("onPrimaryClipChanged")) {
        calls.incrementAndGet();
        if (android.os.Looper.myLooper() != android.os.Looper.getMainLooper()) onMain[0] = false;
        twoCalls.countDown();
        return null;
      }
      if (m.getName().equals("hashCode")) return System.identityHashCode(proxy);
      if (m.getName().equals("equals")) return proxy == args[0];
      return "ClipboardProbe.listener";
    });
    Class<?>[] listenerArg = {listenerType};

    check("gestionnaire", () -> cm.getClass().getName());
    check("écouteur ajouté", () -> {
      call(cm, "addPrimaryClipChangedListener", listenerArg, listener);
      return "oui";
    });
    check("au départ", () -> "hasPrimaryClip " + call(cm, "hasPrimaryClip") + ", getPrimaryClip " + call(cm, "getPrimaryClip"));
    check("copie", () -> {
      Object clip = clipData.getMethod("newPlainText", CharSequence.class, CharSequence.class)
          .invoke(null, "étiquette", "Bonjour du presse-papiers");
      call(cm, "setPrimaryClip", new Class<?>[] {clipData}, clip);
      return "hasPrimaryClip " + call(cm, "hasPrimaryClip") + ", hasText " + call(cm, "hasText");
    });
    check("collage", () -> {
      Object clip = call(cm, "getPrimaryClip");
      Object item = call(clip, "getItemAt", new Class<?>[] {int.class}, 0);
      return "« " + call(item, "getText") + " », " + call(clip, "getItemCount") + " élément";
    });
    check("description", () -> {
      Object d = call(cm, "getPrimaryClipDescription");
      long stamp = (Long) call(d, "getTimestamp");
      return "étiquette « " + call(d, "getLabel") + " », type " + call(d, "getMimeType", new Class<?>[] {int.class}, 0)
          + ", text/* " + call(d, "hasMimeType", new Class<?>[] {String.class}, "text/*")
          + ", horodatée " + (stamp > 0 && Math.abs(System.currentTimeMillis() - stamp) < 60000);
    });
    check("clip sans élément refusé", () -> thrown(() -> {
      Class<?> desc = type("android.content.ClipDescription");
      Object d = desc.getConstructor(CharSequence.class, String[].class).newInstance("vide", new String[] {"text/plain"});
      Object empty = clipData.getConstructor(desc, ArrayList.class).newInstance(d, new ArrayList<>());
      call(cm, "setPrimaryClip", new Class<?>[] {clipData}, empty);
    }));
    check("source (SET_CLIP_SOURCE)", () -> thrown(() -> call(cm, "getPrimaryClipSource")));
    check("notifications d'accès (MANAGE_CLIPBOARD_ACCESS_NOTIFICATION)",
        () -> thrown(() -> call(cm, "areClipboardAccessNotificationsEnabled")));
    check("paquet d'autrui", () -> thrown(() -> {
      Object binder = type("android.os.ServiceManager").getMethod("getService", String.class).invoke(null, "clipboard");
      Object service = type("android.content.IClipboard$Stub").getMethod("asInterface", type("android.os.IBinder")).invoke(null, binder);
      Method get = type("android.content.IClipboard").getMethod("getPrimaryClip", String.class, String.class, int.class, int.class);
      get.invoke(service, "android", null, 0, 0);
    }));
    check("effacement", () -> {
      call(cm, "clearPrimaryClip");
      return "hasPrimaryClip " + call(cm, "hasPrimaryClip") + ", hasText " + call(cm, "hasText")
          + ", getPrimaryClip " + call(cm, "getPrimaryClip");
    });

    // The listener's calls come on the main Looper (ClipboardManager's handler): it must be free.
    Thread waiter = new Thread(() -> {
      try {
        boolean both = twoCalls.await(10, TimeUnit.SECONDS);
        System.out.println("presse-papiers : écouteur : " + calls.get() + " appels (copie et effacement)"
            + (both ? "" : ", attente dépassée") + ", sur le fil principal " + onMain[0]);
        call(cm, "removePrimaryClipChangedListener", listenerArg, listener);
        Object clip = clipData.getMethod("newPlainText", CharSequence.class, CharSequence.class).invoke(null, "x", "encore");
        call(cm, "setPrimaryClip", new Class<?>[] {clipData}, clip);
        Thread.sleep(1000);
        System.out.println("presse-papiers : écouteur retiré : " + calls.get() + " appels après une nouvelle copie");
      } catch (Throwable t) {
        System.out.println("presse-papiers : écouteur : " + failure(t));
      }
      ProcessLauncher.endFromProbe();
    }, "ClipboardProbe");
    waiter.start();
    return Boolean.FALSE;
  }
}
