package aa.host;

import android.os.Handler;
import android.os.Looper;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Proxy;

/**
 * Window.addOnFrameMetricsAvailableListener in an application whose windows are drawn in software, as the Play Store
 * calls it on each page: a listener added is known, removed once, and unknown afterwards (e2e process-frame-metrics).
 */
public final class FrameMetricsProbe {
  private FrameMetricsProbe() {}

  private static String remove(Object window, Class<?> type, Object listener) throws Exception {
    try {
      Class.forName("android.view.Window").getMethod("removeOnFrameMetricsAvailableListener", type).invoke(window, listener);
      return "retiré";
    } catch (InvocationTargetException e) {
      return e.getCause().getClass().getSimpleName();
    }
  }

  public static Object run(Object application) throws Exception {
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object window = Reflect.call(Reflect.get(record, "activity"), "getWindow");
    Class<?> type = Class.forName("android.view.Window$OnFrameMetricsAvailableListener");
    Object listener = Proxy.newProxyInstance(FrameMetricsProbe.class.getClassLoader(), new Class<?>[] {type},
        (proxy, method, args) -> null);
    String before = remove(window, type, listener);
    Class.forName("android.view.Window").getMethod("addOnFrameMetricsAvailableListener", type, Handler.class)
        .invoke(window, listener, new Handler(Looper.getMainLooper()));
    System.out.println("mesures d'images : avant " + before + ", ajouté puis " + remove(window, type, listener)
        + ", encore " + remove(window, type, listener));
    return Boolean.TRUE;
  }
}
