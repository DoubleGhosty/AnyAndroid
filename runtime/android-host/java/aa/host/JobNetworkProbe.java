package aa.host;

/**
 * A job that needs a network (e2e process-job-network), in jobs-demo: it waits while the PC has
 * none, starts when there is one, and is stopped when it goes, with
 * STOP_REASON_CONSTRAINT_CONNECTIVITY (7). The service of the sample says what happens to it. The
 * PC's network is made up, as in {@link ConnectivityProbe}.
 */
public final class JobNetworkProbe {
  private JobNetworkProbe() {}

  private static final int JOB = 9;

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        probe(app);
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.networkFromProbe(false, null);
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  /** Waits for the job's pending reason to be `reason` (at most 10 s): the reason it has then. */
  private static int await(Object scheduler, int reason) throws InterruptedException {
    int now = 0;
    for (int i = 0; i < 100; i++) {
      now = (Integer) Reflect.call(scheduler, "getPendingJobReason", JOB);
      if (now == reason) break;
      Thread.sleep(100);
    }
    return now;
  }

  private static void probe(Object app) throws Exception {
    Object scheduler = Reflect.call(app, "getSystemService", "jobscheduler");
    // The activity's own jobs first: they end by themselves.
    for (int i = 0; i < 200 && !((java.util.List<?>) Reflect.call(scheduler, "getAllPendingJobs")).isEmpty(); i++) Thread.sleep(50);
    ProcessLauncher.networkFromProbe(true, null);
    Thread.sleep(1500);
    Object service = Reflect.newInstance(Reflect.type("android.content.ComponentName"), "com.anyandroid.samples.jobs",
        "com.anyandroid.samples.jobs.DemoJobService");
    Object builder = Reflect.newInstance(Reflect.type("android.app.job.JobInfo$Builder"), JOB, service);
    Reflect.call(builder, "setRequiredNetworkType", 1 /* NETWORK_TYPE_ANY */);
    Reflect.call(scheduler, "schedule", Reflect.call(builder, "build"));
    System.out.println("sans réseau, en attente, raison " + await(scheduler, 6 /* PENDING_JOB_REASON_CONSTRAINT_CONNECTIVITY */));
    ProcessLauncher.networkFromProbe(true, new String[] {"interface eth0 1500 100007", "hint 3 1 0", "address 192.168.50.10/24",
        "gateway4 192.168.50.1", "dns 192.168.50.1"});
    System.out.println("réseau revenu, raison " + await(scheduler, -1 /* PENDING_JOB_REASON_EXECUTING */));
    ProcessLauncher.networkFromProbe(true, null);
    System.out.println("réseau perdu, raison " + await(scheduler, -2 /* PENDING_JOB_REASON_INVALID_JOB_ID */));
  }
}
