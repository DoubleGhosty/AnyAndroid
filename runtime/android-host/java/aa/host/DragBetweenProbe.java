package aa.host;

import android.content.Context;
import java.io.InputStream;
import java.lang.reflect.Proxy;
import java.util.Map;
import java.util.function.Function;

/**
 * A file dragged from an application to another (e2e process-drag-between): in Contacts, a long press drags one of its
 * own files, not exported, then Contacts goes to the back; platform-demo, which was behind, gets the drop and the
 * permission to read that file alone, until it gives it back. Run in platform-demo (ProcessLauncher --probe).
 */
public final class DragBetweenProbe {
  private static final String CONTACTS = "com.android.contacts", FILES = "content://com.android.contacts.files/my_cache/";
  private static final int SOURCE = 0xFF1565C0, TARGET = 0xFF2E7D32;
  private static final int DRAG_FLAGS = 1 << 8 | 1;  // View.DRAG_FLAG_GLOBAL, DRAG_FLAG_GLOBAL_URI_READ
  private static final String[] ACTIONS = {"", "STARTED", "LOCATION", "DROP", "ENDED", "ENTERED", "EXITED"};

  private DragBetweenProbe() {}

  private static void say(String line) {
    System.out.println("glisser : " + line);
  }

  private static Object uri(String name) {
    return Reflect.callStatic(Reflect.type("android.net.Uri"), "parse", FILES + name);
  }

  private static String read(Object context, String name) {
    try (InputStream in = (InputStream) Reflect.call(Reflect.call(context, "getContentResolver"), "openInputStream", uri(name))) {
      byte[] b = new byte[64];
      return "« " + new String(b, 0, in.read(b), "UTF-8") + " »";
    } catch (Throwable t) {
      while (!(t instanceof SecurityException) && t.getCause() != null) t = t.getCause();
      return t.getClass().getSimpleName();
    }
  }

  /** The activity of this process that is in front; null without one. */
  private static Object activityInFront() {
    Object thread = Reflect.callStatic(Reflect.type("android.app.ActivityThread"), "currentActivityThread");
    for (Object record : ((Map<?, ?>) Reflect.get(thread, "mActivities")).values()) {
      if (!(Boolean) Reflect.get(record, "paused")) return Reflect.get(record, "activity");
    }
    return null;
  }

  /** One view over the whole activity, that answers this to its listener. */
  private static Object show(Object activity, int color, String setter, String listener, Function<Object[], Object> called)
      throws Exception {
    Object view = Class.forName("android.view.View").getConstructor(Context.class).newInstance(activity);
    Reflect.call(view, "setBackgroundColor", color);
    Class<?> type = Class.forName(listener);
    view.getClass().getMethod(setter, type).invoke(view, Proxy.newProxyInstance(DragBetweenProbe.class.getClassLoader(),
        new Class<?>[] {type}, (p, m, a) -> m.getName().endsWith("HapticFeedback") ? true : called.apply(a)));
    Class<?> params = Class.forName("android.view.ViewGroup$LayoutParams");
    activity.getClass().getMethod("addContentView", Class.forName("android.view.View"), params)
        .invoke(activity, view, params.getConstructor(int.class, int.class).newInstance(-1, -1));
    return view;
  }

  private static int lastAction;

  public static Object run(Object app) throws Exception {
    Object activity = activityInFront();
    show(activity, TARGET, "setOnDragListener", "android.view.View$OnDragListener", a -> {
      int action = (Integer) Reflect.call(a[1], "getAction");
      if (action != lastAction) say(ACTIONS[action] + ", état local " + Reflect.call(a[1], "getLocalState"));
      lastAction = action;
      if (action == 3) {
        Object item = Reflect.call(Reflect.call(a[1], "getClipData"), "getItemAt", 0);
        say("reçu : " + Reflect.call(item, "getUri") + ", sans permission : " + read(app, "photo.png"));
        Object permissions = Reflect.call(activity, "requestDragAndDropPermissions", a[1]);
        say("avec : " + read(app, "photo.png") + ", un autre fichier : " + read(app, "autre.png"));
        Reflect.call(permissions, "release");
        say("rendue : " + read(app, "photo.png"));
      }
      return true;
    });
    new Thread(() -> {
      try {
        Object intent = Reflect.call(Reflect.call(app, "getPackageManager"), "getLaunchIntentForPackage", CONTACTS);
        Reflect.call(activity, "startActivity", intent);
        for (int i = 0; i < 300 && Reflect.callStatic(android.os.ServiceManager.class, "checkService", "aa.debug:" + CONTACTS) == null; i++) {
          Thread.sleep(100);
        }
        for (int i = 0; i < 300 && !ProcessDebug.runProbe(CONTACTS, Source.class.getName()); i++) Thread.sleep(100);
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
    }, "probe").start();
    return Boolean.FALSE;  // the input script goes on, and ends the run
  }

  /** In Contacts' process; asked again until its activity is in front. */
  public static final class Source {
    private Source() {}

    public static Object run(Object app) throws Exception {
      Object activity = activityInFront();
      if (activity == null) return Boolean.TRUE;
      for (String name : new String[] {"photo.png", "autre.png"}) {
        try (java.io.OutputStream out = (java.io.OutputStream) Reflect.call(Reflect.call(app, "getContentResolver"), "openOutputStream",
            uri(name))) {
          out.write(("contenu de " + name).getBytes("UTF-8"));
        }
      }
      Class<?> builder = Class.forName("android.view.View$DragShadowBuilder"), clip = Class.forName("android.content.ClipData");
      // What follows the mouse is small: the colour of the other application is seen beside it.
      Object shadow = Class.forName("android.view.View").getConstructor(Context.class).newInstance(activity);
      Reflect.call(shadow, "setBackgroundColor", 0xFFC62828);
      Reflect.call(shadow, "layout", 0, 0, 60, 60);
      Object data = Reflect.callStatic(clip, "newUri", Reflect.call(app, "getContentResolver"), "photo", uri("photo.png"));
      show(activity, SOURCE, "setOnLongClickListener", "android.view.View$OnLongClickListener", a -> {
        try {
          say("départ de " + Reflect.call(activity, "getPackageName") + " : " + a[0].getClass()
              .getMethod("startDragAndDrop", clip, builder, Object.class, int.class)
              .invoke(a[0], data, builder.getConstructor(Class.forName("android.view.View")).newInstance(shadow), "à moi", DRAG_FLAGS));
          Reflect.call(activity, "moveTaskToBack", true);
        } catch (Exception e) {
          e.printStackTrace(System.out);
        }
        return true;
      });
      return Boolean.FALSE;
    }
  }
}
