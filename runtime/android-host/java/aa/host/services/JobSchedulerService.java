package aa.host.services;

import aa.host.Reflect;
import android.app.job.JobInfo;
import android.app.job.JobWorkItem;
import android.content.ComponentName;
import android.content.pm.ParceledListSlice;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/**
 * The "jobscheduler" service: the job store of JobSchedulerService (android-17.0.0_r1).
 *
 * <p>Reproduced: enforceValidJobRequest (the job service must exist in the caller's package and
 * require BIND_JOB_SERVICE, a persisted job needs RECEIVE_BOOT_COMPLETED), the namespaces
 * (validateNamespace), the limit of 150 jobs per application, a job replacing the one of the same
 * id and namespace, cancel, cancelAll, the pending jobs and their reason (undefined: nothing runs).
 *
 * <p>Not done: running the jobs (JobServiceContext binding the JobService, constraints,
 * standby buckets), the work items of enqueue (kept, never delivered), the persistence of
 * persisted jobs across runs (jobs.xml).
 */
public final class JobSchedulerService extends android.app.job.IJobScheduler.Stub {
  private static final int RESULT_SUCCESS = 1;
  private static final int MAX_JOBS_PER_APP = 150;
  private static final int PENDING_JOB_REASON_UNDEFINED = 0;
  private static final String PERMISSION_BIND = "android.permission.BIND_JOB_SERVICE";
  private static final int PERMISSION_GRANTED = 0;

  private final PackageService packages;
  /** namespace (null for the default one) to job id to job. */
  private final Map<String, Map<Integer, JobInfo>> jobs = new LinkedHashMap<>();

  public JobSchedulerService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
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

  private int store(String namespace, JobInfo job) {
    int uid = Binder.getCallingUid();
    enforceValidJobRequest(uid, job);
    String ns = validateNamespace(namespace);
    synchronized (jobs) {
      Map<Integer, JobInfo> inNamespace = jobs.computeIfAbsent(ns, k -> new LinkedHashMap<>());
      boolean replacing = inNamespace.containsKey(job.getId());
      int count = 0;
      for (Map<Integer, JobInfo> m : jobs.values()) count += m.size();
      if (!replacing && count >= MAX_JOBS_PER_APP) {
        throw new IllegalStateException("Apps may not schedule more than " + MAX_JOBS_PER_APP + " distinct jobs");
      }
      inNamespace.put(job.getId(), job);
    }
    return RESULT_SUCCESS;
  }

  public int schedule(String namespace, JobInfo job) {
    return store(namespace, job);
  }

  /** enqueue: the job is stored; its work item is not delivered (no job runs). */
  public int enqueue(String namespace, JobInfo job, JobWorkItem work) {
    Objects.requireNonNull(work, "work is null");
    return store(namespace, job);
  }

  public void cancel(String namespace, int jobId) {
    String ns = validateNamespace(namespace);
    synchronized (jobs) {
      Map<Integer, JobInfo> inNamespace = jobs.get(ns);
      if (inNamespace != null) inNamespace.remove(jobId);
    }
  }

  public void cancelAll() {
    synchronized (jobs) {
      jobs.clear();
    }
  }

  public void cancelAllInNamespace(String namespace) {
    String ns = validateNamespace(namespace);
    synchronized (jobs) {
      jobs.remove(ns);
    }
  }

  public ParceledListSlice getAllPendingJobsInNamespace(String namespace) {
    String ns = validateNamespace(namespace);
    synchronized (jobs) {
      Map<Integer, JobInfo> inNamespace = jobs.get(ns);
      return new ParceledListSlice<>(inNamespace == null ? new ArrayList<>() : new ArrayList<>(inNamespace.values()));
    }
  }

  public Map getAllPendingJobs() {
    Map<String, ParceledListSlice> out = new HashMap<>();
    synchronized (jobs) {
      for (Map.Entry<String, Map<Integer, JobInfo>> e : jobs.entrySet()) {
        if (!e.getValue().isEmpty()) out.put(e.getKey(), new ParceledListSlice<>(new ArrayList<>(e.getValue().values())));
      }
    }
    return out;
  }

  public JobInfo getPendingJob(String namespace, int jobId) {
    String ns = validateNamespace(namespace);
    synchronized (jobs) {
      Map<Integer, JobInfo> inNamespace = jobs.get(ns);
      return inNamespace == null ? null : inNamespace.get(jobId);
    }
  }

  public int getPendingJobReason(String namespace, int jobId) {
    validateNamespace(namespace);
    return PENDING_JOB_REASON_UNDEFINED;
  }

  /** getStartedJobs: for the system only (its answer would be empty: nothing runs). */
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
}
