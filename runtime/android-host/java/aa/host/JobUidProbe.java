package aa.host;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Intent;
import java.io.File;
import java.util.Collections;

/**
 * Two applications with a job of the same number, 0, as all those of WorkManager (e2e process-job-uids): share-demo schedules
 * one, then opens share-target, which finds none, schedules its own and cancels all its jobs. That of share-demo is still there.
 * The jobs wait for an hour: none runs.
 */
public final class JobUidProbe {
  private JobUidProbe() {}

  static final String ACTION = "aa.host.JOBS";

  public static Object run(Object app) throws Exception {
    InstallProbe.install(app, Collections.singletonList(new File("/sdcard/share-target.apk")), null);
    InstallProbe.await(app, "com.anyandroid.samples.share.target");
    Activity activity = ShareProbe.sender;
    schedule(activity);
    say(activity);
    ShareProbe.step = () -> {
      say(activity);
      ProcessLauncher.endFromProbe();
    };
    Intent other = new Intent(ACTION);
    other.setComponent(new ComponentName("com.anyandroid.samples.share.target",
        "com.anyandroid.samples.share.target.ReceiveActivity"));
    Reflect.call(activity, "startActivity", other);
    return Boolean.FALSE;
  }

  /** share-target's activity, started with ACTION. */
  static void other(Activity activity) {
    say(activity);
    schedule(activity);
    say(activity);
    Reflect.call(Reflect.call(activity, "getSystemService", "jobscheduler"), "cancelAll");
    say(activity);
  }

  private static void schedule(Activity activity) {
    String name = (String) Reflect.call(activity, "getPackageName");
    Object builder = Reflect.newInstance(Reflect.type("android.app.job.JobInfo$Builder"), 0, new ComponentName(name, name + ".Job"));
    Reflect.call(builder, "setMinimumLatency", 3600000L);
    Reflect.call(Reflect.call(activity, "getSystemService", "jobscheduler"), "schedule", Reflect.call(builder, "build"));
  }

  private static void say(Activity activity) {
    StringBuilder jobs = new StringBuilder();
    Object scheduler = Reflect.call(activity, "getSystemService", "jobscheduler");
    for (Object job : (java.util.List<?>) Reflect.call(scheduler, "getAllPendingJobs")) {
      jobs.append(" ").append(Reflect.call(job, "getId")).append(" ")
          .append(((ComponentName) Reflect.call(job, "getService")).flattenToShortString());
    }
    System.out.println("tâches de " + Reflect.call(activity, "getPackageName") + " :" + (jobs.length() == 0 ? " aucune" : jobs));
  }
}
