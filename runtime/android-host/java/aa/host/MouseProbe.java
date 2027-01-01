package aa.host;

import android.content.Context;
import java.lang.reflect.Proxy;
import java.util.Locale;
import java.util.function.BiFunction;

/**
 * The PC's mouse and two fingers over a view and a text field (e2e process-mouse), run in the process of platform-demo
 * (ProcessLauncher --probe): the devices the application sees, each event of the view with its buttons, tool and source,
 * the context click of the right button, and the scale that Android's ScaleGestureDetector finds in the pinches.
 */
public final class MouseProbe {
  private static final String[] ACTIONS = {"DOWN", "UP", "MOVE", "CANCEL", "OUTSIDE", "POINTER_DOWN", "POINTER_UP",
      "HOVER_MOVE", "SCROLL", "HOVER_ENTER", "HOVER_EXIT", "BUTTON_PRESS", "BUTTON_RELEASE"};

  private static double scale = 1;

  private MouseProbe() {}

  private static void say(String line) {
    System.out.println("souris : " + line);
  }

  private static Object listener(String type, BiFunction<String, Object[], Object> called) throws Exception {
    return Proxy.newProxyInstance(MouseProbe.class.getClassLoader(), new Class<?>[] {Class.forName(type)}, (p, m, a) -> {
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

  private static int number(Object event, String getter) {
    return ((Number) Reflect.call(event, getter)).intValue();
  }

  private static void event(Object event) {
    int action = number(event, "getActionMasked");
    int fingers = number(event, "getPointerCount");
    // How many moves of two fingers reach the view depends on the frames: their detector says where they went.
    if (action == 2 && fingers > 1) return;
    StringBuilder line = new StringBuilder(ACTIONS[action]);
    if (fingers > 1) line.append(" (").append(number(event, "getActionIndex")).append(')');
    for (int i = 0; i < fingers; i++) {
      line.append(i == 0 ? " en " : " et ").append(((Number) Reflect.call(event, "getX", i)).intValue()).append(',')
          .append(((Number) Reflect.call(event, "getY", i)).intValue());
    }
    line.append(", boutons ").append(number(event, "getButtonState"));
    if (action > 10) line.append(" (").append(number(event, "getActionButton")).append(')');
    if (action == 8) {  // AXIS_VSCROLL, AXIS_HSCROLL
      line.append(", molette ").append(Reflect.call(event, "getAxisValue", 9)).append(" et ")
          .append(Reflect.call(event, "getAxisValue", 10));
    }
    Object device = Reflect.call(event, "getDevice");
    line.append(", outil ").append(Reflect.call(event, "getToolType", 0)).append(", source 0x")
        .append(Integer.toHexString(number(event, "getSource"))).append(", appareil ")
        .append(device == null ? "aucun" : Reflect.call(device, "getName")).append(", classe ")
        .append(Reflect.call(event, "getClassification"));
    say(line.toString());
  }

  private static void devices() {
    Class<?> type = Reflect.type("android.view.InputDevice");
    for (int id : (int[]) Reflect.callStatic(type, "getDeviceIds")) {
      Object device = Reflect.callStatic(type, "getDevice", id);
      say("appareil " + id + " : " + Reflect.call(device, "getName") + ", sources 0x"
          + Integer.toHexString(number(device, "getSources")) + ", axes " + ((java.util.List<?>) Reflect.call(device, "getMotionRanges")).size());
    }
  }

  public static Object run(Object app) throws Exception {
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object activity = Reflect.get(record, "activity");
    devices();

    Class<?> viewType = Class.forName("android.view.View");
    Object zone = viewType.getConstructor(Context.class).newInstance(activity);
    Reflect.call(zone, "setBackgroundColor", 0xFF1565C0);
    Class<?> icon = Class.forName("android.view.PointerIcon");
    viewType.getMethod("setPointerIcon", icon)
        .invoke(zone, icon.getMethod("getSystemIcon", Context.class, int.class).invoke(null, activity, 1002));  // TYPE_HAND
    Object pinch = Class.forName("android.view.ScaleGestureDetector")
        .getConstructor(Context.class, Class.forName("android.view.ScaleGestureDetector$OnScaleGestureListener"))
        .newInstance(activity, listener("android.view.ScaleGestureDetector$OnScaleGestureListener", (name, a) -> {
          if (name.equals("onScaleBegin")) scale = 1;
          if (name.equals("onScale")) scale *= ((Number) Reflect.call(a[0], "getScaleFactor")).doubleValue();
          if (name.equals("onScaleEnd")) say("échelle " + String.format(Locale.ROOT, "%.1f", scale));
          return name.equals("onScaleEnd") ? null : Boolean.TRUE;
        }));
    listen(zone, "setOnTouchListener", "android.view.View$OnTouchListener", (name, a) -> {
      event(a[1]);
      Reflect.call(pinch, "onTouchEvent", a[1]);
      return true;
    });
    listen(zone, "setOnHoverListener", "android.view.View$OnHoverListener", (name, a) -> {
      event(a[1]);
      return true;
    });
    listen(zone, "setOnGenericMotionListener", "android.view.View$OnGenericMotionListener", (name, a) -> {
      event(a[1]);
      return false;
    });
    listen(zone, "setOnContextClickListener", "android.view.View$OnContextClickListener", (name, a) -> {
      say("clic contextuel");
      return true;
    });
    Object field = Class.forName("android.widget.EditText").getConstructor(Context.class).newInstance(activity);
    Reflect.call(field, "setBackgroundColor", 0xFF2E7D32);

    Object column = Class.forName("android.widget.LinearLayout").getConstructor(Context.class).newInstance(activity);
    Reflect.call(column, "setOrientation", 1);  // VERTICAL
    Class<?> params = Class.forName("android.widget.LinearLayout$LayoutParams");
    java.lang.reflect.Method add = Class.forName("android.view.ViewGroup")
        .getMethod("addView", viewType, Class.forName("android.view.ViewGroup$LayoutParams"));
    for (Object view : new Object[] {zone, field}) {
      add.invoke(column, view, params.getConstructor(int.class, int.class, float.class).newInstance(-1, 0, 1f));
    }
    activity.getClass().getMethod("setContentView", viewType).invoke(activity, column);
    return Boolean.FALSE;  // the input script goes on, and ends the run
  }
}
