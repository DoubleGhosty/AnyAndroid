package aa.host;

import android.content.Context;
import java.lang.reflect.Proxy;
import java.util.function.BiFunction;

/**
 * Drag and drop between the views of an activity (e2e process-drag), run in the process of platform-demo (ProcessLauncher
 * --probe): a view that a long press drags, one that takes what is dropped on it, and a text field, which Android's own
 * TextView makes take a text. What each listener hears is said, where the finger goes only once.
 */
public final class DragProbe {
  private static final String[] ACTIONS = {"", "STARTED", "LOCATION", "DROP", "ENDED", "ENTERED", "EXITED"};
  private static final int DRAG_FLAG_GLOBAL = 1 << 8, DRAG_FLAG_OPAQUE = 1 << 9;
  private static final int SOURCE = 0xFF1565C0, TARGET = 0xFF2E7D32, FIELD = 0xFFF9A825;

  private static int lastAction;

  private DragProbe() {}

  private static void say(String line) {
    System.out.println("glisser : " + line);
  }

  private static Object listener(String type, BiFunction<String, Object[], Object> called) throws Exception {
    return Proxy.newProxyInstance(DragProbe.class.getClassLoader(), new Class<?>[] {Class.forName(type)}, (p, m, a) -> {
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

  private static void listen(Object view, String setter, String type, BiFunction<String, Object[], Object> called)
      throws Exception {
    view.getClass().getMethod(setter, Class.forName(type)).invoke(view, listener(type, called));
  }

  private static void event(Object event) {
    int action = (Integer) Reflect.call(event, "getAction");
    boolean again = action == 2 && lastAction == 2;
    lastAction = action;
    if (again) return;
    StringBuilder line = new StringBuilder(ACTIONS[action]);
    if (action == 3) {
      line.append(" en ").append(((Number) Reflect.call(event, "getX")).intValue()).append(',')
          .append(((Number) Reflect.call(event, "getY")).intValue()).append(", « ")
          .append(Reflect.call(Reflect.call(Reflect.call(event, "getClipData"), "getItemAt", 0), "getText")).append(" »");
    }
    if (action == 1) {
      line.append(", ").append(Reflect.call(Reflect.call(event, "getClipDescription"), "getMimeType", 0)).append(", source 0x")
          .append(Integer.toHexString((Integer) Reflect.call(event, "getInputSource")));
    }
    if (action == 4) line.append(", pris ").append(Reflect.call(event, "getResult"));
    say(line.append(", état local ").append(Reflect.call(event, "getLocalState")).toString());
  }

  private static Object view(String type, Object activity, Object layout, int color) throws Exception {
    Object view = Class.forName(type).getConstructor(Context.class).newInstance(activity);
    Reflect.call(view, "setBackgroundColor", color);
    Object params = Class.forName("android.widget.LinearLayout$LayoutParams").getConstructor(int.class, int.class, float.class)
        .newInstance(-1, 0, 1f);
    layout.getClass().getMethod("addView", Class.forName("android.view.View"), Class.forName("android.view.ViewGroup$LayoutParams"))
        .invoke(layout, view, params);
    return view;
  }

  public static Object run(Object app) throws Exception {
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object activity = Reflect.get(record, "activity");
    Object layout = Class.forName("android.widget.LinearLayout").getConstructor(Context.class).newInstance(activity);
    Reflect.call(layout, "setOrientation", 1);
    Object source = view("android.view.View", activity, layout, SOURCE);
    Object target = view("android.view.View", activity, layout, TARGET);
    Object field = view("android.widget.EditText", activity, layout, FIELD);

    Class<?> builder = Class.forName("android.view.View$DragShadowBuilder");
    Class<?> clip = Class.forName("android.content.ClipData");
    int[] drags = {0};
    listen(source, "setOnLongClickListener", "android.view.View$OnLongClickListener", (name, a) -> {
      if (!name.equals("onLongClick")) return true;  // onLongClickUseDefaultHapticFeedback
      try {
        int n = ++drags[0];
        Object data = Reflect.callStatic(clip, "newPlainText", "essai", "objet " + n);
        // The first one stays in this window; its shadow is seen through. The others go to all, opaque.
        boolean started = (Boolean) source.getClass().getMethod("startDragAndDrop", clip, builder, Object.class, int.class)
            .invoke(source, data, builder.getConstructor(Class.forName("android.view.View")).newInstance(source), "n° " + n,
                n == 1 ? 0 : DRAG_FLAG_GLOBAL | DRAG_FLAG_OPAQUE);
        say("départ " + n + " : " + started);
      } catch (Exception e) {
        e.printStackTrace(System.out);
      }
      return true;
    });
    listen(source, "setOnTouchListener", "android.view.View$OnTouchListener", (name, a) -> {
      int action = (Integer) Reflect.call(a[1], "getActionMasked");
      if (action == 1 || action == 3) say(action == 3 ? "le geste est retiré à la vue" : "le geste finit dans la vue");
      return false;
    });
    listen(target, "setOnDragListener", "android.view.View$OnDragListener", (name, a) -> {
      event(a[1]);
      return true;
    });
    listen(field, "addTextChangedListener", "android.text.TextWatcher", (name, a) -> {
      if (name.equals("afterTextChanged")) say("le champ contient « " + a[0] + " »");
      return null;
    });
    activity.getClass().getMethod("setContentView", Class.forName("android.view.View")).invoke(activity, layout);
    return Boolean.FALSE;  // the input script goes on, and ends the run
  }
}
