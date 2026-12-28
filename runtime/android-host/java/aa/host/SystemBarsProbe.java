package aa.host;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Proxy;
import java.util.function.BiFunction;

/**
 * An application that hides the system bars, then shows them again (e2e process-system-bars), run in the process of
 * platform-demo (ProcessLauncher --probe) on a device that has them (/data/system/system_bars): its activity becomes a
 * plain green view that a tap acts on. The insets its views get, the bars it controls and what it may not do are printed;
 * the test looks at the pixels of the screen. The taps: hide, open a dialog, close it, show, hide the navigation bar.
 */
public final class SystemBarsProbe {
  private SystemBarsProbe() {}

  private static void say(String line) {
    System.out.println("barres : " + line);
  }

  private static Throwable cause(Throwable t) {
    while (t instanceof InvocationTargetException && t.getCause() != null) t = t.getCause();
    return t;
  }

  private static Object listener(String type, BiFunction<String, Object[], Object> called) throws Exception {
    return Proxy.newProxyInstance(SystemBarsProbe.class.getClassLoader(), new Class<?>[] {Class.forName(type)}, (p, m, a) -> {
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

  private static int type(String name) {
    return (Integer) Reflect.callStatic(Reflect.type("android.view.WindowInsets$Type"), name);
  }

  private static String bars(Object insets) {
    Object status = Reflect.call(insets, "getInsets", type("statusBars"));
    Object navigation = Reflect.call(insets, "getInsets", type("navigationBars"));
    Object whatever = Reflect.call(insets, "getInsetsIgnoringVisibility", type("systemBars"));
    return "état " + Reflect.get(status, "top") + " " + Reflect.call(insets, "isVisible", type("statusBars")) + ", navigation "
        + Reflect.get(navigation, "bottom") + " " + Reflect.call(insets, "isVisible", type("navigationBars")) + ", en tout "
        + Reflect.get(whatever, "top") + "+" + Reflect.get(whatever, "bottom");
  }

  private static String last = "";

  public static Object run(Object app) throws Exception {
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object activity = Reflect.get(record, "activity");
    Object window = Reflect.call(activity, "getWindow");
    Object actionBar = Reflect.call(activity, "getActionBar");
    if (actionBar != null) Reflect.call(actionBar, "hide");
    Object view = Class.forName("android.view.View").getConstructor(Context.class).newInstance(activity);
    Reflect.call(view, "setBackgroundColor", 0xFF2E7D32);
    Reflect.call(activity, "setContentView", view);
    Object controller = Reflect.call(window, "getInsetsController");

    // Each different state the views get.
    Object decor = Reflect.call(window, "getDecorView");
    Reflect.call(decor, "setOnApplyWindowInsetsListener", listener("android.view.View$OnApplyWindowInsetsListener", (m, a) -> {
      String now = bars(a[1]);
      if (!now.equals(last)) say(now);
      last = now;
      return Reflect.call(a[0], "onApplyWindowInsets", a[1]);
    }));
    Reflect.call(controller, "addOnControllableInsetsChangedListener",
        listener("android.view.WindowInsetsController$OnControllableInsetsChangedListener", (m, a) -> {
          int types = (Integer) a[1];
          say("contrôle : état " + ((types & type("statusBars")) != 0) + ", navigation " + ((types & type("navigationBars")) != 0));
          return null;
        }));
    Reflect.call(decor, "requestApplyInsets");

    java.util.ArrayList<Object> excluded = new java.util.ArrayList<>();
    excluded.add(new android.graphics.Rect(0, 500, 100, 700));
    Reflect.call(view, "setSystemGestureExclusionRects", excluded);
    Reflect.call(view, "requestRectangleOnScreen", new android.graphics.Rect(0, 0, 10, 10));
    java.util.concurrent.Executor direct = Runnable::run;
    Object capture = listener("android.app.Activity$ScreenCaptureCallback", (m, a) -> null);
    try {
      Reflect.call(activity, "registerScreenCaptureCallback", direct, capture);
      say("captures d'écran : suivies");
    } catch (Throwable t) {
      say("captures d'écran : refusé (" + cause(t).getMessage().replaceAll("pid=\\d+, uid=\\d+", "pid, uid") + ")");
    }

    // The keyboard's requests are followed by the tracker. Waiting until none is pending is for the tests' permission: its
    // refusal does not come back (IImeTracker is oneway), the wait just ends.
    Object keyboard = Reflect.call(activity, "getSystemService", "input_method");
    Object tracker = Reflect.callStatic(Reflect.type("android.view.inputmethod.IInputMethodManagerGlobalInvoker"), "getImeTrackerService");
    Reflect.call(keyboard, "hideSoftInputFromWindow", Reflect.call(decor, "getWindowToken"), 0);
    try {
      Reflect.call(keyboard, "waitUntilNoPendingRequests", 500L);
      say("clavier : suivi " + (tracker != null) + ", attente acceptée");
    } catch (Throwable t) {
      Throwable c = t;
      while (c.getCause() != null) c = c.getCause();
      say("clavier : suivi " + (tracker != null) + ", attente refusée (" + c.getClass().getSimpleName() + ")");
    }

    Handler main = new Handler(Looper.getMainLooper());
    int[] taps = {0};
    Object click = listener("android.view.View$OnClickListener", (m, a) -> {
      switch (++taps[0]) {
        case 1:
          say("masquer la barre d'état");
          Reflect.call(controller, "hide", type("statusBars"));
          break;
        case 2:
          Object dialog = Reflect.newInstance(Reflect.type("android.app.Dialog"), activity);
          Object text = Reflect.newInstance(Reflect.type("android.widget.TextView"), activity);
          Reflect.call(text, "setText", "Dialogue");
          Reflect.call(dialog, "setContentView", text);
          Reflect.call(dialog, "show");
          main.postDelayed(() -> {
            say("sous un dialogue : " + bars(Reflect.call(decor, "getRootWindowInsets")));
            Reflect.call(dialog, "dismiss");
          }, 500);
          break;
        case 3:
          say("montrer la barre d'état");
          Reflect.call(controller, "show", type("statusBars"));
          break;
        default:
          say("masquer la navigation");
          Reflect.call(controller, "hide", type("navigationBars"));
      }
      return null;
    });
    Reflect.call(view, "setOnClickListener", click);
    return Boolean.FALSE;
  }
}
