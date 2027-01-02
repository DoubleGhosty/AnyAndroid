package aa.host;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import java.io.File;
import java.io.FileWriter;
import java.util.ArrayList;
import java.util.List;

/**
 * update-demo, the application UpdateProbe updates: it leaves a file, a notification, an alarm and a job, and says to the probe
 * which version it is, whether its process is a new one, and what it finds. It says it when its activity is created, when its
 * service is started, and when the system tells it that it was replaced.
 */
public final class UpdatingApp {
  private UpdatingApp() {}

  static final String NAME = "com.anyandroid.samples.updating";
  /** What it says, a broadcast to the installer, and the extra that has the text. */
  static final String SAYS = "aa.host.UPDATING_SAYS", TEXT = "dit";
  private static final String TRACE = "trace";

  private static boolean known;

  /** Started, and bound by the probe. */
  public static final class Work extends android.app.Service {
    @Override
    public android.os.IBinder onBind(Intent intent) {
      return new android.os.Binder();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
      say(this, "service");
      return 2;  // START_NOT_STICKY
    }
  }

  public static final class Replaced extends android.content.BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
      say(context, intent.getAction().substring("android.intent.action.".length()));
    }
  }

  public static void shown(Activity activity) {
    Thread t = new Thread(() -> {
      try {
        if (!file(activity).exists()) leave(activity);
        say(activity, "activité");
      } catch (Exception e) {
        System.out.println("mise à jour : échec " + e);
        e.printStackTrace();
      }
    }, "UpdatingApp");
    t.start();
  }

  private static void say(Context context, String where) {
    boolean first = !known;
    known = true;
    Intent intent = new Intent(SAYS);
    intent.setPackage("com.anyandroid.samples.installer");
    intent.putExtra(TEXT, where + ", code de la version " + constant(context, "Version", "CODE") + ", nom « "
        + Reflect.call(context, "getString", (Integer) Reflect.call(Reflect.call(context, "getResources"), "getIdentifier",
            "name", "string", NAME)) + " », " + (first ? "nouveau processus" : "même processus") + ", module "
        + constant(context, "Module", "NAME") + ", trouve " + String.join(", ", found(context)));
    Reflect.call(context, "sendBroadcast", intent);
  }

  /** From the application's own code, or null. */
  private static Object constant(Context context, String type, String field) {
    try {
      return Class.forName(NAME + "." + type, true, (ClassLoader) Reflect.call(context, "getClassLoader")).getField(field).get(null);
    } catch (ReflectiveOperationException e) {
      return null;
    }
  }

  private static File file(Context context) {
    return new File((File) Reflect.call(context, "getFilesDir"), TRACE);
  }

  private static Object service(Context context, String name) {
    return Reflect.call(context, "getSystemService", name);
  }

  private static List<String> found(Context context) {
    List<String> out = new ArrayList<>();
    if (file(context).exists()) out.add("un fichier");
    if ((Integer) Reflect.call(context, "checkSelfPermission", "android.permission.CAMERA") == 0) out.add("la caméra permise");
    Object notifications = service(context, "notification");
    if (((Object[]) Reflect.call(notifications, "getActiveNotifications")).length > 0) out.add("une notification");
    if (!((List<?>) Reflect.call(notifications, "getNotificationChannels")).isEmpty()) out.add("son canal");
    if (alarm(context, 0x20000000 /* FLAG_NO_CREATE */) != null) out.add("une alarme");
    if (!((List<?>) Reflect.call(service(context, "jobscheduler"), "getAllPendingJobs")).isEmpty()) out.add("une tâche");
    return out;
  }

  private static Object alarm(Context context, int flags) {
    Intent intent = new Intent("aa.host.UPDATING_ALARM");
    intent.setPackage(NAME);
    return Reflect.callStatic(PendingIntent.class, "getBroadcast", context, 0, intent, 0x04000000 /* FLAG_IMMUTABLE */ | flags);
  }

  private static void leave(Activity activity) throws Exception {
    try (FileWriter w = new FileWriter(file(activity))) {
      w.write(NAME);
    }
    Object notifications = service(activity, "notification");
    Reflect.call(notifications, "createNotificationChannel",
        Reflect.newInstance(Reflect.type("android.app.NotificationChannel"), TRACE, "Traces", 1 /* IMPORTANCE_MIN */));
    Object notification = Reflect.newInstance(Reflect.type("android.app.Notification$Builder"), activity, TRACE);
    Reflect.call(notification, "setSmallIcon", 0x0108009b /* android.R.drawable.ic_dialog_info */);
    Reflect.call(notification, "setContentTitle", "Version");
    Reflect.call(notifications, "notify", 1, Reflect.call(notification, "build"));
    Reflect.call(service(activity, "alarm"), "set", 3 /* ELAPSED_REALTIME */, android.os.SystemClock.elapsedRealtime() + 3600000L,
        alarm(activity, 0));
    Object job = Reflect.newInstance(Reflect.type("android.app.job.JobInfo$Builder"), 0, new ComponentName(NAME, NAME + ".Job"));
    Reflect.call(job, "setMinimumLatency", 3600000L);
    Reflect.call(service(activity, "jobscheduler"), "schedule", Reflect.call(job, "build"));
  }
}
