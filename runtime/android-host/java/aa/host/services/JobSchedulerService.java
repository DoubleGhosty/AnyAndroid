package aa.host.services;

import aa.host.Reflect;
import android.app.job.JobInfo;
import android.app.job.JobParameters;
import android.app.job.JobWorkItem;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ParceledListSlice;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.SystemClock;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/**
 * The "jobscheduler" service: JobSchedulerService (android-17.0.0_r1), its job store and the
 * running of jobs (JobServiceContext).
 *
 * <p>Store: enforceValidJobRequest (the job service must exist in the caller's package and
 * require BIND_JOB_SERVICE, a persisted job needs RECEIVE_BOOT_COMPLETED), the namespaces, the
 * limit of 150 jobs per application, a job replacing the application's one of the same id and
 * namespace (a running one is stopped), cancel, cancelAll, the pending jobs and their reason. Each
 * uid has its jobs (JobStore.JobSet): WorkManager numbers them from 0 in every application.
 *
 * <p>Running (JobStatus, JobServiceContext): a job's run times as JobStatus.createFromJobInfo
 * sets them (minimum latency; override deadline; a periodic job in the window [latest - flex,
 * latest] of its period); it is ready when its delay passed and its constraints hold, or, not
 * periodic, when its deadline passed. Constraints: charging and battery not low from the battery
 * state SystemBroadcasts sends, storage not low always, device idle never (the application is in
 * front), a network when the connectivity service's network satisfies the job's request
 * (JobParameters.getNetwork then names it; a running job stops when it no longer does,
 * STOP_REASON_CONSTRAINT_CONNECTIVITY), content triggers never.
 * A ready job is bound like a phone binds it (bindService of its JobService with
 * BIND_AUTO_CREATE), then startJob(JobParameters) with an IJobCallback: onStartJob returning false
 * finishes it, true waits for jobFinished; enqueue's work items are dequeued (the last one
 * finishes the job) and completed; cancel or a replacement stops it (onStopJob,
 * STOP_REASON_CANCELLED_BY_APP), and so does the 10 minutes limit (STOP_REASON_TIMEOUT). At the
 * end it is unbound; jobFinished(reschedule) or a timeout reschedules it with its backoff
 * (getRescheduleJobForFailureLocked: linear or exponential, from 10 s, at most 5 hours), a
 * periodic job goes to its next window (getRescheduleJobForPeriodic), any other job is dropped.
 *
 * <p>Not done: standby buckets and quotas, expedited and user-initiated job privileges,
 * content triggers, the persistence of persisted jobs across runs (jobs.xml), several users.
 */
public final class JobSchedulerService extends android.app.job.IJobScheduler.Stub {
  private static final int RESULT_SUCCESS = 1;
  private static final int MAX_JOBS_PER_APP = 150;
  private static final String PERMISSION_BIND = "android.permission.BIND_JOB_SERVICE";
  private static final int PERMISSION_GRANTED = 0;
  private static final long NO_EARLIEST = 0, NO_LATEST = Long.MAX_VALUE;
  /** JobServiceContext: DEFAULT_RUNTIME_LIMIT_MS of an ordinary job. */
  private static final long MAX_EXECUTION_MS = 10 * 60 * 1000;
  /** JobSchedulerService.Constants: MIN_LINEAR_BACKOFF_TIME_MS, MIN_EXP_BACKOFF_TIME_MS. */
  private static final long MIN_BACKOFF_MS = 10_000;
  /** JobScheduler.PENDING_JOB_REASON_*. */
  private static final int PENDING_EXECUTING = -1, PENDING_INVALID_JOB_ID = -2, PENDING_UNDEFINED = 0,
      PENDING_BATTERY_NOT_LOW = 4, PENDING_CHARGING = 5, PENDING_CONNECTIVITY = 6, PENDING_CONTENT_TRIGGER = 7,
      PENDING_DEVICE_IDLE = 8, PENDING_MINIMUM_LATENCY = 9;
  /** JobParameters.STOP_REASON_* and INTERNAL_STOP_REASON_*. */
  private static final int STOP_REASON_CANCELLED_BY_APP = 1, STOP_REASON_TIMEOUT = 3, STOP_REASON_CONSTRAINT_CONNECTIVITY = 7;
  private static final int INTERNAL_CANCELED = 0, INTERNAL_CONSTRAINTS = 1, INTERNAL_TIMEOUT = 3, INTERNAL_SUCCESSFUL_FINISH = 10;
  private static final long BIND_AUTO_CREATE = 0x1;

