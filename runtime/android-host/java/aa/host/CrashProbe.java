package aa.host;

import android.app.Activity;
import android.app.Application;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;

/**
 * An application that crashes (e2e process-crash*), in its own process, once its activity is in the
 * foreground (ProcessLauncher --probe). An exception nothing catches ends the process, as on a
 * phone: on a thread of its own at once, or, for an application with another activity (two-screens),
 * on the main thread once that activity is in the foreground and the first one is stopped. The
 * activity in front then leaves the history; the one below comes back in a new process. With
 * {@link OnResume}, the second activity crashes as it arrives, the first one not stopped yet: both go.
 */
public final class CrashProbe {
  private CrashProbe() {}

  public static Object run(Object target) throws Exception {
    Application app = (Application) target;
    Object info = Reflect.call(Reflect.call(app, "getPackageManager"), "getPackageInfo",
        Reflect.call(app, "getPackageName"), 1 /* GET_ACTIVITIES */);
    if (((Object[]) Reflect.get(info, "activities")).length > 1) {
      System.out.println("plantage : attendu dans l'écran suivant");
      app.registerActivityLifecycleCallbacks(new SecondScreen(1500));
    } else {
      System.out.println("plantage : exception dans un fil d'exécution");
      new Thread(() -> {
        throw new IllegalStateException("essai de plantage");
      }, "fil-fautif").start();
    }
    return Boolean.FALSE;  // the process goes on, its main Looper free
  }

  /** The second activity crashes in its onResume. */
  public static final class OnResume {
    private OnResume() {}

    public static Object run(Object target) {
      System.out.println("plantage : attendu à l'arrivée de l'écran suivant");
      ((Application) target).registerActivityLifecycleCallbacks(new SecondScreen(0));
      return Boolean.FALSE;
    }
  }

  private static final class SecondScreen implements Application.ActivityLifecycleCallbacks {
    private final long delay;

    SecondScreen(long delay) {
      this.delay = delay;
    }

    private static void crash(Activity activity) {
      throw new IllegalStateException("essai de plantage dans " + activity.getClass().getSimpleName());
    }

    @Override
    public void onActivityResumed(Activity activity) {
      if (delay == 0) crash(activity);
      new Handler(Looper.getMainLooper()).postDelayed(() -> crash(activity), delay);
    }

    @Override
    public void onActivityCreated(Activity activity, Bundle state) {}

    @Override
    public void onActivityStarted(Activity activity) {}

    @Override
    public void onActivityPaused(Activity activity) {}

    @Override
    public void onActivityStopped(Activity activity) {}

    @Override
    public void onActivitySaveInstanceState(Activity activity, Bundle state) {}

    @Override
    public void onActivityDestroyed(Activity activity) {}
  }
}
