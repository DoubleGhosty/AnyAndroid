package aa.host;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Intent;
import java.io.File;
import java.io.FileWriter;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * leaving-demo, the application UninstallProbe uninstalls: its activity says what it finds of an earlier life, files, a key, a
 * permission, a notification and its channel, an alarm, a job, an account, a shortcut; then leaves each of them (but the
 * permission, which the user gives), starts its service, and answers by the PendingIntent it was started with.
 */
public final class LeavingApp {
  private LeavingApp() {}

  static final String NAME = "com.anyandroid.samples.leaving";
  /** The extra: the PendingIntent to send once all is left. */
  static final String DONE = "fait";
  private static final String TRACE = "trace";

  /** Started, and bound by the probe. */
  public static final class Work extends android.app.Service {
    @Override
    public android.os.IBinder onBind(Intent intent) {
      return new android.os.Binder();
    }
  }

  public static void shown(Activity activity) {
    Thread t = new Thread(() -> {
      try {
        List<String> found = found(activity);
        System.out.println("passager : trouvé " + (found.isEmpty() ? "rien" : String.join(", ", found)));
        leave(activity);
        System.out.println("passager : laissé " + String.join(", ", found(activity)));
        PendingIntent done = activity.getIntent().getParcelableExtra(DONE, PendingIntent.class);
        if (done != null) Reflect.call(done, "send");
      } catch (Exception e) {
        System.out.println("passager : échec " + e);
        e.printStackTrace();
      }
    }, "Passager");
    t.start();
  }

  private static Object service(Activity activity, String name) {
    return Reflect.call(activity, "getSystemService", name);
  }

  private static List<File> files(Activity activity) {
    Object protectedStorage = Reflect.call(activity, "createDeviceProtectedStorageContext");
    List<File> out = new ArrayList<>();
    out.add(new File((File) Reflect.call(activity, "getFilesDir"), TRACE));
    out.add(new File((File) Reflect.call(protectedStorage, "getFilesDir"), TRACE + "-avant-code"));
    out.add(new File((File) Reflect.call(activity, "getExternalFilesDir", (Object) null), TRACE));
    out.add(new File(((File[]) Reflect.call(activity, "getExternalMediaDirs"))[0], TRACE));
    out.add(new File((File) Reflect.call(activity, "getObbDir"), TRACE));
    return out;
  }

  /** What is there, each thing by its own service. */
  private static List<String> found(Activity activity) throws Exception {
    List<String> out = new ArrayList<>();
    int files = 0;
    for (File f : files(activity)) if (f.exists()) files++;
    if (files > 0) out.add(files + " fichiers");
    java.security.KeyStore keys = java.security.KeyStore.getInstance("AndroidKeyStore");
    keys.load(null);
    if (keys.containsAlias(TRACE)) out.add("une clé");
    if ((Integer) Reflect.call(activity, "checkSelfPermission", "android.permission.CAMERA") == 0) out.add("la caméra permise");
    Object notifications = service(activity, "notification");
    if (((Object[]) Reflect.call(notifications, "getActiveNotifications")).length > 0) out.add("une notification");
    if (!((List<?>) Reflect.call(notifications, "getNotificationChannels")).isEmpty()) out.add("son canal");
    if (alarm(activity, 0x20000000 /* FLAG_NO_CREATE */) != null) out.add("une alarme");
    if (!((List<?>) Reflect.call(service(activity, "jobscheduler"), "getAllPendingJobs")).isEmpty()) out.add("une tâche");
    if (((Object[]) Reflect.call(service(activity, "account"), "getAccountsByType", NAME)).length > 0) out.add("un compte");
    if (!((List<?>) Reflect.call(service(activity, "shortcut"), "getDynamicShortcuts")).isEmpty()) out.add("un raccourci");
    return out;
  }

  private static Object alarm(Activity activity, int flags) {
    Intent intent = new Intent("aa.host.LEAVING_ALARM");
    intent.setPackage(NAME);
    return Reflect.callStatic(PendingIntent.class, "getBroadcast", activity, 0, intent, 0x04000000 /* FLAG_IMMUTABLE */ | flags);
  }

  private static void leave(Activity activity) throws Exception {
    for (File f : files(activity)) {
      try (FileWriter w = new FileWriter(f)) {
        w.write(NAME);
      }
    }
    Object spec = Reflect.newInstance(Reflect.type("android.security.keystore.KeyGenParameterSpec$Builder"), TRACE,
        4 /* PURPOSE_SIGN */ | 8 /* PURPOSE_VERIFY */);
    javax.crypto.KeyGenerator generator = javax.crypto.KeyGenerator.getInstance("HmacSHA256", "AndroidKeyStore");
    generator.init((java.security.spec.AlgorithmParameterSpec) Reflect.call(spec, "build"));
    generator.generateKey();
    Object notifications = service(activity, "notification");
    Reflect.call(notifications, "createNotificationChannel",
        Reflect.newInstance(Reflect.type("android.app.NotificationChannel"), TRACE, "Traces", 1 /* IMPORTANCE_MIN */));
    Object notification = Reflect.newInstance(Reflect.type("android.app.Notification$Builder"), activity, TRACE);
    Reflect.call(notification, "setSmallIcon", 0x0108009b /* android.R.drawable.ic_dialog_info */);
    Reflect.call(notification, "setContentTitle", "Passager");
    Reflect.call(notifications, "notify", 1, Reflect.call(notification, "build"));
    Reflect.call(service(activity, "alarm"), "set", 3 /* ELAPSED_REALTIME */, android.os.SystemClock.elapsedRealtime() + 3600000L,
        alarm(activity, 0));
    Object job = Reflect.newInstance(Reflect.type("android.app.job.JobInfo$Builder"), 0, new ComponentName(NAME, NAME + ".Job"));
    Reflect.call(job, "setMinimumLatency", 3600000L);
    Reflect.call(service(activity, "jobscheduler"), "schedule", Reflect.call(job, "build"));
    Reflect.call(service(activity, "account"), "addAccountExplicitly", new android.accounts.Account(TRACE, NAME), "secret", null);
    Object shortcut = Reflect.newInstance(Reflect.type("android.content.pm.ShortcutInfo$Builder"), activity, TRACE);
    Reflect.call(shortcut, "setShortLabel", "Trace");
    Intent open = new Intent("android.intent.action.VIEW");
    open.setComponent(new ComponentName(NAME, NAME + ".MainActivity"));
    Reflect.call(shortcut, "setIntent", open);
    Reflect.call(service(activity, "shortcut"), "setDynamicShortcuts", Collections.singletonList(Reflect.call(shortcut, "build")));
    Intent work = new Intent();
    work.setComponent(new ComponentName(NAME, Work.class.getName()));
    Reflect.call(activity, "startService", work);
  }
}
