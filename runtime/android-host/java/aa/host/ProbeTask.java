package aa.host;

import android.content.Context;
import android.content.Intent;

/** The application of a probe behind the home screen and in front again, as its user would send it. */
final class ProbeTask {
  private ProbeTask() {}

  /** Activity.moveTaskToBack of its activity, on the main thread. */
  static void toBack() throws Exception {
    Object thread = Reflect.callStatic(Reflect.type("android.app.ActivityThread"), "currentActivityThread");
    Object activities = Reflect.get(thread, "mActivities");
    Object activity = Reflect.get(Reflect.call(activities, "valueAt", 0), "activity");
    onMain(() -> Reflect.call(activity, "moveTaskToBack", true));
  }

  /** What the home screen starts for its icon. */
  static void toFront(Context context) {
    String pkg = (String) Reflect.call(context, "getPackageName");
    Intent intent = (Intent) Reflect.call(Reflect.call(context, "getPackageManager"), "getLaunchIntentForPackage", pkg);
    Reflect.call(context, "startActivity", intent);
  }

  static void onMain(Runnable r) throws Exception {
    java.util.concurrent.FutureTask<Object> task = new java.util.concurrent.FutureTask<>(r, null);
    new android.os.Handler(android.os.Looper.getMainLooper()).post(task);
    task.get(20, java.util.concurrent.TimeUnit.SECONDS);
  }
}
