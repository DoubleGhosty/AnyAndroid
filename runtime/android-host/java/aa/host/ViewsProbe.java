package aa.host;

import android.view.View;
import android.view.ViewGroup;
import java.util.List;

/**
 * For any application, by hand: the views of its windows eight seconds after it comes to the foreground, one per line, as `adb
 * shell uiautomator dump` gives them (class, id, place on the screen, text, description, what it lacks to be seen).
 */
public final class ViewsProbe {
  private ViewsProbe() {}

  public static Object run(Object app) {
    Object main = Reflect.newInstance(Reflect.type("android.os.Handler"), Reflect.callStatic(Reflect.type("android.os.Looper"), "getMainLooper"));
    Reflect.call(main, "postDelayed", (Runnable) ViewsProbe::dump, 8000L);
    return Boolean.FALSE;
  }

  private static void dump() {
    Object windows = Reflect.callStatic(Reflect.type("android.view.WindowManagerGlobal"), "getInstance");
    for (Object root : (List<?>) Reflect.get(windows, "mViews")) dump((View) root, 0);
  }

  private static void dump(View v, int depth) {
    StringBuilder line = new StringBuilder("vue : ");
    for (int i = 0; i < depth; i++) line.append("  ");
    String name = v.getClass().getName();
    line.append(name.substring(name.lastIndexOf('.') + 1));
    int id = (Integer) Reflect.call(v, "getId");
    if (id != -1) line.append(" #").append(name(v, id));
    int[] at = new int[2];
    Reflect.call(v, "getLocationOnScreen", (Object) at);
    int width = (Integer) Reflect.call(v, "getWidth"), height = (Integer) Reflect.call(v, "getHeight");
    line.append(' ').append(at[0]).append(',').append(at[1]).append(' ').append(width).append('x').append(height);
    if (Reflect.type("android.widget.TextView").isInstance(v)) line.append(" « ").append(Reflect.call(v, "getText")).append(" »");
    Object description = Reflect.call(v, "getContentDescription");
    if (description != null) line.append(" (").append(description).append(')');
    int visibility = (Integer) Reflect.call(v, "getVisibility");
    if (visibility != 0) line.append(visibility == 4 ? " invisible" : " absente");
    if (!(Boolean) Reflect.call(v, "isEnabled")) line.append(" inactive");
    System.out.println(line);
    if (!(v instanceof ViewGroup)) return;
    int count = (Integer) Reflect.call(v, "getChildCount");
    for (int i = 0; i < count; i++) dump((View) Reflect.call(v, "getChildAt", i), depth + 1);
  }

  private static String name(View v, int id) {
    try {
      return (String) Reflect.call(Reflect.call(v, "getResources"), "getResourceEntryName", id);
    } catch (RuntimeException e) {  // made by the application as it runs
      return Integer.toString(id);
    }
  }
}
