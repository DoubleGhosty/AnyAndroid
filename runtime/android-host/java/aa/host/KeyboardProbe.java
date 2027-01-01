package aa.host;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import java.lang.reflect.Proxy;
import java.util.function.BiFunction;

/**
 * A text field typed in with the PC's keyboard (e2e process-keyboard), run in the process of platform-demo
 * (ProcessLauncher --probe): the keyboards the application sees, each key its field gets with the character that the
 * keyboard's map gives it, the field's text after each change, and the changes of the keyboard's layout.
 */
public final class KeyboardProbe {
  private KeyboardProbe() {}

  private static void say(String line) {
    System.out.println("clavier : " + line);
  }

  private static Object listener(String type, BiFunction<String, Object[], Object> called) throws Exception {
    return Proxy.newProxyInstance(KeyboardProbe.class.getClassLoader(), new Class<?>[] {Class.forName(type)}, (p, m, a) -> {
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

  private static String character(int unicode) {
    if (unicode == 0) return "rien";
    int accent = 0x80000000;  // KeyCharacterMap.COMBINING_ACCENT
    return (unicode & accent) != 0 ? "accent " + (char) (unicode & ~accent) : unicode < ' ' ? "U+" + unicode : "« " + (char) unicode + " »";
  }

  private static void devices() {
    Class<?> type = Reflect.type("android.view.InputDevice");
    for (int id : (int[]) Reflect.callStatic(type, "getDeviceIds")) {
      Object device = Reflect.callStatic(type, "getDevice", id);
      say("appareil " + id + " : " + Reflect.call(device, "getName") + ", sources 0x"
          + Integer.toHexString((Integer) Reflect.call(device, "getSources")) + ", type " + Reflect.call(device, "getKeyboardType")
          + ", virtuel " + Reflect.call(device, "isVirtual") + ", externe " + Reflect.call(device, "isExternal"));
    }
  }

  public static Object run(Object app) throws Exception {
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object activity = Reflect.get(record, "activity");
    Object configuration = Reflect.call(Reflect.call(activity, "getResources"), "getConfiguration");
    say("configuration : clavier " + Reflect.get(configuration, "keyboard") + ", caché " + Reflect.get(configuration, "hardKeyboardHidden"));
    devices();

    Object field = Class.forName("android.widget.EditText").getConstructor(Context.class).newInstance(activity);
    Reflect.call(field, "setBackgroundColor", 0xFF2E7D32);
    Object keys = listener("android.view.View$OnKeyListener", (name, a) -> {
      Object event = a[2];
      int action = (Integer) Reflect.call(event, "getAction"), code = (Integer) a[1];
      say((action == 0 ? "appui " : action == 1 ? "relâchement " : "action " + action + " ")
          + Reflect.callStatic(Reflect.type("android.view.KeyEvent"), "keyCodeToString", code) + ", "
          + character((Integer) Reflect.call(event, "getUnicodeChar")) + ", méta 0x"
          + Integer.toHexString((Integer) Reflect.call(event, "getMetaState")) + ", appareil " + Reflect.call(event, "getDeviceId"));
      return false;
    });
    field.getClass().getMethod("setOnKeyListener", Class.forName("android.view.View$OnKeyListener")).invoke(field, keys);
    Object text = listener("android.text.TextWatcher", (name, a) -> {
      if (name.equals("afterTextChanged")) say("texte « " + a[0] + " »");
      return null;
    });
    field.getClass().getMethod("addTextChangedListener", Class.forName("android.text.TextWatcher")).invoke(field, text);

    Object manager = Reflect.call(activity, "getSystemService", "input");
    Object changes = listener("android.hardware.input.InputManager$InputDeviceListener", (name, a) -> {
      say(name + " " + a[0]);
      devices();
      return null;
    });
    manager.getClass().getMethod("registerInputDeviceListener",
        Class.forName("android.hardware.input.InputManager$InputDeviceListener"), Handler.class)
        .invoke(manager, changes, new Handler(Looper.getMainLooper()));

    activity.getClass().getMethod("setContentView", Class.forName("android.view.View")).invoke(activity, field);
    Reflect.call(field, "requestFocus");
    return Boolean.FALSE;  // the input script goes on, and ends the run
  }
}