  private final PackageService packages;
  private final ActivityService activity;
  /** uid to namespace (null for the default one) to job id to job. */
  private final Map<Integer, Map<String, Map<Integer, JobRecord>>> jobs = new LinkedHashMap<>();
  private final Object lock = new Object();

  /** JobStatus: the job, where it came from, its run times and failures, its work. */
  final class JobRecord {
    final JobInfo job;
    final String namespace;
    final int uid;
    long earliest;
    long latest;
    int numFailures;
    final Deque<JobWorkItem> pendingWork = new ArrayDeque<>();
    final List<JobWorkItem> executingWork = new ArrayList<>();
    int nextWorkId = 1;
    JobContext running;

    JobRecord(JobInfo job, String namespace, int uid, long earliest, long latest, int numFailures) {
      this.job = job;
      this.namespace = namespace;
      this.uid = uid;
      this.earliest = earliest;
      this.latest = latest;
      this.numFailures = numFailures;
    }
  }

  public JobSchedulerService(PackageService packages, ActivityService activity) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.activity = activity;
    packages.changes.onRemoval(r -> cancelJobsOfPackage(r.packageName));
    Thread t = new Thread(this::schedulerLoop, "JobScheduler");
    t.setDaemon(true);
    t.start();
    SystemBroadcasts.onBatteryChanged = this::wake;
  }

  /** The jobs of an application, by namespace; `lock` held. */
  private Map<String, Map<Integer, JobRecord>> jobsOf(int uid) {
    return jobs.computeIfAbsent(uid, k -> new LinkedHashMap<>());
  }

  /** Every application's; `lock` held. */
  private List<JobRecord> allJobs() {
    List<JobRecord> out = new ArrayList<>();
    for (Map<String, Map<Integer, JobRecord>> app : jobs.values()) for (Map<Integer, JobRecord> m : app.values()) out.addAll(m.values());
    return out;
  }

  private static long now() {
    return SystemClock.elapsedRealtime();
  }

  private static String validateNamespace(String namespace) {
    namespace = (String) Reflect.callStatic(Reflect.type("android.app.job.JobScheduler"), "sanitizeNamespace", namespace);
    if (namespace != null) {
      if (namespace.isEmpty()) throw new IllegalArgumentException("namespace cannot be empty");
      if (namespace.length() > 1000) {
        throw new IllegalArgumentException("namespace cannot be more than 1000 characters");
      }
      namespace = namespace.intern();
    }
    return namespace;
  }

  private void enforceValidJobRequest(int uid, JobInfo job) {
    ComponentName service = job.getService();
    ServiceInfo si = packages.getServiceInfo(service, 0, 0);
    if (si == null) {
      throw new IllegalArgumentException("Tried to schedule job for non-existent component: " + service);
    }
    if (si.applicationInfo.uid != uid) {
      throw new IllegalArgumentException("uid " + uid + " cannot schedule job in " + service.getPackageName());
    }
    if (!PERMISSION_BIND.equals(si.permission)) {
      throw new IllegalArgumentException("Scheduled service " + service
          + " does not require android.permission.BIND_JOB_SERVICE permission");
    }
    if (job.isPersisted()
        && packages.checkUidPermission("android.permission.RECEIVE_BOOT_COMPLETED", uid) != PERMISSION_GRANTED) {
      throw new IllegalArgumentException("Requested job cannot be persisted without"
          + " holding android.permission.RECEIVE_BOOT_COMPLETED permission");
    }
  }

  /** JobStatus.createFromJobInfo: the run times of a new job. */
  private JobRecord newRecord(JobInfo job, String ns, int uid) {
    long now = now();
    long earliest, latest;
    if (job.isPeriodic()) {
      long period = Math.max(JobInfo.getMinPeriodMillis(), job.getIntervalMillis());
      latest = now + period;
      earliest = latest - Math.max(JobInfo.getMinFlexMillis(), Math.min(period, job.getFlexMillis()));
    } else {
      earliest = job.hasEarlyConstraint() ? now + job.getMinLatencyMillis() : NO_EARLIEST;
      latest = job.hasLateConstraint() ? now + job.getMaxExecutionDelayMillis() : NO_LATEST;
    }
    return new JobRecord(job, ns, uid, earliest, latest, 0);
  }

  private int store(String namespace, JobInfo job, JobWorkItem work) {
    int uid = Binder.getCallingUid();
    enforceValidJobRequest(uid, job);
    String ns = validateNamespace(namespace);
    JobContext toStop = null;
    synchronized (lock) {
      Map<Integer, JobRecord> inNamespace = jobsOf(uid).computeIfAbsent(ns, k -> new LinkedHashMap<>());
      JobRecord old = inNamespace.get(job.getId());
      int count = 0;
      for (Map<Integer, JobRecord> m : jobsOf(uid).values()) count += m.size();
      if (old == null && count >= MAX_JOBS_PER_APP) {
        throw new IllegalStateException("Apps may not schedule more than " + MAX_JOBS_PER_APP + " distinct jobs");
      }
      // enqueue on a job that is the same keeps it and adds the work (JobSchedulerService.
      // scheduleAsPackage: "the job is the same, just add the work").
      if (work != null && old != null && Objects.equals(old.job, job)) {
        addWork(old, work);
        lock.notifyAll();
        return RESULT_SUCCESS;
      }
      JobRecord rec = newRecord(job, ns, uid);
      if (old != null) {
        rec.pendingWork.addAll(old.pendingWork);
        if (old.running != null) toStop = old.running;
      }
      if (work != null) addWork(rec, work);
      inNamespace.put(job.getId(), rec);
      lock.notifyAll();
    }
    if (toStop != null) toStop.stop(STOP_REASON_CANCELLED_BY_APP, INTERNAL_CANCELED, "job rescheduled by app");
    return RESULT_SUCCESS;
  }

  /** JobStatus.enqueueWorkLocked: a work id, then the queue. */
  private void addWork(JobRecord rec, JobWorkItem work) {
    Reflect.call(work, "setWorkId", rec.nextWorkId++);
    rec.pendingWork.add(work);
  }

  public int schedule(String namespace, JobInfo job) {
    return store(namespace, job, null);
  }

  public int enqueue(String namespace, JobInfo job, JobWorkItem work) {
    Objects.requireNonNull(work, "work is null");
    return store(namespace, job, work);
  }

  /** cancelJobImplLocked: the job leaves the store; a running one is stopped. */
  private void cancelRecords(List<JobRecord> records) {
    for (JobRecord r : records) {
      JobContext c;
      synchronized (lock) {
        c = r.running;
      }
      if (c != null) c.stop(STOP_REASON_CANCELLED_BY_APP, INTERNAL_CANCELED, "cancel() called by app");
    }
  }

  public void cancel(String namespace, int jobId) {
    int uid = Binder.getCallingUid();
    String ns = validateNamespace(namespace);
    List<JobRecord> removed = new ArrayList<>();
    synchronized (lock) {
      Map<Integer, JobRecord> inNamespace = jobsOf(uid).get(ns);
      if (inNamespace != null && inNamespace.containsKey(jobId)) removed.add(inNamespace.remove(jobId));
    }
    cancelRecords(removed);
  }

  public void cancelAll() {
    cancelAllOf(Binder.getCallingUid());
  }

  private void cancelAllOf(int uid) {
    List<JobRecord> removed = new ArrayList<>();
    synchronized (lock) {
      for (Map<Integer, JobRecord> m : jobsOf(uid).values()) removed.addAll(m.values());
      jobs.remove(uid);
    }
    cancelRecords(removed);
  }

  /** cancelJobsForUid, of a package that left: those its services would do. */
  private void cancelJobsOfPackage(String packageName) {
    List<JobRecord> removed = new ArrayList<>();
    synchronized (lock) {
      for (Map<String, Map<Integer, JobRecord>> app : jobs.values()) {
        for (Map<Integer, JobRecord> m : app.values()) {
          m.values().removeIf(j -> packageName.equals(j.job.getService().getPackageName()) && removed.add(j));
        }
      }
    }
    cancelRecords(removed);
  }

  public void cancelAllInNamespace(String namespace) {
    int uid = Binder.getCallingUid();
    String ns = validateNamespace(namespace);
    List<JobRecord> removed = new ArrayList<>();
    synchronized (lock) {
      Map<Integer, JobRecord> m = jobsOf(uid).remove(ns);
      if (m != null) removed.addAll(m.values());
    }
    cancelRecords(removed);
  }

  public ParceledListSlice getAllPendingJobsInNamespace(String namespace) {
    int uid = Binder.getCallingUid();
    String ns = validateNamespace(namespace);
    List<JobInfo> out = new ArrayList<>();
    synchronized (lock) {
      Map<Integer, JobRecord> inNamespace = jobsOf(uid).get(ns);
      if (inNamespace != null) for (JobRecord r : inNamespace.values()) out.add(r.job);
    }
    return new ParceledListSlice<>(out);
  }

  public Map getAllPendingJobs() {
    int uid = Binder.getCallingUid();
    Map<String, ParceledListSlice> out = new HashMap<>();
    synchronized (lock) {
      for (Map.Entry<String, Map<Integer, JobRecord>> e : jobsOf(uid).entrySet()) {
        if (e.getValue().isEmpty()) continue;
        List<JobInfo> list = new ArrayList<>();
        for (JobRecord r : e.getValue().values()) list.add(r.job);
        out.put(e.getKey(), new ParceledListSlice<>(list));
      }
    }
    return out;
  }

  public JobInfo getPendingJob(String namespace, int jobId) {
    int uid = Binder.getCallingUid();
    String ns = validateNamespace(namespace);
    synchronized (lock) {
      Map<Integer, JobRecord> inNamespace = jobsOf(uid).get(ns);
      JobRecord r = inNamespace == null ? null : inNamespace.get(jobId);
      return r == null ? null : r.job;
    }
  }

  /** getPendingJobReason: executing, else the first constraint that holds it back. */
  public int getPendingJobReason(String namespace, int jobId) {
    int uid = Binder.getCallingUid();
    String ns = validateNamespace(namespace);
    synchronized (lock) {
      Map<Integer, JobRecord> inNamespace = jobsOf(uid).get(ns);
      JobRecord r = inNamespace == null ? null : inNamespace.get(jobId);
      if (r == null) return PENDING_INVALID_JOB_ID;
      if (r.running != null) return PENDING_EXECUTING;
      return blockingReason(r, now());
    }
  }

  /** getStartedJobs: for the system only. */
  public List getStartedJobs() {
    if (Binder.getCallingUid() != 1000) {
      throw new SecurityException("getStartedJobs() is system internal use only.");
    }
    return new ArrayList<>();
  }

  /** canRunUserInitiatedJobs: the caller's own package, and RUN_USER_INITIATED_JOBS. */
  public boolean canRunUserInitiatedJobs(String packageName) {
    int callingUid = Binder.getCallingUid();
    int packageUid = packages.getPackageUid(packageName, 0, 0);
    if (callingUid != packageUid) {
      throw new SecurityException("Uid " + callingUid + " cannot query canRunUserInitiatedJobs for package "
          + packageName);
    }
    return packages.checkUidPermission("android.permission.RUN_USER_INITIATED_JOBS", packageUid) == PERMISSION_GRANTED;
  }

  // --- Readiness ---------------------------------------------------------------------------------

  /** The reason a job cannot run now, PENDING_UNDEFINED when it can (JobStatus.isReady). */
  private int blockingReason(JobRecord r, long now) {
    JobInfo job = r.job;
    // A passed deadline overrides the constraints of a job that is not periodic.
    if (!job.isPeriodic() && r.latest != NO_LATEST && now >= r.latest) return PENDING_UNDEFINED;
    if (r.earliest != NO_EARLIEST && now < r.earliest) return PENDING_MINIMUM_LATENCY;
    if (job.isRequireCharging() && !SystemBroadcasts.sPlugged) return PENDING_CHARGING;
    if (job.isRequireBatteryNotLow() && SystemBroadcasts.sLow) return PENDING_BATTERY_NOT_LOW;
    if (job.isRequireDeviceIdle()) return PENDING_DEVICE_IDLE;
    if (lacksNetwork(job)) return PENDING_CONNECTIVITY;
    if (job.getTriggerContentUris() != null) return PENDING_CONTENT_TRIGGER;
    return PENDING_UNDEFINED;
  }

  /** What the connectivity service calls after each change of the network. */
  public static Runnable networkListener(JobSchedulerService service) {
    return service::networkChanged;
  }

  private static boolean lacksNetwork(JobInfo job) {
    return job.getRequiredNetwork() != null && !ConnectivityService.satisfies(job.getRequiredNetwork());
  }

  /**
   * ConnectivityController: the network changed. The running jobs it no longer satisfies stop
   * (stopNonReadyActiveJobsLocked), unless their deadline passed; the ones it satisfies start.
   */
  private void networkChanged() {
    List<JobContext> toStop = new ArrayList<>();
    synchronized (lock) {
      for (JobRecord r : allJobs()) {
        if (r.running != null && blockingReason(r, now()) == PENDING_CONNECTIVITY) toStop.add(r.running);
      }
    }
    for (JobContext c : toStop) {
      c.stop(STOP_REASON_CONSTRAINT_CONNECTIVITY, INTERNAL_CONSTRAINTS, "cancelled due to unsatisfied constraints");
    }
    wake();
  }

  private void wake() {
    synchronized (lock) {
      lock.notifyAll();
    }
  }

  /** JobHandler.maybeRunPendingJobsLocked: starts the ready jobs, sleeps until the next run time. */
  private void schedulerLoop() {
    while (true) {
      List<JobRecord> ready = new ArrayList<>();
      synchronized (lock) {
        long now = now();
        long next = NO_LATEST;
        for (JobRecord r : allJobs()) {
          if (r.running != null) continue;
          if (blockingReason(r, now) == PENDING_UNDEFINED) {
            ready.add(r);
            continue;
          }
          if (r.earliest != NO_EARLIEST && r.earliest > now) next = Math.min(next, r.earliest);
          if (!r.job.isPeriodic() && r.latest != NO_LATEST && r.latest > now) next = Math.min(next, r.latest);
        }
        for (JobRecord r : ready) r.running = new JobContext(r);
        if (ready.isEmpty()) {
          try {
            if (next == NO_LATEST) {
              lock.wait();
            } else {
              lock.wait(Math.max(1, next - now));
            }
          } catch (InterruptedException e) {
            return;
          }
          continue;
        }
      }
      for (JobRecord r : ready) r.running.execute();
    }
  }

  // --- Running (JobServiceContext) ---------------------------------------------------------------

  /**
   * The job's IJobService (IJobService.Stub.asInterface, as JobServiceContext does): the service's
   * own object in this process, a proxy when it runs in another process (ADR-011).
   */
  static Object jobService(IBinder binder) {
    return Reflect.callStatic(Reflect.type("android.app.job.IJobService$Stub"), "asInterface", binder);
  }

  /** JobServiceContext for one execution of a job. */
  final class JobContext extends android.app.IServiceConnection.Stub {
    final JobRecord rec;
    final Callback callback = new Callback();
    final JobParameters params;
    IBinder service;
    boolean finished;
    boolean stopping;
    Thread timeout;

    JobContext(JobRecord rec) {
      this.rec = rec;
      boolean deadlineExpired = !rec.job.isPeriodic() && rec.latest != NO_LATEST && now() >= rec.latest;
      JobInfo ji = rec.job;
      params = new JobParameters(callback, rec.namespace, ji.getId(), ji.getExtras(), ji.getTransientExtras(),
          ji.getClipData(), ji.getClipGrantFlags(), deadlineExpired, ji.isExpedited(), ji.isUserInitiated(), null,
          null, ji.getRequiredNetwork() != null ? ConnectivityService.network() : null);
    }

    /** executeRunnableJob: binds the job's service. */
    void execute() {
      Intent intent = new Intent().setComponent(rec.job.getService());
      int bound = activity.activeServices().bindService(intent, null, this, BIND_AUTO_CREATE);
      if (bound == 0) {
        finish(false, INTERNAL_CANCELED);
        return;
      }
      timeout = new Thread(() -> {
        try {
          Thread.sleep(MAX_EXECUTION_MS);
        } catch (InterruptedException e) {
          return;
        }
        stop(STOP_REASON_TIMEOUT, INTERNAL_TIMEOUT, "client timed out");
      }, "JobTimeout");
      timeout.setDaemon(true);
      timeout.start();
    }

    /** onServiceConnected then doServiceBoundLocked: startJob. */
    @Override
    public void connected(ComponentName name, IBinder binder, android.app.IBinderSession session, boolean dead) {
      synchronized (lock) {
        if (finished || service != null) return;
        service = binder;
      }
      Reflect.call(jobService(binder), "startJob", params);
    }

    /** onStopJob: the job is asked to stop (cancel, replacement, timeout). */
    void stop(int reason, int internal, String debug) {
      IBinder s;
      synchronized (lock) {
        if (finished || stopping) return;
        stopping = true;
        s = service;
      }
      params.setStopReason(reason, internal, debug);
      if (s == null) {
        finish(internal != INTERNAL_CANCELED, internal);  // "cancelled while waiting for bind"
        return;
      }
      Reflect.call(jobService(s), "stopJob", params);
    }

    /** closeAndCleanupJobLocked then onJobCompletedLocked. */
    void finish(boolean reschedule, int internalReason) {
      synchronized (lock) {
        if (finished) return;
        finished = true;
      }
      if (timeout != null) timeout.interrupt();
      activity.activeServices().unbindService(this);
      completed(rec, reschedule);
    }

    /** JobServiceContext.JobCallback: the client's answers. */
    final class Callback extends android.app.job.IJobCallback.Stub {
      @Override
      public void acknowledgeStartMessage(int jobId, boolean ongoing) {
        if (!ongoing) finish(false, INTERNAL_SUCCESSFUL_FINISH);  // "onStartJob returned false"
      }

      @Override
      public void acknowledgeStopMessage(int jobId, boolean reschedule) {
        finish(reschedule, INTERNAL_CANCELED);
      }

      @Override
      public void jobFinished(int jobId, boolean reschedule) {
        finish(reschedule, INTERNAL_SUCCESSFUL_FINISH);
      }

      /** doDequeueWork: the next item; none left and none executing finishes the job. */
      @Override
      public JobWorkItem dequeueWork(int jobId) {
        JobWorkItem work;
        boolean last;
        synchronized (lock) {
          if (finished || stopping) return null;
          work = rec.pendingWork.poll();
          if (work != null) {
            Reflect.call(work, "bumpDeliveryCount");
            rec.executingWork.add(work);
          }
          last = work == null && rec.executingWork.isEmpty();
        }
        if (last) finish(false, INTERNAL_SUCCESSFUL_FINISH);  // "last work dequeued"
        return work;
      }

      @Override
      public boolean completeWork(int jobId, int workId) {
        synchronized (lock) {
          for (JobWorkItem w : rec.executingWork) {
            if ((Integer) Reflect.call(w, "getWorkId") == workId) {
              rec.executingWork.remove(w);
              return true;
            }
          }
          return false;
        }
      }

      @Override
      public void acknowledgeGetTransferredDownloadBytesMessage(int jobId, int workId, long transferredBytes) {}

      @Override
      public void acknowledgeGetTransferredUploadBytesMessage(int jobId, int workId, long transferredBytes) {}

      @Override
      public void handleAbandonedJob(int jobId) {}

      @Override
      public void handleAbandonedJobAsync(int jobId) {}

      @Override
      public void setNotification(int jobId, int notificationId, android.app.Notification notification,
          int jobEndNotificationPolicy) {}

      @Override
      public void updateEstimatedNetworkBytes(int jobId, JobWorkItem item, long downloadBytes, long uploadBytes) {}

      @Override
      public void updateTransferredNetworkBytes(int jobId, JobWorkItem item, long transferredDownloadBytes,
          long transferredUploadBytes) {}
    }
  }

  /** onJobCompletedLocked: rescheduled with backoff, periodic to its next window, else dropped. */
  private void completed(JobRecord rec, boolean reschedule) {
    synchronized (lock) {
      rec.running = null;
      // Work items delivered and not completed go back to the queue.
      for (int i = rec.executingWork.size() - 1; i >= 0; i--) rec.pendingWork.addFirst(rec.executingWork.get(i));
      rec.executingWork.clear();
      Map<Integer, JobRecord> inNamespace = jobsOf(rec.uid).get(rec.namespace);
      boolean stillStored = inNamespace != null && inNamespace.get(rec.job.getId()) == rec;
      if (!stillStored) {
        lock.notifyAll();
        return;  // cancelled or replaced meanwhile
      }
      long now = now();
      if (reschedule) {
        int failures = rec.numFailures + 1;
        long backoff = Math.max(MIN_BACKOFF_MS, rec.job.getInitialBackoffMillis());
        long delay = rec.job.getBackoffPolicy() == JobInfo.BACKOFF_POLICY_LINEAR
            ? backoff * failures
            : (long) Math.scalb((double) backoff, failures - 1);
        delay = Math.min(delay, JobInfo.MAX_BACKOFF_DELAY_MILLIS);
        JobRecord next = new JobRecord(rec.job, rec.namespace, rec.uid, now + delay, NO_LATEST, failures);
        next.pendingWork.addAll(rec.pendingWork);
        next.nextWorkId = rec.nextWorkId;
        inNamespace.put(rec.job.getId(), next);
      } else if (rec.job.isPeriodic()) {
        long period = Math.max(JobInfo.getMinPeriodMillis(), rec.job.getIntervalMillis());
        long flex = Math.max(JobInfo.getMinFlexMillis(), Math.min(period, rec.job.getFlexMillis()));
        long latest = rec.latest;
        long newLatest = now > latest ? latest + period * ((now - latest) / period + 1) : latest + period;
        if (newLatest < now) newLatest = now + period;
        inNamespace.put(rec.job.getId(), new JobRecord(rec.job, rec.namespace, rec.uid, newLatest - flex, newLatest, 0));
      } else if (!rec.pendingWork.isEmpty()) {
        rec.earliest = NO_EARLIEST;  // work still queued: the job runs again
      } else {
        inNamespace.remove(rec.job.getId());
      }
      lock.notifyAll();
    }
  }
}
