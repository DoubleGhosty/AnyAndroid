package aa.host.services;

import aa.host.Reflect;
import android.app.ActivityManager;
import android.app.HandoffActivityData;
import android.app.IActivityClientController;
import android.app.IActivityTaskManager;
import android.app.IApplicationThread;
import android.app.IRequestFinishCallback;
import android.app.ProfilerInfo;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.PersistableBundle;
import java.util.ArrayDeque;
import java.util.Deque;
import java.util.HashMap;
import java.util.Map;

/**
 * The "activity_task" service (ADR-006 J4, J9): the activity task manager.
 * Manages the activity backstack, its tasks (G3: affinity, NEW_TASK, singleInstance),
 * lifecycle transitions (pause, stop, resume, destroy), and client callbacks through
 * {@link ActivityClient}.
 */
public final class ActivityTaskService extends IActivityTaskManager.Stub {
  private static final int PROCESS_STATE_TOP = 2;
  /** ActivityManager.START_INTENT_NOT_RESOLVED, START_CLASS_NOT_FOUND. */
  private static final int START_INTENT_NOT_RESOLVED = -91, START_CLASS_NOT_FOUND = -92;
  /** ActivityManager.START_SUCCESS, START_DELIVERED_TO_TOP, START_FORWARD_AND_REQUEST_CONFLICT. */
  private static final int START_SUCCESS = 0, START_DELIVERED_TO_TOP = 3, START_FORWARD_AND_REQUEST_CONFLICT = -93;
  /** Intent.FLAG_ACTIVITY_*. */
  private static final int FLAG_ACTIVITY_NO_HISTORY = 0x40000000, FLAG_ACTIVITY_SINGLE_TOP = 0x20000000,
      FLAG_ACTIVITY_NEW_TASK = 0x10000000, FLAG_ACTIVITY_CLEAR_TOP = 0x04000000,
      FLAG_ACTIVITY_FORWARD_RESULT = 0x02000000, FLAG_ACTIVITY_REORDER_TO_FRONT = 0x00020000,
      FLAG_ACTIVITY_CLEAR_TASK = 0x00008000;
  /** ActivityInfo.LAUNCH_*, FLAG_NO_HISTORY. */
  private static final int LAUNCH_MULTIPLE = 0, LAUNCH_SINGLE_TOP = 1, LAUNCH_SINGLE_TASK = 2,
      LAUNCH_SINGLE_INSTANCE = 3, LAUNCH_SINGLE_INSTANCE_PER_TASK = 4, INFO_FLAG_NO_HISTORY = 0x80;
  private static final int RESULT_CANCELED = 0;

  public static final int STATE_INITIALIZING = 0;
  public static final int STATE_STARTED = 1;
  public static final int STATE_RESUMED = 2;
  public static final int STATE_PAUSED = 3;
  public static final int STATE_STOPPING = 4;  // the stop is asked for; the activity has not reported it yet
  public static final int STATE_STOPPED = 5;
  public static final int STATE_DESTROYED = 6;

  public static final class ActivityRecord {
    public final IBinder token;
    public final Intent intent;
    public final ActivityInfo info;
    public int state = STATE_INITIALIZING;
    public boolean finishing = false;

    /** Changes the state: what its uid may do in front follows. */
    void moveTo(int next) {
      state = next;
      ForegroundUids.changed();
    }

    boolean launchedFromHome;  // ActivityRecord.LAUNCH_SOURCE_TYPE_HOME: the launcher's own start
    /** ActivityRecord.resultTo, resultWho, requestCode: who gets this activity's result. */
    ActivityRecord resultTo;
    String resultWho;
    int requestCode = -1;
    /** ActivityRecord.launchedFromPackage, launchedFromUid: who started it (none for the launcher's). */
    String launchedFromPackage;
    int launchedFromUid = -1;
    /** ActivityRecord.results: the ResultInfo waiting for this activity's next resume. */
    java.util.List<Object> results;
    /** ActivityRecord.newIntents: the ReferrerIntent waiting for this activity's next resume. */
    java.util.List<Object> newIntents;
    /** FLAG_ACTIVITY_NO_HISTORY or android:noHistory: finished once something covers it. */
    boolean noHistory;
    /** ActivityRecord.mOrientation: android:screenOrientation, then setRequestedOrientation. */
    int requestedOrientation;
    /** The configuration last sent to the client (getLastReportedConfiguration); null before launch. */
    Object lastConfig;
    /** Its task (ActivityRecord.task). */
    Task task;
    /** A pause was scheduled and not reported yet (state PAUSING). */
    boolean pausing;
    /** ActivityRecord.mSizeConfigurations: what reportSizeConfigurations gave. */
    Object sizeConfigurations;
    /** The IApplicationThread of its process once launched (ActivityRecord.app; null: the first one). */
    Object thread;
    /** Its process is being started: the launch waits for it to attach (ADR-012 M2c). */
    boolean awaitingProcess;
    /** Deaths of its process in a row before it came back (a crash loop past three). */
    int processDeaths;
    /**
     * What it saved as it stopped (setSavedState, mPersistentState): given back if it is launched
     * again in another process; the first is dropped once it is resumed.
     */
    Bundle savedState;
    PersistableBundle persistentState;
    /** Its client reported it resumed since it was last launched (activityResumed). */
    boolean reportedResumed;
    /**
     * ActivityRecord.mEnteringAnimation: it became visible and its client has not been told the
     * enter transition ended (scheduleEnterAnimationComplete).
     */
    boolean enteringAnimation = true;
    /** ActivityRecord.uriPermissions: what intents and results gave it; gone with it. */
    UriGrants.Owner uriPermissions;
    /** ActivityRecord.mOccludesParent: false for a translucent or floating theme; null until read. */
    Boolean occludesParent;

    ActivityRecord(IBinder token, Intent intent, ActivityInfo info) {
      this.token = token;
      this.intent = intent;
      this.info = info;
      this.requestedOrientation = info.screenOrientation;
    }
  }

  private static volatile ActivityTaskService sInstance;
  public static volatile Object sApplicationThread;
  public static volatile PackageService sPackageService;
  /** Prepares the package of another application's activity before it runs here. */
  public static volatile ActivityService sActivityService;
  public static volatile String sPackageName;
  public static volatile Runnable onResumed;
  public static volatile Runnable onStackEmpty;
  /** The task went behind the home screen (BACK on its root activity); there is no home here. */
  public static volatile Runnable onTaskMovedToBack;

  // The history of all tasks, top first: each task's activities are one run of it.
  private final Deque<ActivityRecord> stack = new ArrayDeque<>();
  private boolean movingToBack;
  private final Map<IBinder, ActivityRecord> activities = new HashMap<>();
  private final ActivityClient client = new ActivityClient(this);

  public ActivityTaskService() {
    super(LocalPermissionEnforcer.INSTANCE);
    sInstance = this;
  }

  public static ActivityTaskService getInstance() {
    return sInstance;
  }

  /** enforceCallingPermission(DETECT_SCREEN_CAPTURE), of ActivityManagerService. */
  private static void enforceDetectScreenCapture(String func) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000) return;
    String permission = "android.permission.DETECT_SCREEN_CAPTURE";
    if (((PackageService) android.os.ServiceManager.getService("package")).checkUidPermission(permission, uid) == 0) return;
    throw new SecurityException("Permission Denial: " + func + " from pid=" + Binder.getCallingPid() + ", uid=" + uid
        + " requires " + permission);
  }

  /** Told of the screenshots taken with the device's buttons (reportScreenCaptured): there are none to tell of. */
  @Override
  public void registerScreenCaptureObserver(IBinder activityToken, android.app.IScreenCaptureObserver observer) {
    enforceDetectScreenCapture("registerScreenCaptureObserver");
  }

  @Override
  public void unregisterScreenCaptureObserver(IBinder activityToken, android.app.IScreenCaptureObserver observer) {
    enforceDetectScreenCapture("unregisterScreenCaptureObserver");
  }

  @Override
  public IActivityClientController getActivityClientController() {
    return client;
  }

  /**
   * Pushes the initial activity token created by the launcher onto the stack: the launcher plays
   * the home screen's part. Static: a public instance method of a binder service must override
   * the framework's interface (ServicesProbe).
   */
  public static void recordInitialActivity(IBinder token, Intent intent, ActivityInfo info, Object thread) {
    ActivityTaskService service = sInstance;
    if (service == null) return;
    synchronized (service) {
      ActivityRecord rec = new ActivityRecord(token, intent, info);
      // The launcher schedules its launch and resume at once: RESUMED, as resumeTopActivity
      // sets it when it schedules the resume (not when the client reports it).
      rec.moveTo(STATE_RESUMED);
      rec.launchedFromHome = true;
      // The launcher runs it in the process it launched it in: the first one whatever its
      // android:process (ADR-012 M2c), or the application's main process (M2e).
      rec.thread = thread;
      rec.task = service.new Task(affinityOf(info), info.launchMode == LAUNCH_SINGLE_INSTANCE);
      service.stack.push(rec);
      service.activities.put(token, rec);
      // The display turns to the activity's orientation before its launch (the caller builds
      // the launch's configuration after this).
      service.updateRotation();
      rec.lastConfig = DisplayService.displayConfiguration();
    }
  }

  /**
   * The activity a start resolves to and what its intent gives it (ActivityStarter.Request
   * .resolveActivity, intentGrants): found before the lock, as a provider may have to be asked.
   */
  private static final class Resolved {
    final ActivityInfo info;
    final int callingUid;
    final UriGrants.Needed intentGrants;

    Resolved(ActivityInfo info, int callingUid, UriGrants.Needed intentGrants) {
      this.info = info;
      this.callingUid = callingUid;
      this.intentGrants = intentGrants;
    }
  }

  private Resolved resolve(Intent intent, String resolvedType, int callingUid) {
    ActivityInfo info = resolveActivity(intent, resolvedType, callingUid);
    UriGrants.Needed grants = info == null || sActivityService == null ? null
        : sActivityService.uriGrants().checkGrantFromIntent(intent, callingUid, info.packageName);
    return new Resolved(info, callingUid, grants);
  }

  /** getUriPermissionsLocked, then grantUriPermissionUncheckedFromIntent. */
  private static void grantTo(ActivityRecord rec, UriGrants.Needed needed) {
    if (needed == null) return;
    UriGrants grants = sActivityService.uriGrants();
    if (rec.uriPermissions == null) rec.uriPermissions = grants.newOwner();
    grants.grant(needed, rec.uriPermissions);
  }

  /** getUriPermissionOwnerForActivity: holds what the activity was given, and goes with it; null for an unknown one. */
  static UriGrants.Owner uriPermissionOwner(IBinder token) {
    ActivityTaskService service = sInstance;
    synchronized (service) {
      ActivityRecord r = service.activities.get(token);
      if (r == null) return null;
      if (r.uriPermissions == null) r.uriPermissions = sActivityService.uriGrants().newOwner();
      return r.uriPermissions;
    }
  }

  /** removeUriPermissionsLocked: the activity left the history. */
  private static void removeUriPermissions(ActivityRecord rec) {
    if (rec == null || rec.uriPermissions == null) return;
    rec.uriPermissions.removeUriPermissions();
    rec.uriPermissions = null;
  }

  @Override
  public int startActivity(IApplicationThread caller, String callingPackage, String callingFeatureId, Intent intent,
      String resolvedType, IBinder resultTo, String resultWho, int requestCode, int flags, ProfilerInfo profilerInfo,
      Bundle options) {
    if (intent == null) return START_INTENT_NOT_RESOLVED;
    return startResolved(callingPackage, intent, resolve(intent, resolvedType, Binder.getCallingUid()), resultTo,
        resultWho, requestCode);
  }

  /**
   * ActivityTaskManagerService.startActivityAsCaller: an activity that stands between two others (the share sheet, "Open with")
   * starts the one chosen on behalf of the application that started it, which gives it its own rights on a Uri.
   */
  @Override
  public int startActivityAsCaller(IApplicationThread caller, String callingPackage, Intent intent, String resolvedType,
      IBinder resultTo, String resultWho, int requestCode, int flags, ProfilerInfo profilerInfo, Bundle options,
      boolean ignoreTargetSecurity, int userId) {
    if (resultTo == null) throw new SecurityException("Must be called from an activity");
    int uid = Binder.getCallingUid();
    String targetPackage;
    int targetUid;
    synchronized (this) {
      ActivityRecord source = activities.get(resultTo);
      if (source == null) throw new SecurityException("Called with bad activity token: " + resultTo);
      if (sPackageService.checkUidPermission("android.permission.START_ACTIVITY_AS_CALLER", uid) != 0) {
        if (!"android".equals(source.info.packageName)) {
          throw new SecurityException("Must be called from an activity that is declared in the android package");
        }
        if (uid % 100000 != 1000 && uid != source.launchedFromUid) {
          throw new SecurityException("Calling activity in uid " + uid + " must be system uid or original calling uid "
              + source.launchedFromUid);
        }
      }
      targetPackage = source.launchedFromPackage;
      targetUid = source.launchedFromUid;
    }
    if (ignoreTargetSecurity) {
      if (intent.getComponent() == null) throw new SecurityException("Component must be specified with ignoreTargetSecurity");
      if (intent.getSelector() != null) throw new SecurityException("Selector not allowed with ignoreTargetSecurity");
    }
    return startResolved(targetPackage, intent, resolve(intent, resolvedType, targetUid), resultTo, resultWho, requestCode);
  }

  private synchronized int startResolved(
      String callingPackage,
      Intent intent,
      Resolved resolved,
      IBinder resultTo,
      String resultWho,
      int requestCode) {
    launchingPackage = callingPackage;
    launchingUid = resolved.callingUid;
    launchingGrants = resolved.intentGrants;
    ActivityInfo info = resolved.info;
    if (info == null) {
      // Instrumentation.checkStartActivityResult turns both into ActivityNotFoundException.
      return intent.getComponent() != null ? START_CLASS_NOT_FOUND : START_INTENT_NOT_RESOLVED;
    }
    // ActivityTaskSupervisor.resolveActivity: the target found is stored in the intent, it is not looked for again.
    intent = new Intent(intent);
    intent.setComponent(new android.content.ComponentName(info.applicationInfo.packageName, info.name));
    // An activity of another package (a system application's): it runs in this process, on
    // the main thread, with its package's Application, uid and data, as its providers do.
    // In its own process (ADR-012 M2d), it is prepared there by bindApplication.
    ActivityService activityService = sActivityService;
    if (activityService != null && !inOwnProcess(info)) activityService.preparePackage(info.applicationInfo);
    int launchFlags = intent.getFlags();
    int launchMode = info.launchMode;
    boolean singleTaskLike = launchMode == LAUNCH_SINGLE_TASK || launchMode == LAUNCH_SINGLE_INSTANCE
        || launchMode == LAUNCH_SINGLE_INSTANCE_PER_TASK;
    // ActivityStarter.executeRequest: who gets the result, FLAG_ACTIVITY_FORWARD_RESULT passing it on.
    ActivityRecord source = resultTo == null ? null : activities.get(resultTo);
    ActivityRecord resultRecord = null;
    String who = resultWho;
    int code = requestCode;
    if ((launchFlags & FLAG_ACTIVITY_FORWARD_RESULT) != 0 && source != null) {
      if (requestCode >= 0) return START_FORWARD_AND_REQUEST_CONFLICT;
      resultRecord = source.resultTo;
      who = source.resultWho;
      code = source.requestCode;
      source.resultTo = null;
    } else if (source != null && requestCode >= 0 && !source.finishing) {
      resultRecord = source;
    }
    // computeLaunchingTaskFlags: no source activity (a pending intent, a context), a
    // singleInstance source, or a singleTask/singleInstance activity: a new task is asked for.
    if (source == null || source.task.singleInstance || singleTaskLike) launchFlags |= FLAG_ACTIVITY_NEW_TASK;
    // The task it goes into: getReusableTask with FLAG_ACTIVITY_NEW_TASK, else the source's.
    Task target;
    if ((launchFlags & FLAG_ACTIVITY_NEW_TASK) != 0) {
      target = reusableTask(info, launchFlags);
    } else {
      target = source != null ? source.task : frontTask();
    }
    // sendNewTaskResultRequestIfNeeded: a result across tasks is cancelled at once.
    if (resultRecord != null && (target == null || target != resultRecord.task)) {
      sendResult(resultRecord, who, code, RESULT_CANCELED, null);
      resultRecord = null;
    }
    if (target != null && target != frontTask()) bringTaskToFront(target);
    // recycleTask: the reused task's root started again with the same intent only brings it to front.
    if (target != null && (launchFlags & FLAG_ACTIVITY_NEW_TASK) != 0 && !singleTaskLike
        && (launchFlags & (FLAG_ACTIVITY_CLEAR_TASK | FLAG_ACTIVITY_CLEAR_TOP)) == 0) {
      ActivityRecord root = target.root();
      ActivityRecord taskTop = target.top();
      boolean singleTop = (launchFlags & FLAG_ACTIVITY_SINGLE_TOP) != 0 || launchMode == LAUNCH_SINGLE_TOP;
      if (root != null && sameComponent(root.info, info) && intent.filterEquals(root.intent)
          && !(singleTop && taskTop != null && sameComponent(taskTop.info, info))) {
        switchTop();
        return START_TASK_TO_FRONT;
      }
    }
    ActivityRecord top = topNonFinishing();
    // deliverToCurrentTopIfNeeded: singleTop on the same activity at the top.
    if (top != null && target != null && top.task == target && sameComponent(top.info, info)
        && ((launchFlags & FLAG_ACTIVITY_SINGLE_TOP) != 0 || launchMode == LAUNCH_SINGLE_TOP)) {
      if (resultRecord != null) sendResult(resultRecord, who, code, RESULT_CANCELED, null);
      deliverNewIntent(top, intent, callingPackage, resolved.intentGrants);
      switchTop();
      return START_DELIVERED_TO_TOP;
    }
    // complyActivityFlags, in the target task.
    if (target != null && (launchFlags & (FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TASK))
        == (FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TASK)) {
      // performClearTaskForReuse: every activity of the task goes, then the new one starts.
      ActivityRecord next = addRecord(intent, info, launchFlags, resultRecord, who, code, target);
      for (ActivityRecord r : new java.util.ArrayList<>(stack)) {
        if (r != next && r.task == target) finishQuietly(r, RESULT_CANCELED, null);
      }
      switchTop();
      return START_SUCCESS;
    }
    if (target != null && ((launchFlags & FLAG_ACTIVITY_CLEAR_TOP) != 0 || singleTaskLike)) {
      ActivityRecord found = findInHistory(info, target);
      if (found != null) {
        // Task.performClearTop: the activities above it finish; a standard activity without
        // FLAG_ACTIVITY_SINGLE_TOP finishes too and is started again.
        for (ActivityRecord r : new java.util.ArrayList<>(stack)) {
          if (r == found) break;
          if (!r.finishing && r.task == target) finishQuietly(r, RESULT_CANCELED, null);
        }
        boolean recreate = launchMode == LAUNCH_MULTIPLE && (launchFlags & FLAG_ACTIVITY_SINGLE_TOP) == 0;
        if (!recreate) {
          if (resultRecord != null) sendResult(resultRecord, who, code, RESULT_CANCELED, null);
          deliverNewIntent(found, intent, callingPackage, resolved.intentGrants);
          switchTop();
          return START_DELIVERED_TO_TOP;
        }
        ActivityRecord next = addRecord(intent, info, launchFlags, resultRecord, who, code, target);
        finishQuietly(found, RESULT_CANCELED, null);
        switchTop();
        return START_SUCCESS;
      }
    } else if (target != null && (launchFlags & FLAG_ACTIVITY_REORDER_TO_FRONT) != 0) {
      ActivityRecord found = findInHistory(info, target);
      if (found != null) {
        // Task.moveActivityToFront, then deliverNewIntent.
        if (found != stack.peek()) {
          stack.remove(found);
          stack.push(found);
        }
        // The resumed activity's pause is scheduled before the new intent (resumeTopActivity
        // after moveActivityToFront); without one, the intent waits for the resume.
        boolean pauseFirst = false;
        for (ActivityRecord r : stack) if (r != found && r.state == STATE_RESUMED) pauseFirst = true;
        if (pauseFirst) switchTop();
        if (resultRecord != null) sendResult(resultRecord, who, code, RESULT_CANCELED, null);
        deliverNewIntent(found, intent, callingPackage, resolved.intentGrants);
        if (!pauseFirst) switchTop();
        return START_SUCCESS;
      }
    }
    addRecord(intent, info, launchFlags, resultRecord, who, code, target);
    switchTop();
    return START_SUCCESS;
  }

  /**
   * resumeTopActivity after the history changed: the activity still resumed elsewhere pauses
   * first (its pause resumes the new top); with none, the top starts or resumes at once.
   */
  private void switchTop() {
    if (startingSeveral) return;
    ActivityRecord top = stack.peek();
    if (top == null || top.state == STATE_RESUMED && !top.pausing) return;
    for (ActivityRecord r : stack) {
      if (r == top || r.state != STATE_RESUMED) continue;
      if (!r.pausing) pauseActivity(r, r.finishing);
      return;  // its pause resumes the top
    }
    resumeTop();
  }

  // --- Tasks (G3) --------------------------------------------------------------------------------

  /**
   * A task (Task, android-17.0.0_r1): its id, the affinity of its root (rootAffinity), and
   * whether its root is a singleInstance activity (nothing else ever goes in it). Its activities
   * are a contiguous run of {@link #stack}, the tasks' z-order.
   */
  final class Task {
    final int taskId;
    final String rootAffinity;
    final boolean singleInstance;
    /**
     * WindowContainer.mRemoteToken: the task's WindowContainerToken, which TaskInfo.token carries
     * (a Binder of its own: written to a Parcel, a TaskInfo for another process needs one).
     */
    final Object remoteToken = Reflect.newInstance(Reflect.type("android.window.WindowContainerToken"),
        Reflect.callStatic(Reflect.type("android.window.IWindowContainerToken$Stub"), "asInterface", new Binder()));

    Task(String affinity, boolean singleInstance) {
      this.taskId = nextTaskId++;
      this.rootAffinity = affinity;
      this.singleInstance = singleInstance;
    }

    /** The bottom live activity (getRootActivity). */
    ActivityRecord root() {
      ActivityRecord root = null;
      for (ActivityRecord r : stack) if (r.task == this && !r.finishing) root = r;
      return root;
    }

    ActivityRecord top() {
      for (ActivityRecord r : stack) if (r.task == this && !r.finishing) return r;
      return null;
    }

    int size() {
      int n = 0;
      for (ActivityRecord r : stack) if (r.task == this && !r.finishing) n++;
      return n;
    }
  }

  /** Task ids, as ActivityTaskSupervisor.getNextTaskIdForUser hands them out. */
  private int nextTaskId = 1;

  private Task frontTask() {
    ActivityRecord top = topNonFinishing();
    return top != null ? top.task : null;
  }

  /** The tasks from the front, each once. */
  private java.util.List<Task> tasksInOrder() {
    java.util.List<Task> tasks = new java.util.ArrayList<>();
    for (ActivityRecord r : stack) if (!r.finishing && !tasks.contains(r.task)) tasks.add(r.task);
    return tasks;
  }

  /** Intent.FLAG_ACTIVITY_MULTIPLE_TASK; ActivityManager.START_TASK_TO_FRONT. */
  private static final int FLAG_ACTIVITY_MULTIPLE_TASK = 0x08000000, START_TASK_TO_FRONT = 2;

  /**
   * ActivityStarter.getReusableTask: a singleInstance activity's own task (its instance), or
   * the task whose root affinity is the activity's (RootWindowContainer.findTask), never a
   * singleInstance one; none with FLAG_ACTIVITY_MULTIPLE_TASK for an ordinary activity.
   */
  private Task reusableTask(ActivityInfo info, int launchFlags) {
    if (info.launchMode == LAUNCH_SINGLE_INSTANCE) {
      for (Task t : tasksInOrder()) {
        ActivityRecord root = t.root();
        if (t.singleInstance && root != null && sameComponent(root.info, info)) return t;
      }
      return null;
    }
    boolean singleTaskLike = info.launchMode == LAUNCH_SINGLE_TASK
        || info.launchMode == LAUNCH_SINGLE_INSTANCE_PER_TASK;
    if ((launchFlags & FLAG_ACTIVITY_MULTIPLE_TASK) != 0 && !singleTaskLike) return null;
    String affinity = affinityOf(info);
    for (Task t : tasksInOrder()) {
      if (!t.singleInstance && affinity != null && affinity.equals(t.rootAffinity)) return t;
    }
    return null;
  }

  /** ActivityInfo.taskAffinity: the package's name unless android:taskAffinity says otherwise. */
  private static String affinityOf(ActivityInfo info) {
    return info.taskAffinity != null ? info.taskAffinity : info.packageName;
  }

  /** Task.moveToFront: its activities, in their order, go on top of the history. */
  private void bringTaskToFront(Task task) {
    java.util.List<ActivityRecord> mine = new java.util.ArrayList<>();
    for (ActivityRecord r : stack) if (r.task == task) mine.add(r);
    stack.removeAll(mine);
    for (int i = mine.size() - 1; i >= 0; i--) stack.push(mine.get(i));
  }

  /** Task.moveToBack: its activities, in their order, go under all the others. */
  private void sendTaskToBack(Task task) {
    java.util.List<ActivityRecord> mine = new java.util.ArrayList<>();
    for (ActivityRecord r : stack) if (r.task == task) mine.add(r);
    stack.removeAll(mine);
    for (ActivityRecord r : mine) stack.addLast(r);
  }

  /** ActivityTaskManagerInternal.startActivityInPackage: a pending intent sent as its creator. */
  int startActivityInPackage(String packageName, int uid, Intent intent, String resolvedType, IBinder resultTo,
      String resultWho, int requestCode) {
    return startResolved(packageName, intent, resolve(intent, resolvedType, uid), resultTo, resultWho, requestCode);
  }

  /** ActivityTaskManagerInternal.startActivitiesInPackage: a pending intent of several activities, as its creator. */
  int startActivitiesInPackage(String packageName, int uid, Intent[] intents, String[] resolvedTypes) {
    return startActivities(packageName, uid, intents, resolvedTypes, null);
  }

  /** ActivityTaskManagerService.startActivities: Activity.startActivities, Context.startActivities, TaskStackBuilder. */
  @Override
  public int startActivities(IApplicationThread caller, String callingPackage, String callingFeatureId,
      Intent[] intents, String[] resolvedTypes, IBinder resultTo, Bundle options, int userId) {
    return startActivities(callingPackage, Binder.getCallingUid(), intents, resolvedTypes, resultTo);
  }

  /**
   * ActivityStartController.startActivities: each intent is started from the activity of the one before it when that
   * activity belongs to the caller, else from the caller's in a new task. Only the last one is shown: the pause of the
   * activity in front is still under way when the others are added; they start when it finishes, as the history below
   * it. An intent that fails stops there, the ones before it stay.
   */
  private int startActivities(String callingPackage, int callingUid, Intent[] intents, String[] resolvedTypes,
      IBinder resultTo) {
    if (intents == null) throw new NullPointerException("intents is null");
    if (resolvedTypes == null) throw new NullPointerException("resolvedTypes is null");
    if (intents.length != resolvedTypes.length) {
      throw new IllegalArgumentException("intents are length different than resolvedTypes");
    }
    for (Intent intent : intents) {
      if (intent != null && intent.hasFileDescriptors()) {
        throw new IllegalArgumentException("File descriptors passed in Intent");
      }
    }
    Resolved[] resolved = new Resolved[intents.length];
    for (int i = 0; i < intents.length; i++) {
      if (intents[i] != null) resolved[i] = resolve(intents[i], resolvedTypes[i], callingUid);
    }
    return startSeveral(callingPackage, callingUid, intents, resolved, resultTo);
  }

  private synchronized int startSeveral(String callingPackage, int callingUid, Intent[] intents, Resolved[] resolved,
      IBinder resultTo) {
    IBinder source = resultTo;
    boolean newTask = false;
    startingSeveral = true;
    try {
      for (int i = 0; i < intents.length; i++) {
        if (intents[i] == null) continue;  // ArrayUtils.filterNotNull
        Intent intent = new Intent(intents[i]);
        if (newTask) intent.addFlags(FLAG_ACTIVITY_NEW_TASK);
        int result = startResolved(callingPackage, intent, resolved[i], source, null, -1);
        if (result < START_SUCCESS) return result;
        ActivityRecord started = topNonFinishing();
        boolean own = started != null && started.info.applicationInfo.uid == callingUid;
        source = own ? started.token : resultTo;
        newTask = !own;
      }
    } finally {
      startingSeveral = false;
      switchTop();
    }
    return START_SUCCESS;
  }

  /** Several activities are being started (startActivities): the top is only resumed after the last one. */
  private boolean startingSeveral;

  /** ActivityTaskManagerInternal.sendActivityResult: an activity result pending intent was sent. */
  void sendActivityResult(IBinder token, String resultWho, int requestCode, int resultCode, Intent data,
      int callingUid) {
    String target;
    synchronized (this) {
      ActivityRecord r = activities.get(token);
      if (r == null) return;
      target = r.info.packageName;
    }
    UriGrants.Needed grants = sActivityService.uriGrants().checkGrantFromIntent(data, callingUid, target);
    synchronized (this) {
      ActivityRecord r = activities.get(token);
      if (r == null) return;
      grantTo(r, grants);
      sendResult(r, resultWho, requestCode, resultCode, data);
    }
  }

  /** The pending intents of the activity service, for startActivityIntentSender. */
  static volatile PendingIntentController sIntentSenders;

  /** ActivityTaskManagerService.startActivityIntentSender: Activity.startIntentSenderForResult. */
  @Override
  public int startActivityIntentSender(IApplicationThread caller, android.content.IIntentSender target,
      IBinder allowlistToken, Intent fillInIntent, String resolvedType, IBinder resultTo, String resultWho,
      int requestCode, int flagsMask, int flagsValues, Bundle bOptions) {
    if (fillInIntent != null && fillInIntent.hasFileDescriptors()) {
      throw new IllegalArgumentException("File descriptors passed in Intent");
    }
    if (!(target instanceof PendingIntentController.Record) || sIntentSenders == null) {
      throw new IllegalArgumentException("Bad PendingIntent object");
    }
    return sIntentSenders.send((PendingIntentController.Record) target, 0, fillInIntent, resolvedType, resultTo,
        resultWho, requestCode, flagsMask, flagsValues);
  }

  /** A new ActivityRecord on top of its task (a new one when null), the task in front. */
  /** The calling package of the start in progress (startActivity, startActivities), for addRecord. */
  private String launchingPackage;
  /** Its caller's uid (the creator's for a pending intent), and what its intent gives the activity. */
  private int launchingUid;
  private UriGrants.Needed launchingGrants;

  private ActivityRecord addRecord(Intent intent, ActivityInfo info, int launchFlags, ActivityRecord resultTo,
      String resultWho, int requestCode, Task task) {
    ActivityRecord next = new ActivityRecord(new Binder(), intent, info);
    next.launchedFromPackage = launchingPackage;
    next.launchedFromUid = launchingUid;
    grantTo(next, launchingGrants);
    if (task == null) task = new Task(affinityOf(info), info.launchMode == LAUNCH_SINGLE_INSTANCE);
    if (task != frontTask() && !stack.isEmpty()) bringTaskToFront(task);
    next.task = task;
    next.noHistory = (launchFlags & FLAG_ACTIVITY_NO_HISTORY) != 0 || (info.flags & INFO_FLAG_NO_HISTORY) != 0;
    if (resultTo != null) {
      sPackageService.grantImplicitAccess(info.applicationInfo.uid, resultTo.info.applicationInfo.uid);
      next.resultTo = resultTo;
      next.resultWho = resultWho;
      next.requestCode = requestCode;
    }
    activities.put(next.token, next);
    stack.push(next);
    return next;
  }

  private ActivityRecord topNonFinishing() {
    for (ActivityRecord r : stack) if (!r.finishing) return r;
    return null;
  }

  /** Task.findActivityInHistory: the topmost live instance of the activity in the task. */
  private ActivityRecord findInHistory(ActivityInfo info, Task task) {
    for (ActivityRecord r : stack) if (!r.finishing && r.task == task && sameComponent(r.info, info)) return r;
    return null;
  }

  private static boolean sameComponent(ActivityInfo a, ActivityInfo b) {
    return a.name.equals(b.name) && a.packageName.equals(b.packageName);
  }

  /** Whether another activity than `except` is resumed: its pause will start or resume the top. */
  private boolean anyResumedOrPausing(ActivityRecord except) {
    for (ActivityRecord r : stack) if (r != except && r.state == STATE_RESUMED) return true;
    return false;
  }

  /**
   * ActivityRecord.finishIfPossible during a start: the result goes to who asked for it; a
   * resumed activity pauses first (its pause resumes the new top), the others are destroyed
   * at once, without resuming anything under them.
   */
  private void finishQuietly(ActivityRecord rec, int resultCode, Intent resultData) {
    rec.finishing = true;
    if (rec.resultTo != null && !rec.resultTo.finishing) {
      addResult(rec.resultTo, rec.resultWho, rec.requestCode, resultCode, resultData);
      rec.resultTo = null;
    }
    if (rec.state == STATE_RESUMED) {
      pauseActivity(rec, true);
      return;
    }
    stack.remove(rec);
    if (rec.state < STATE_STOPPING) stopActivity(rec);
    destroyActivity(rec);
  }

  private static void addResult(ActivityRecord to, String who, int requestCode, int resultCode, Intent data) {
    Object result = Reflect.newInstance(Reflect.type("android.app.ResultInfo"), who, requestCode, resultCode, data,
        new Binder());
    if (to.results == null) to.results = new java.util.ArrayList<>();
    to.results.add(result);
  }

  /** ActivityRecord.sendResult: at once to a resumed activity, otherwise at its next resume. */
  private void sendResult(ActivityRecord to, String who, int requestCode, int resultCode, Intent data) {
    if (to.state == STATE_RESUMED && threadOf(to) != null) {
      java.util.List<Object> list = new java.util.ArrayList<>();
      list.add(Reflect.newInstance(Reflect.type("android.app.ResultInfo"), who, requestCode, resultCode, data,
          new Binder()));
      schedule(to, Reflect.newInstance(Reflect.type("android.app.servertransaction.ActivityResultItem"), to.token, list));
      return;
    }
    addResult(to, who, requestCode, resultCode, data);
  }

  /** ActivityRecord.getFilteredReferrer: who it comes from, unless the activity does not see that package. */
  private static String filteredReferrer(ActivityRecord rec, String referrer) {
    return referrer != null && sPackageService.uidSees(rec.info.applicationInfo.uid, referrer) ? referrer : null;
  }

  /**
   * ActivityRecord.deliverNewIntentLocked: onNewIntent at once for a resumed or paused activity
   * (resumed again after it), otherwise kept for its next resume.
   */
  private void deliverNewIntent(ActivityRecord rec, Intent intent, String referrer, UriGrants.Needed grants) {
    grantTo(rec, grants);
    Object ri = Reflect.newInstance(Reflect.type("com.android.internal.content.ReferrerIntent"), new Intent(intent),
        filteredReferrer(rec, referrer));
    if ((rec.state == STATE_RESUMED || rec.state == STATE_PAUSED) && threadOf(rec) != null) {
      java.util.List<Object> list = new java.util.ArrayList<>();
      list.add(ri);
      schedule(rec, Reflect.newInstance(Reflect.type("android.app.servertransaction.NewIntentItem"), rec.token, list,
          rec.state == STATE_RESUMED));
      return;
    }
    if (rec.newIntents == null) rec.newIntents = new java.util.ArrayList<>();
    rec.newIntents.add(ri);
  }

  /** A transaction of one item for the process of `rec`. */
  private void schedule(ActivityRecord rec, Object item) {
    scheduleOn(threadOf(rec), item);
  }

  private static void scheduleOn(Object thread, Object item) {
    if (thread == null) return;
    Object transaction = Reflect.newInstance(Reflect.type("android.app.servertransaction.ClientTransaction"), thread);
    Reflect.call(transaction, "addTransactionItem", item);
    Reflect.call(thread, "scheduleTransaction", transaction);
  }

  /** resumeTopActivity for the new top: started when it never ran, resumed otherwise. */
  private void resumeTop() {
    ActivityRecord top = stack.peek();
    if (top == null || top.state == STATE_RESUMED) return;
    if (top.state == STATE_INITIALIZING) {
      launchAndResume(top);
    } else {
      resumeActivity(top);
    }
  }

  /**
   * The activity an intent starts: its component, else the one resolved with the intent's MIME
   * type (resolvedType, computed by Instrumentation through the content provider of its data, as
   * ActivityStarter passes it to PackageManagerService.resolveIntent).
   */
  private ActivityInfo resolveActivity(Intent intent, String resolvedType, int callingUid) {
    return sPackageService == null ? null : sPackageService.activityToStart(intent, resolvedType, callingUid);
  }

  void onActivityPaused(IBinder token) {
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      if (rec != null) {
        rec.moveTo(STATE_PAUSED);
        rec.pausing = false;
      }
      if (rec != null && rec.finishing) {
        stack.remove(rec);
        resumeTop();
        stopActivity(rec);
        destroyActivity(rec);
        if (stack.isEmpty()) {
          Runnable empty = onStackEmpty;
          if (empty != null) empty.run();
        }
      } else if (movingToBack && rec != null && rec == stack.peekLast()) {
        stopActivity(rec);  // the task is behind the home screen: no longer visible
      } else {
        ActivityRecord top = stack.peek();
        if (top != null && top != rec) resumeTop();  // the started, or reordered, activity
      }
    }
  }

  void onActivityResumed(IBinder token) {
    Object enterAnimationThread = null;
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      if (rec != null && !rec.finishing) rec.moveTo(STATE_RESUMED);
      if (rec != null) {
        rec.reportedResumed = true;
        rec.savedState = null;  // activityResumedLocked
      }
      // ActivityRecord.activityResumedLocked: scheduleEnterAnimationCompleteIfNeeded. There is no
      // transition animation here: its enter "animation" is over once it is resumed.
      if (rec != null && rec.enteringAnimation && !rec.finishing) {
        enterAnimationThread = threadOf(rec);
        if (enterAnimationThread != null) rec.enteringAnimation = false;
      }
      // An activity finishing before it was ever shown (finish() in onCreate) hides nothing:
      // the activities under it are not stopped (they only stop once another one is visible).
      // Those above the topmost activity that occludes its parent stay visible, paused
      // (TaskFragment.getVisibility: a translucent or floating activity lets the one under it show).
      // Those above the resumed one are not hidden by it: brought to the front since (its report comes
      // after the startActivity of its onResume), the top one waits for its pause to resume.
      boolean covered = false;
      for (ActivityRecord r : rec != null && rec.finishing ? new ArrayDeque<ActivityRecord>() : stack) {
        boolean hidden = covered;
        if (!r.finishing && occludesParent(r)) covered = true;
        if (!hidden) continue;
        if (r != rec && r.state == STATE_PAUSED && !r.finishing) {
          if (r.noHistory) {
            // TaskFragment: a no-history activity that stops is finished instead.
            pendingNoHistory.add(r);
            continue;
          }
          stopActivity(r);
        }
      }
    }
    synchronized (this) {
      for (ActivityRecord r : pendingNoHistory) finishQuietly(r, RESULT_CANCELED, null);
      pendingNoHistory.clear();
    }
    if (enterAnimationThread != null) {
      try {
        Reflect.call(enterAnimationThread, "scheduleEnterAnimationComplete", token);
      } catch (RuntimeException e) {
        System.err.println("W/ActivityTaskManager: scheduleEnterAnimationComplete failed for " + token + " e=" + e);
      }
    }
    Runnable r = onResumed;
    if (r != null) r.run();
  }

  private final java.util.List<ActivityRecord> pendingNoHistory = new java.util.ArrayList<>();

  void onActivityStopped(IBinder token, Bundle state, PersistableBundle persistentState) {
    boolean movedToBack;
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      // ActivityRecord.activityStopped: resumed again since the stop was asked for, it is not stopped.
      if (rec != null && rec.state != STATE_STOPPING) {
        System.err.println("I/ActivityTaskManager: Activity reported stop, but no longer stopping: " + rec.info.name);
        return;
      }
      if (rec != null) {
        rec.moveTo(STATE_STOPPED);
        if (persistentState != null) rec.persistentState = persistentState;
        if (state != null) rec.savedState = state;
      }
      movedToBack = movingToBack && rec != null && rec == stack.peekLast();
      if (movedToBack) movingToBack = false;
    }
    Runnable back = onTaskMovedToBack;
    if (movedToBack && back != null) back.run();
  }

  /**
   * ActivityClientController.shouldMoveTaskToBack (android-17.0.0_r1): BACK on the last activity
   * of the task, its base activity, started from the home screen with a main intent, moves the
   * task to the back instead of finishing the activity.
   */
  private synchronized boolean shouldMoveTaskToBack(IBinder token) {
    ActivityRecord r = activities.get(token);
    if (r == null) return false;
    ActivityRecord root = r.task.root();
    return r == root && r.task.top() == r && root.launchedFromHome && isMainIntent(root.intent);
  }

  /** ActivityRecord.isMainIntent. */
  private static boolean isMainIntent(Intent intent) {
    return "android.intent.action.MAIN".equals(intent.getAction())
        && intent.hasCategory("android.intent.category.LAUNCHER") && intent.getCategories().size() == 1
        && intent.getData() == null && intent.getType() == null;
  }

  /**
   * moveActivityTaskToBackInner: the task goes under the others, the next one resumes; when it
   * is the only one, the home screen comes in front, the activity pauses then stops.
   */
  private synchronized void moveTaskToBack(IBinder token) {
    ActivityRecord rec = activities.get(token);
    if (rec == null || movingToBack) return;
    if (tasksInOrder().size() > 1) {
      sendTaskToBack(rec.task);
      switchTop();
      return;
    }
    movingToBack = true;
    if (rec.state == STATE_RESUMED) {
      pauseActivity(rec, false);
    } else if (rec.state == STATE_PAUSED) {
      stopActivity(rec);
    }
  }

  void onActivityDestroyed(IBinder token) {
    synchronized (this) {
      removeUriPermissions(activities.remove(token));
    }
  }

  boolean doFinishActivity(IBinder token, int resultCode, Intent resultData) {
    return doFinishActivity(token, resultCode, resultData, null);
  }

  /**
   * ActivityClientController.finishActivity (collectGrants): the caller gives the activity that
   * asked the URIs of its result, checked before the lock (the provider may have to be asked).
   */
  boolean finishWithResult(IBinder token, int resultCode, Intent resultData) {
    String target;
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      target = rec == null || rec.resultTo == null ? null : rec.resultTo.info.packageName;
    }
    UriGrants.Needed grants = resultData == null || target == null ? null
        : sActivityService.uriGrants().checkGrantFromIntent(resultData, Binder.getCallingUid(), target);
    return doFinishActivity(token, resultCode, resultData, grants);
  }

  private boolean doFinishActivity(IBinder token, int resultCode, Intent resultData, UriGrants.Needed grants) {
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      if (rec == null) return false;
      if (rec.finishing) return true;
      rec.finishing = true;
      // ActivityRecord.finishActivityResults then addResultLocked on the activity that asked.
      if (rec.resultTo != null && !rec.resultTo.finishing) {
        grantTo(rec.resultTo, grants);
        addResult(rec.resultTo, rec.resultWho, rec.requestCode, resultCode, resultData);
        rec.resultTo = null;
      }
      if (rec.state == STATE_RESUMED) {
        pauseActivity(rec, true);
      } else {
        stack.remove(rec);
        resumeTop();
        stopActivity(rec);
        destroyActivity(rec);
        if (stack.isEmpty()) {
          Runnable empty = onStackEmpty;
          if (empty != null) empty.run();
        }
      }
      return true;
    }
  }

  // --- Processes of the activities (ADR-012 M2c) -----------------------------------------------

  /**
   * Whether the activity runs in a process of the application other than its first: its
   * android:process. Activities of other packages still run in the first process (M2d).
   */
  private static boolean inOwnProcess(ActivityInfo info) {
    ActivityService as = sActivityService;
    if (as == null || !aa.host.Processes.enabled() || info.processName == null || info.applicationInfo == null) {
      return false;
    }
    if (!as.ownsPackage(info.packageName)) {
      // Another package's activity runs in that package's process (M2d), started with its APK and uid, as its services
      // do: "system:ui" for the platform's (ResolverActivity).
      return !"system".equals(info.processName);
    }
    // With a system_server of its own (M2e), the main process is a child like the others.
    return aa.host.Processes.systemServer() || !info.processName.equals(info.applicationInfo.processName);
  }

  /** The process of the top activity (its android:process), null with none. */
  public static String topProcessName() {
    ActivityTaskService service = sInstance;
    if (service == null) return null;
    synchronized (service) {
      ActivityRecord top = service.stack.peek();
      return top == null ? null : top.info.processName;
    }
  }

  /** Runs `work` once the process `name` of `packageName` is attached (started if needed). */
  public static void whenProcessAttached(String name, String packageName, Runnable work, Runnable failed) {
    sActivityService.processes().whenAttached(name, packageName, work, failed);
  }

  /** The IApplicationThread of the application's process `name`, null if it is not attached. */
  public static Object processThread(String name) {
    return sActivityService.processes().thread(name);
  }

  /** The IApplicationThread of the activity's process (ActivityRecord.app.getThread); null: not attached. */
  private static Object threadOf(ActivityRecord rec) {
    if (rec.thread != null) return rec.thread;
    if ((rec.launchedFromHome && !aa.host.Processes.systemServer()) || !inOwnProcess(rec.info)) return sApplicationThread;
    return sActivityService.processes().thread(rec.info.processName, rec.info.packageName);
  }

  /**
   * realStartActivityLocked waits for its process: startProcessLocked, then the launch once it
   * attaches (attachApplication); if the process cannot start, the activity is dropped.
   */
  private boolean launchWhenAttached(ActivityRecord rec) {
    if (!inOwnProcess(rec.info) || threadOf(rec) != null) return false;
    if (rec.awaitingProcess) return true;
    rec.awaitingProcess = true;
    String process = rec.info.processName;
    System.err.println("I/ActivityTaskManager: [AnyAndroid] " + rec.info.name + " attend son processus " + process);
    sActivityService.processes().whenAttached(process, rec.info.packageName, () -> {
      synchronized (ActivityTaskService.this) {
        rec.awaitingProcess = false;
        if (rec.finishing || !activities.containsKey(rec.token) || rec.state != STATE_INITIALIZING) return;
        if (stack.peek() == rec) launchAndResume(rec);
      }
    }, () -> {
      synchronized (ActivityTaskService.this) {
        rec.awaitingProcess = false;
        if (!activities.containsKey(rec.token)) return;  // finished meanwhile
        System.err.println("W/ActivityTaskManager: [AnyAndroid] processus " + process + " non démarré : "
            + rec.info.name + " abandonnée");
        removeDead(rec);
      }
    });
    return true;
  }

  /** An activity whose process is gone (appDiedLocked, removeHistoryRecords): out of the history. */
  private void removeDead(ActivityRecord rec) {
    rec.finishing = true;
    boolean wasTop = stack.peek() == rec;
    stack.remove(rec);
    activities.remove(rec.token);
    removeUriPermissions(rec);
    if (stack.isEmpty()) {
      Runnable empty = onStackEmpty;
      if (empty != null) empty.run();
    } else if (wasTop) {
      resumeTop();
    }
  }

  /** The last activity of the history went with a crash of its process: the application's error. */
  public static volatile boolean emptiedByCrash;

  /** Whether the uid has a visible activity, or one that is starting (PROCESS_STATE_TOP). */
  static boolean inFront(int uid) {
    ActivityTaskService service = sInstance;
    if (service == null) return false;
    synchronized (service) {
      for (ActivityRecord r : service.stack) {
        if (r.info.applicationInfo.uid != uid) continue;
        // An activity waiting for a new process, below another, is not visible.
        if (r.state == STATE_INITIALIZING ? r == service.stack.peek() : r.state <= STATE_PAUSED) return true;
      }
    }
    return false;
  }

  private static boolean ranIn(ActivityRecord r, String key) {
    return r.thread != null && r.thread != sApplicationThread
        && key.equals(ProcessList.key(r.info.processName, r.info.applicationInfo.uid));
  }

  /**
   * RootWindowContainer.finishTopCrashedActivities, then Task.finishTopCrashedActivityLocked: the
   * activity in front, if it is of the process `key` that is crashing, and the one below it if it
   * is not stopped yet, as it would only start the first one again. They leave the history once
   * paused or, as the process ends, with it (processDied).
   */
  static void finishTopCrashedActivities(String key) {
    ActivityTaskService service = sInstance;
    if (service == null) return;
    synchronized (service) {
      java.util.List<ActivityRecord> crashed = new java.util.ArrayList<>();
      for (ActivityRecord r : service.stack) {
        if (r.finishing) continue;
        if (crashed.isEmpty() ? !ranIn(r, key) : r.state == STATE_INITIALIZING || r.state >= STATE_STOPPING) break;
        crashed.add(r);
        if (crashed.size() == 2) break;
      }
      if (crashed.isEmpty()) return;
      if (crashed.size() == service.stack.size()) emptiedByCrash = true;
      for (ActivityRecord r : crashed) {
        System.err.println("W/ActivityTaskManager:   Force finishing activity "
            + new ComponentName(r.info.packageName, r.info.name).flattenToShortString());
      }
      // From below, so that finishing the first does not resume the second.
      for (int i = crashed.size() - 1; i >= 0; i--) service.doFinishActivity(crashed.get(i).token, 0, null);
    }
  }

  /**
   * onForceStopPackage (FinishDisabledPackageActivitiesHelper): the activities of a package that leaves, and those below them in
   * their task that have no process. They leave the history at once, the one in front with its process, which is ended next.
   */
  static void finishPackage(String packageName) {
    ActivityTaskService service = sInstance;
    if (service == null) return;
    synchronized (service) {
      java.util.List<ActivityRecord> its = new java.util.ArrayList<>();
      Task last = null;
      for (ActivityRecord r : service.stack) {
        if (!packageName.equals(r.info.packageName) && !(r.task == last && r.state == STATE_INITIALIZING)) continue;
        its.add(r);
        last = r.task;
      }
      for (ActivityRecord r : its) {
        System.err.println("I/ActivityTaskManager:   Force removing "
            + new ComponentName(r.info.packageName, r.info.name).flattenToShortString());
      }
      // From below, so that finishing one does not resume the next.
      for (int i = its.size() - 1; i >= 0; i--) service.doFinishActivity(its.get(i).token, 0, null);
    }
  }

  /** onPackageReplaced (updateActivityApplicationInfo): for when they are started again. */
  static void packageReplaced(android.content.pm.ApplicationInfo ai) {
    ActivityTaskService service = sInstance;
    if (service == null) return;
    synchronized (service) {
      for (ActivityRecord r : service.stack) if (ai.packageName.equals(r.info.packageName)) r.info.applicationInfo = ai;
    }
  }

  /** appDiedLocked for activities: those of the dead process leave the history. */
  static void processDied(String key) {
    ActivityTaskService service = sInstance;
    if (service == null) return;
    String process = ProcessList.nameOf(key);
    synchronized (service) {
      java.util.List<ActivityRecord> dead = new java.util.ArrayList<>();
      for (ActivityRecord r : service.stack) {
        if (ranIn(r, key)) dead.add(r);
      }
      // appDiedLocked / handleAppDied: the activities stay in the history without a process
      // (ActivityRecord.app null) and the top one is started again in a new one. An application
      // that restarts itself (GmsCore when its modules change) is no crash: only deaths before
      // the activity came back count, and one whose process dies so three times in a row is
      // removed, as a crash loop is ended.
      ActivityRecord top = service.stack.peek();
      java.util.List<ActivityRecord> removed = new java.util.ArrayList<>();
      for (ActivityRecord r : dead) {
        boolean cameBack = r.reportedResumed;
        r.reportedResumed = false;
        r.processDeaths = cameBack ? 1 : r.processDeaths + 1;
        if (r.processDeaths > 3 || r.finishing) {
          System.err.println("I/ActivityTaskManager: [AnyAndroid] " + r.info.name + " : processus " + process
              + " mort, activité retirée");
          removed.add(r);
          continue;
        }
        System.err.println("I/ActivityTaskManager: [AnyAndroid] " + r.info.name + " : processus " + process
            + " mort, activité relancée dans un nouveau");
        r.thread = null;
        r.moveTo(STATE_INITIALIZING);
        r.pausing = false;
        r.lastConfig = null;
      }
      // Once none of the others counts on the dead process: a removal resumes the one below.
      for (ActivityRecord r : removed) service.removeDead(r);
      ActivityRecord now = service.stack.peek();
      if (now != null && now.state == STATE_INITIALIZING && (now == top || dead.contains(now))) {
        service.launchAndResume(now);
      }
    }
  }

  private void launchAndResume(ActivityRecord rec) {
    if (launchWhenAttached(rec)) return;
    Object thread = threadOf(rec);
    if (thread == null) return;
    rec.thread = thread;
    rec.moveTo(STATE_RESUMED);  // set when the resume is scheduled, as resumeTopActivity does
    updateRotation();  // ensureVisibilityAndConfig: the display turns before the launch
    rec.lastConfig = DisplayService.displayConfiguration();
    try {
      Object clientController = client;
      // realStartActivityLocked: the results and the intents that came while it had no process.
      java.util.List<Object> results = rec.results, newIntents = rec.newIntents;
      rec.results = null;
      rec.newIntents = null;
      Object launch = Reflect.newInstance(Reflect.type("android.app.servertransaction.LaunchActivityItem"),
          rec.token, rec.intent, 0, rec.info, rec.lastConfig,
          Reflect.newInstance(Reflect.type("android.content.res.Configuration")),
          0, filteredReferrer(rec, rec.launchedFromPackage), null, PROCESS_STATE_TOP, rec.savedState, rec.persistentState, results, newIntents, null, true, null,
          new Binder(), clientController, new Binder(), false, null, new Binder(),
          Reflect.newInstance(Reflect.type("android.window.ActivityWindowInfo")), 0);
      Object resume = Reflect.newInstance(Reflect.type("android.app.servertransaction.ResumeActivityItem"),
          rec.token, PROCESS_STATE_TOP, true, false);
      Object transaction = Reflect.newInstance(Reflect.type("android.app.servertransaction.ClientTransaction"), thread);
      Reflect.call(transaction, "addTransactionItem", launch);
      Reflect.call(transaction, "addTransactionItem", resume);
      Reflect.call(thread, "scheduleTransaction", transaction);
    } catch (Exception e) {
      throw new RuntimeException("[AnyAndroid] Échec du lancement de l'activité " + rec.info.name, e);
    }
  }

  private void pauseActivity(ActivityRecord rec, boolean finished) {
    Object thread = threadOf(rec);
    if (thread == null) return;
    rec.pausing = true;
    try {
      Object pause = Reflect.newInstance(Reflect.type("android.app.servertransaction.PauseActivityItem"),
          rec.token, finished, false, false, false);
      Object transaction = Reflect.newInstance(Reflect.type("android.app.servertransaction.ClientTransaction"), thread);
      Reflect.call(transaction, "addTransactionItem", pause);
      Reflect.call(thread, "scheduleTransaction", transaction);
    } catch (Exception e) {
      throw new RuntimeException("[AnyAndroid] Échec de la mise en pause", e);
    }
  }

  private void resumeActivity(ActivityRecord rec) {
    Object thread = threadOf(rec);
    if (thread == null) return;
    rec.moveTo(STATE_RESUMED);  // set when the resume is scheduled, as resumeTopActivity does
    // resumeTopActivity: the display turns to its orientation, then ensureActivityConfiguration
    // (a relaunch carries the resume, the pending results and intents).
    updateRotation();
    if (ensureConfiguration(rec)) return;
    try {
      Object resume = Reflect.newInstance(Reflect.type("android.app.servertransaction.ResumeActivityItem"),
          rec.token, PROCESS_STATE_TOP, false, false);
      Object transaction = Reflect.newInstance(Reflect.type("android.app.servertransaction.ClientTransaction"), thread);
      // TaskFragment.resumeTopActivity: the pending results first (onActivityResult before onResume).
      if (rec.results != null && !rec.results.isEmpty() && !rec.finishing) {
        Object results = Reflect.newInstance(Reflect.type("android.app.servertransaction.ActivityResultItem"),
            rec.token, new java.util.ArrayList<>(rec.results));
        Reflect.call(transaction, "addTransactionItem", results);
      }
      rec.results = null;
      if (rec.newIntents != null && !rec.newIntents.isEmpty() && !rec.finishing) {
        Reflect.call(transaction, "addTransactionItem", Reflect.newInstance(
            Reflect.type("android.app.servertransaction.NewIntentItem"), rec.token, new java.util.ArrayList<>(rec.newIntents),
            false));
      }
      rec.newIntents = null;
      Reflect.call(transaction, "addTransactionItem", resume);
      Reflect.call(thread, "scheduleTransaction", transaction);
    } catch (Exception e) {
      throw new RuntimeException("[AnyAndroid] Échec de la reprise", e);
    }
  }

  /**
   * ActivityRecord.mOccludesParent: !ActivityInfo.isTranslucentOrFloating of the activity's
   * theme (its own, else its application's), read once from the package's resources.
   */
  static boolean occludesParent(ActivityRecord rec) {
    if (rec.occludesParent != null) return rec.occludesParent;
    boolean occludes = true;
    try {
      int theme = rec.info.getThemeResource();
      if (theme != 0) {
        // The system context, there from the start: this process's Application may not be yet.
        Object context = Reflect.call(android.app.ActivityThread.currentSystemContext(), "createPackageContext",
            rec.info.packageName, 0);
        Object resources = Reflect.call(context, "getResources");
        Object t = Reflect.call(resources, "newTheme");
        Reflect.call(t, "applyStyle", theme, true);
        Class<?> attr = Reflect.type("android.R$attr");
        int floating = (Integer) Reflect.getStatic(attr, "windowIsFloating");
        int translucent = (Integer) Reflect.getStatic(attr, "windowIsTranslucent");
        int swipe = (Integer) Reflect.getStatic(attr, "windowSwipeToDismiss");
        int[] ids = {floating, translucent, swipe};
        java.util.Arrays.sort(ids);
        Object a = Reflect.call(t, "obtainStyledAttributes", (Object) ids);
        int iFloating = java.util.Arrays.binarySearch(ids, floating);
        int iTranslucent = java.util.Arrays.binarySearch(ids, translucent);
        int iSwipe = java.util.Arrays.binarySearch(ids, swipe);
        boolean isFloating = (Boolean) Reflect.call(a, "getBoolean", iFloating, false);
        boolean isTranslucent = (Boolean) Reflect.call(a, "getBoolean", iTranslucent, false);
        boolean isSwipe = !(Boolean) Reflect.call(a, "hasValue", iTranslucent)
            && (Boolean) Reflect.call(a, "getBoolean", iSwipe, false);
        Reflect.call(a, "recycle");
        occludes = !(isFloating || isTranslucent || isSwipe);
      }
    } catch (RuntimeException e) {
      System.err.println("W/ActivityTaskManager: [AnyAndroid] thème illisible pour " + rec.info.name + " : " + e);
    }
    rec.occludesParent = occludes;
    return occludes;
  }

  private void stopActivity(ActivityRecord rec) {
    Object thread = threadOf(rec);
    if (thread == null) return;
    rec.moveTo(STATE_STOPPING);  // stopIfPossible
    // Hidden: it enters again when it is next made visible (ActivityRecord.setVisibility).
    rec.enteringAnimation = true;
    try {
      Object stop = Reflect.newInstance(Reflect.type("android.app.servertransaction.StopActivityItem"), rec.token);
      Object transaction = Reflect.newInstance(Reflect.type("android.app.servertransaction.ClientTransaction"), thread);
      Reflect.call(transaction, "addTransactionItem", stop);
      Reflect.call(thread, "scheduleTransaction", transaction);
    } catch (Exception e) {
      throw new RuntimeException("[AnyAndroid] Échec de l'arrêt", e);
    }
  }

  private void destroyActivity(ActivityRecord rec) {
    Object thread = threadOf(rec);
    if (thread == null) return;
    try {
      Object destroy = Reflect.newInstance(Reflect.type("android.app.servertransaction.DestroyActivityItem"),
          rec.token, true);
      Object transaction = Reflect.newInstance(Reflect.type("android.app.servertransaction.ClientTransaction"), thread);
      Reflect.call(transaction, "addTransactionItem", destroy);
      Reflect.call(thread, "scheduleTransaction", transaction);
    } catch (Exception e) {
      throw new RuntimeException("[AnyAndroid] Échec de la destruction", e);
    }
  }

  // --- Rotation and configuration changes (G3) ---------------------------------------------------

  /** ActivityInfo.SCREEN_ORIENTATION_*. */
  private static final int SO_LANDSCAPE = 0, SO_PORTRAIT = 1, SO_NOSENSOR = 5, SO_SENSOR_LANDSCAPE = 6,
      SO_SENSOR_PORTRAIT = 7, SO_REVERSE_LANDSCAPE = 8, SO_REVERSE_PORTRAIT = 9, SO_FULL_SENSOR = 10,
      SO_USER_LANDSCAPE = 11, SO_USER_PORTRAIT = 12, SO_FULL_USER = 13, SO_LOCKED = 14;
  /** ActivityInfo.CONFIG_WINDOW_CONFIGURATION, CONFIG_RESOURCES_UNUSED. */
  private static final int CONFIG_WINDOW_CONFIGURATION = 0x20000000, CONFIG_RESOURCES_UNUSED = 0x08000000;

  /** The rotation the sensor proposes (the input script's `rotate`). */
  private int sensorRotation;

  /** WindowOrientationListener.onProposedRotationChanged: the device was turned. */
  static void onSensorRotation(int rotation) {
    ActivityTaskService service = sInstance;
    if (service == null) return;
    synchronized (service) {
      service.sensorRotation = rotation & 3;
      service.updateRotation();
    }
  }

  /**
   * DisplayRotation.rotationForOrientation (android-17.0.0_r1) for the top activity's requested
   * orientation, a phone whose natural orientation is portrait, without config_allowAllRotations
   * (upside down only for the full-sensor orientations).
   */
  private int rotationForOrientation(int orientation, int current) {
    int sensor = sensorRotation;
    switch (orientation) {
      case SO_LANDSCAPE:
      case SO_USER_LANDSCAPE:
        return 1;
      case SO_PORTRAIT:
      case SO_USER_PORTRAIT:
        return 0;
      case SO_REVERSE_LANDSCAPE:
        return 3;
      case SO_REVERSE_PORTRAIT:
        return 2;
      case SO_SENSOR_LANDSCAPE:
        return (sensor & 1) != 0 ? sensor : ((current & 1) != 0 ? current : 1);
      case SO_SENSOR_PORTRAIT:
        return (sensor & 1) == 0 ? sensor : ((current & 1) == 0 ? current : 0);
      case SO_NOSENSOR:
        return 0;
      case SO_LOCKED:
        return current;
      case SO_FULL_SENSOR:
      case SO_FULL_USER:
        return sensor;
      default:  // unspecified, user, behind, sensor: the sensor's, except upside down
        return sensor == 2 ? current : sensor;
    }
  }

  /**
   * DisplayContent.updateRotationAndSendNewConfigIfChanged: the rotation for the top activity's
   * orientation; when it changes, the display turns, the process gets the new global
   * configuration (ConfigurationChangeItem), the top activity its own (relaunch or
   * onConfigurationChanged), and the other windows their new frames (IWindow.resized). The
   * activities below get theirs when they come back (resumeActivity).
   */
  private void updateRotation() {
    ActivityRecord top = topNonFinishing();
    int current = DisplayService.rotation();
    int rotation = rotationForOrientation(top != null ? top.requestedOrientation : -1, current);
    if (rotation == current) return;
    DisplayService.setRotation(rotation);
    Object thread = sApplicationThread;
    if (thread == null) return;
    // Every process with an activity gets the global configuration (ConfigurationChangeItem).
    java.util.Set<Object> threads = java.util.Collections.newSetFromMap(new java.util.IdentityHashMap<>());
    threads.add(thread);
    for (ActivityRecord r : stack) if (r.thread != null) threads.add(r.thread);
    for (Object t : threads) {
      scheduleOn(t, Reflect.newInstance(Reflect.type("android.app.servertransaction.ConfigurationChangeItem"),
          DisplayService.displayConfiguration(), 0));
    }
    // ensureActivityConfiguration skips the activities that will not be visible (shouldBeVisible):
    // with one full-screen task, all but the top one (translucent activities are not modelled).
    boolean relaunched = top != null && top.lastConfig != null && ensureConfiguration(top);
    if (top != null && !relaunched) WindowService.reportResized(top.token);
  }

  /** The window configuration of a full-screen activity, its merged override configuration. */
  private static Object overrideConfiguration() {
    Object override = Reflect.newInstance(Reflect.type("android.content.res.Configuration"));
    DisplayService.fillWindowConfiguration(override);
    return override;
  }

  /**
   * ActivityRecord.ensureActivityConfiguration: nothing when the configuration did not change;
   * a relaunch (ActivityRelaunchItem, then the resume or the pause) when a change is not one
   * the activity handles (android:configChanges, getRealConfigChanged); otherwise
   * ActivityConfigurationChangeItem (onConfigurationChanged). True for a relaunch.
   */
  private boolean ensureConfiguration(ActivityRecord rec) {
    if (rec.lastConfig == null || threadOf(rec) == null) return false;
    Object config = DisplayService.displayConfiguration();
    int changes = (Integer) Reflect.call(rec.lastConfig, "diff", config);
    // getConfigurationChanges: size changes that cross none of the activity's buckets do not count.
    changes = (Integer) Reflect.callStatic(Reflect.type("android.window.SizeConfigurationBuckets"), "filterDiff",
        changes, rec.lastConfig, config, rec.sizeConfigurations);
    changes &= ~CONFIG_WINDOW_CONFIGURATION;
    if (changes == 0) return false;
    rec.lastConfig = config;
    int handled = rec.info.getRealConfigChanged();
    if ((handled & CONFIG_RESOURCES_UNUSED) == 0 && (changes & ~handled) != 0) {
      relaunch(rec, changes);
      return true;
    }
    schedule(rec, Reflect.newInstance(Reflect.type("android.app.servertransaction.ActivityConfigurationChangeItem"),
        rec.token, overrideConfiguration(), Reflect.newInstance(Reflect.type("android.window.ActivityWindowInfo")),
        0));
    return false;
  }

  /**
   * ActivityRecord.relaunchActivityLocked without keeping the window (preserveWindow false: the
   * client removes it and the new activity adds its own): the results and new intents waiting
   * go with a relaunch that resumes.
   */
  private void relaunch(ActivityRecord rec, int changes) {
    Object thread = threadOf(rec);
    boolean andResume = rec.state == STATE_RESUMED;
    java.util.List<Object> results = andResume && rec.results != null ? new java.util.ArrayList<>(rec.results) : null;
    java.util.List<Object> intents = andResume && rec.newIntents != null ? new java.util.ArrayList<>(rec.newIntents) : null;
    if (andResume) {
      rec.results = null;
      rec.newIntents = null;
    }
    Object merged = Reflect.newInstance(Reflect.type("android.util.MergedConfiguration"), rec.lastConfig,
        overrideConfiguration());
    Object item = Reflect.newInstance(Reflect.type("android.app.servertransaction.ActivityRelaunchItem"), rec.token,
        results, intents, changes, merged, false, Reflect.newInstance(Reflect.type("android.window.ActivityWindowInfo")),
        0);
    Object lifecycle = andResume
        ? Reflect.newInstance(Reflect.type("android.app.servertransaction.ResumeActivityItem"), rec.token,
            PROCESS_STATE_TOP, true, false)
        : Reflect.newInstance(Reflect.type("android.app.servertransaction.PauseActivityItem"), rec.token, false,
            false, false, false);
    Object transaction = Reflect.newInstance(Reflect.type("android.app.servertransaction.ClientTransaction"), thread);
    Reflect.call(transaction, "addTransactionItem", item);
    Reflect.call(transaction, "addTransactionItem", lifecycle);
    Reflect.call(thread, "scheduleTransaction", transaction);
  }

  /** ActivityClientController.setRequestedOrientation: the top activity's turns the display. */
  synchronized void setRequestedOrientation(IBinder token, int orientation) {
    ActivityRecord rec = activities.get(token);
    if (rec == null || rec.requestedOrientation == orientation) return;
    rec.requestedOrientation = orientation;
    if (rec == topNonFinishing()) updateRotation();
  }

  synchronized void reportSizeConfigurations(IBinder token, Object buckets) {
    ActivityRecord rec = activities.get(token);
    if (rec != null) rec.sizeConfigurations = buckets;
  }

  synchronized int getRequestedOrientation(IBinder token) {
    ActivityRecord rec = activities.get(token);
    return rec != null ? rec.requestedOrientation : -1;
  }

  synchronized int taskForActivity(IBinder token, boolean onlyRoot) {
    ActivityRecord r = activities.get(token);
    if (r == null || r.task == null) return -1;
    if (onlyRoot && r.task.root() != r) return -1;
    return r.task.taskId;
  }

  synchronized boolean isTopOfTask(IBinder token) {
    ActivityRecord r = activities.get(token);
    return r != null && r.task != null && r.task.top() == r;
  }

  /**
   * getDeviceConfigurationInfo (ActivityTaskManagerService): the input of the global
   * configuration (touch screen, keyboard, navigation and the features they imply) and the
   * OpenGL ES version of ro.opengles.version, which the vendor partition sets on a phone: absent
   * here, GL_ES_VERSION_UNDEFINED (AnyAndroid draws without OpenGL).
   */
  public android.content.pm.ConfigurationInfo getDeviceConfigurationInfo() {
    android.content.res.Configuration global = (android.content.res.Configuration) DisplayService.displayConfiguration();
    android.content.pm.ConfigurationInfo config = new android.content.pm.ConfigurationInfo();
    config.reqTouchScreen = (Integer) aa.host.Reflect.get(global, "touchscreen");
    config.reqKeyboardType = (Integer) aa.host.Reflect.get(global, "keyboard");
    config.reqNavigation = (Integer) aa.host.Reflect.get(global, "navigation");
    // Configuration.NAVIGATION_DPAD (2), NAVIGATION_TRACKBALL (3): INPUT_FEATURE_FIVE_WAY_NAV;
    // a keyboard other than KEYBOARD_UNDEFINED (0) and KEYBOARD_NOKEYS (1): INPUT_FEATURE_HARD_KEYBOARD.
    if (config.reqNavigation == 2 || config.reqNavigation == 3) config.reqInputFeatures |= 2;
    if (config.reqKeyboardType != 0 && config.reqKeyboardType != 1) config.reqInputFeatures |= 1;
    config.reqGlEsVersion = (Integer) aa.host.Reflect.callStatic(aa.host.Reflect.type("android.os.SystemProperties"),
        "getInt", "ro.opengles.version", 0);
    return config;
  }

  /**
   * ActivityTaskManagerService.getTasks (ActivityManager.getRunningTasks): the tasks from the
   * front, as RunningTaskInfo (id, base and top activity, number of activities, visible).
   */
  @Override
  public synchronized java.util.List<ActivityManager.RunningTaskInfo> getTasks(int maxNum,
      boolean filterOnlyVisibleRecents, boolean keepIntentExtra, int displayId) {
    java.util.List<ActivityManager.RunningTaskInfo> list = new java.util.ArrayList<>();
    Task front = frontTask();
    for (Task t : tasksInOrder()) {
      if (list.size() >= maxNum) break;
      ActivityRecord root = t.root(), top = t.top();
      ActivityManager.RunningTaskInfo info = (ActivityManager.RunningTaskInfo) Reflect.newInstance(
          Reflect.type("android.app.ActivityManager$RunningTaskInfo"));
      Reflect.set(info, "taskId", t.taskId);
      Reflect.set(info, "baseActivity", new ComponentName(root.info.packageName, root.info.name));
      Reflect.set(info, "topActivity", new ComponentName(top.info.packageName, top.info.name));
      Reflect.set(info, "baseIntent", new Intent(root.intent));
      Reflect.set(info, "numActivities", t.size());
      Reflect.set(info, "isRunning", true);
      Reflect.set(info, "isVisible", t == front);
      Reflect.set(info, "token", t.remoteToken);
      list.add(info);
    }
    return list;
  }

  /**
   * ActivityTaskManagerService.getAppTasks: an IAppTask for each task of the calling package
   * (all tasks here, the process running one application), from the front.
   */
  public synchronized java.util.List<IBinder> getAppTasks(String callingPackage) {
    java.util.List<IBinder> out = new java.util.ArrayList<>();
    for (Task t : tasksInOrder()) out.add(new AppTask(t.taskId));
    return out;
  }

  private Task taskById(int taskId) {
    for (Task t : tasksInOrder()) if (t.taskId == taskId) return t;
    return null;
  }

  /** ActivityTaskManagerService.AppTaskImpl: one task, by id; IllegalArgumentException once gone. */
  final class AppTask extends android.app.IAppTask.Stub {
    private final int taskId;

    AppTask(int taskId) {
      this.taskId = taskId;
    }

    private Task task() {
      Task t = taskById(taskId);
      if (t == null) throw new IllegalArgumentException("Unable to find task ID " + taskId);
      return t;
    }

    /** RecentTasks.createRecentTaskInfo: id, base intent and activity, top activity, size. */
    public ActivityManager.RecentTaskInfo getTaskInfo() {
      synchronized (ActivityTaskService.this) {
        Task t = task();
        ActivityRecord root = t.root(), top = t.top();
        ActivityManager.RecentTaskInfo info = (ActivityManager.RecentTaskInfo) Reflect.newInstance(
            Reflect.type("android.app.ActivityManager$RecentTaskInfo"));
        Reflect.set(info, "taskId", t.taskId);
        Reflect.set(info, "persistentId", t.taskId);
        if (root != null) {
          Reflect.set(info, "baseActivity", new ComponentName(root.info.packageName, root.info.name));
          Reflect.set(info, "baseIntent", new Intent(root.intent));
        }
        if (top != null) Reflect.set(info, "topActivity", new ComponentName(top.info.packageName, top.info.name));
        Reflect.set(info, "numActivities", t.size());
        Reflect.set(info, "isRunning", true);
        Reflect.set(info, "token", t.remoteToken);
        return info;
      }
    }

    /** finishAndRemoveTask: every activity of the task finishes, top first. */
    public void finishAndRemoveTask() {
      java.util.List<IBinder> tokens = new java.util.ArrayList<>();
      synchronized (ActivityTaskService.this) {
        Task t = task();
        for (ActivityRecord r : stack) if (r.task == t && !r.finishing) tokens.add(r.token);
      }
      for (IBinder token : tokens) doFinishActivity(token, 0, null);
    }

    public void moveToFront(IApplicationThread appThread, String callingPackage) {
      moveTaskToFront(appThread, callingPackage, taskId, 0, null);
    }

    /** Recents are not kept (no launcher): nothing to exclude from. */
    public void setExcludeFromRecents(boolean exclude) {
      task();
    }
  }

  /** ActivityManager.moveTaskToFront: the task comes in front, its top resumes. */
  @Override
  public synchronized void moveTaskToFront(IApplicationThread caller, String callingPackage, int taskId, int flags,
      Bundle options) {
    for (Task t : tasksInOrder()) {
      if (t.taskId != taskId) continue;
      if (t != frontTask()) bringTaskToFront(t);
      switchTop();
      return;
    }
  }

  /** The per-activity calls of android.app.ActivityClient. */
  static final class ActivityClient extends IActivityClientController.Stub {
    private final ActivityTaskService service;

    ActivityClient(ActivityTaskService service) {
      this.service = service;
    }

    @Override
    public void setTaskDescription(IBinder token, ActivityManager.TaskDescription description) {}

    /** getCallingActivity: the activity that gets this one's result (its resultTo). */
    public android.content.ComponentName getCallingActivity(IBinder token) {
      synchronized (service) {
        ActivityRecord r = service.activities.get(token);
        return r == null || r.resultTo == null ? null : r.resultTo.intent.getComponent();
      }
    }

    /** getCallingPackage: the package of the activity that gets the result. */
    public String getCallingPackage(IBinder token) {
      synchronized (service) {
        ActivityRecord r = service.activities.get(token);
        return r == null || r.resultTo == null ? null : r.resultTo.info.packageName;
      }
    }

    /**
     * getLaunchedFromPackage, getLaunchedFromUid (ActivityClientController): who started the
     * activity, for the system, for a package of its signature (isInternalCallerGetLaunchedFrom) or for the uid that
     * started it (canGetLaunchedFromLocked; identity sharing by ActivityOptions is not kept).
     */
    public String getLaunchedFromPackage(IBinder token) {
      ActivityRecord r = launchedFrom(token);
      return r == null ? null : r.launchedFromPackage;
    }

    public int getLaunchedFromUid(IBinder token) {
      ActivityRecord r = launchedFrom(token);
      return r == null ? -1 : r.launchedFromUid;
    }

    private ActivityRecord launchedFrom(IBinder token) {
      int uid = Binder.getCallingUid();
      boolean internal = uid == 1000 || uid == 0 || sPackageService.isSignedWithPlatformKey(uid);
      synchronized (service) {
        ActivityRecord r = service.activities.get(token);
        if (r == null || (!internal && uid != r.launchedFromUid)) return null;
        return r;
      }
    }

    @Override
    public void activityResumed(IBinder token, boolean handleSplashScreenExit) {
      service.onActivityResumed(token);
    }

    @Override
    public boolean finishActivity(IBinder token, int resultCode, Intent resultData, int finishTask) {
      return service.finishWithResult(token, resultCode, resultData);
    }

    @Override
    public void activityPaused(IBinder token) {
      service.onActivityPaused(token);
    }

    @Override
    public void activityStopped(IBinder token, Bundle state, PersistableBundle persistentState,
        HandoffActivityData handoffActivityData, CharSequence description) {
      service.onActivityStopped(token, state, persistentState);
    }

    /** enableTaskLocaleOverride: the task keeps the application's locale (one locale here). */
    public void enableTaskLocaleOverride(IBinder token) {}

    /** reportActivityFullyDrawn: an ActivityMetricsLogger event; no launch metrics are kept. */
    public void reportActivityFullyDrawn(IBinder token, boolean restoredFromBundle) {}

    @Override
    public void activityDestroyed(IBinder token) {
      service.onActivityDestroyed(token);
    }

    /** ActivityClientController.getTaskForActivity: its task's id; -1 for onlyRoot when not the root. */
    @Override
    public int getTaskForActivity(IBinder token, boolean onlyRoot) {
      return service.taskForActivity(token, onlyRoot);
    }

    @Override
    public boolean isTopOfTask(IBinder token) {
      return service.isTopOfTask(token);
    }

    /** Activity.moveTaskToBack: only from the root unless nonRoot. */
    @Override
    public boolean moveActivityTaskToBack(IBinder token, boolean nonRoot) {
      if (!nonRoot && service.taskForActivity(token, true) == -1) return false;
      service.moveTaskToBack(token);
      return true;
    }

    /** ActivityClientController.reportSizeConfigurations: the size buckets of the activity's resources. */
    public void reportSizeConfigurations(IBinder token, android.window.SizeConfigurationBuckets sizeConfigurations) {
      service.reportSizeConfigurations(token, sizeConfigurations);
    }

    /**
     * activityIdle: the activity's main thread went idle after its resume. ActivityTaskSupervisor
     * then stops and finishes what waited for it; here pauses and stops are driven by the reports
     * of the client already, so nothing waits on idle.
     */
    public void activityIdle(IBinder token, android.content.res.Configuration config, boolean stopProfiling) {}

    /** overridePendingTransition: the custom animation is not played (no transition animations). */
    public void overridePendingTransition(IBinder token, String packageName, int enterAnim, int exitAnim,
        int backgroundColor) {}

    @Override
    public void setRequestedOrientation(IBinder token, int requestedOrientation) {
      service.setRequestedOrientation(token, requestedOrientation);
    }

    @Override
    public int getRequestedOrientation(IBinder token) {
      return service.getRequestedOrientation(token);
    }

    /**
     * ActivityClientController.onBackPressed: the task goes to the back when
     * shouldMoveTaskToBack says so, otherwise the activity finishes (requestCallbackFinish).
     */
    @Override
    public void onBackPressed(IBinder token, IRequestFinishCallback callback) {
      if (service.shouldMoveTaskToBack(token)) {
        service.moveTaskToBack(token);
        return;
      }
      if (callback == null) return;
      try {
        callback.requestFinish();  // a proxy when the activity runs in another process (ADR-012 M2c)
      } catch (Exception e) {
        System.err.println("W/ActivityTaskManager: requestFinish : " + e);
      }
    }
  }

  /** getLockTaskModeState: LOCK_TASK_MODE_NONE (no task is pinned or locked). */
  public int getLockTaskModeState() {
    return 0;
  }

}
