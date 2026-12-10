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
 * Manages the activity backstack, lifecycle transitions (pause, stop, resume, destroy),
 * and client callbacks through {@link ActivityClient}.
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
  public static final int STATE_STOPPED = 4;
  public static final int STATE_DESTROYED = 5;

  public static final class ActivityRecord {
    public final IBinder token;
    public final Intent intent;
    public final ActivityInfo info;
    public int state = STATE_INITIALIZING;
    public boolean finishing = false;
    boolean launchedFromHome;  // ActivityRecord.LAUNCH_SOURCE_TYPE_HOME: the launcher's own start
    /** ActivityRecord.resultTo, resultWho, requestCode: who gets this activity's result. */
    ActivityRecord resultTo;
    String resultWho;
    int requestCode = -1;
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
  public static volatile String sPackageName;
  public static volatile Runnable onResumed;
  public static volatile Runnable onStackEmpty;
  /** The task went behind the home screen (BACK on its root activity); there is no home here. */
  public static volatile Runnable onTaskMovedToBack;

  private final Deque<ActivityRecord> stack = new ArrayDeque<>();  // the single task, top first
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

  @Override
  public IActivityClientController getActivityClientController() {
    return client;
  }

  /**
   * Pushes the initial activity token created by the launcher onto the stack: the launcher plays
   * the home screen's part. Static: a public instance method of a binder service must override
   * the framework's interface (ServicesProbe).
   */
  public static void recordInitialActivity(IBinder token, Intent intent, ActivityInfo info) {
    ActivityTaskService service = sInstance;
    if (service == null) return;
    synchronized (service) {
      ActivityRecord rec = new ActivityRecord(token, intent, info);
      // The launcher schedules its launch and resume at once: RESUMED, as resumeTopActivity
      // sets it when it schedules the resume (not when the client reports it).
      rec.state = STATE_RESUMED;
      rec.launchedFromHome = true;
      service.stack.push(rec);
      service.activities.put(token, rec);
      // The display turns to the activity's orientation before its launch (the caller builds
      // the launch's configuration after this).
      service.updateRotation();
      rec.lastConfig = DisplayService.displayConfiguration();
    }
  }

  @Override
  public synchronized int startActivity(
      IApplicationThread caller,
      String callingPackage,
      String callingFeatureId,
      Intent intent,
      String resolvedType,
      IBinder resultTo,
      String resultWho,
      int requestCode,
      int flags,
      ProfilerInfo profilerInfo,
      Bundle options) {
    if (intent == null) return START_INTENT_NOT_RESOLVED;
    ActivityInfo info = resolveActivity(intent);
    if (info == null) {
      // Instrumentation.checkStartActivityResult turns both into ActivityNotFoundException.
      return intent.getComponent() != null ? START_CLASS_NOT_FOUND : START_INTENT_NOT_RESOLVED;
    }
    int launchFlags = intent.getFlags();
    // One task: singleInstance and singleInstancePerTask behave as singleTask in it.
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
    ActivityRecord top = topNonFinishing();
    // deliverToCurrentTopIfNeeded: singleTop on the same activity at the top.
    if (top != null && sameComponent(top.info, info)
        && ((launchFlags & FLAG_ACTIVITY_SINGLE_TOP) != 0 || launchMode == LAUNCH_SINGLE_TOP)) {
      if (resultRecord != null) sendResult(resultRecord, who, code, RESULT_CANCELED, null);
      deliverNewIntent(top, intent, callingPackage);
      return START_DELIVERED_TO_TOP;
    }
    // complyActivityFlags, in the one task.
    if ((launchFlags & (FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TASK))
        == (FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TASK)) {
      // performClearTaskForReuse: every activity of the task goes, then the new one starts.
      ActivityRecord next = addRecord(intent, info, launchFlags, resultRecord, who, code);
      for (ActivityRecord r : new java.util.ArrayList<>(stack)) {
        if (r != next) finishQuietly(r, RESULT_CANCELED, null);
      }
      if (!anyResumedOrPausing(next)) launchAndResume(next);
      return START_SUCCESS;
    }
    if ((launchFlags & FLAG_ACTIVITY_CLEAR_TOP) != 0 || singleTaskLike) {
      ActivityRecord found = findInHistory(info);
      if (found != null) {
        // Task.performClearTop: the activities above it finish; a standard activity without
        // FLAG_ACTIVITY_SINGLE_TOP finishes too and is started again.
        for (ActivityRecord r : new java.util.ArrayList<>(stack)) {
          if (r == found) break;
          if (!r.finishing) finishQuietly(r, RESULT_CANCELED, null);
        }
        boolean recreate = launchMode == LAUNCH_MULTIPLE && (launchFlags & FLAG_ACTIVITY_SINGLE_TOP) == 0;
        if (!recreate) {
          if (resultRecord != null) sendResult(resultRecord, who, code, RESULT_CANCELED, null);
          deliverNewIntent(found, intent, callingPackage);
          if (found.state != STATE_RESUMED && !anyResumedOrPausing(found)) resumeActivity(found);
          return START_DELIVERED_TO_TOP;
        }
        ActivityRecord next = addRecord(intent, info, launchFlags, resultRecord, who, code);
        finishQuietly(found, RESULT_CANCELED, null);
        if (!anyResumedOrPausing(next)) launchAndResume(next);
        return START_SUCCESS;
      }
    } else if ((launchFlags & FLAG_ACTIVITY_REORDER_TO_FRONT) != 0) {
      ActivityRecord found = findInHistory(info);
      if (found != null) {
        // Task.moveActivityToFront, then deliverNewIntent.
        if (found != top) {
          stack.remove(found);
          stack.push(found);
          if (top != null && top.state == STATE_RESUMED) pauseActivity(top, false);
        }
        if (resultRecord != null) sendResult(resultRecord, who, code, RESULT_CANCELED, null);
        deliverNewIntent(found, intent, callingPackage);
        if (found != top && (top == null || top.state != STATE_RESUMED)) resumeActivity(found);
        return START_SUCCESS;
      }
    }
    ActivityRecord next = addRecord(intent, info, launchFlags, resultRecord, who, code);
    // startActivityInner then resumeTopActivity: the resumed activity pauses first (it may not be
    // the one under the new top, after startActivities stacked others).
    ActivityRecord resumed = null;
    for (ActivityRecord r : stack) if (r != next && r.state == STATE_RESUMED) resumed = r;
    if (resumed != null) {
      pauseActivity(resumed, false);
    } else {
      launchAndResume(next);
    }
    return START_SUCCESS;
  }

  /** ActivityTaskManagerInternal.startActivityInPackage: a pending intent sent as its creator. */
  synchronized int startActivityInPackage(String packageName, Intent intent, String resolvedType, IBinder resultTo,
      String resultWho, int requestCode) {
    return startActivity(null, packageName, null, intent, resolvedType, resultTo, resultWho, requestCode, 0, null, null);
  }

  /**
   * ActivityStartController.startActivities: the intents go on the task in order, only the last
   * one is started (the others start when it finishes, as the history below it).
   */
  synchronized int startActivitiesInPackage(String packageName, Intent[] intents, String[] resolvedTypes) {
    ActivityInfo[] infos = new ActivityInfo[intents.length];
    for (int i = 0; i < intents.length; i++) {
      infos[i] = resolveActivity(intents[i]);
      if (infos[i] == null) {
        return intents[i].getComponent() != null ? START_CLASS_NOT_FOUND : START_INTENT_NOT_RESOLVED;
      }
    }
    int firstFlags = intents[0].getFlags();
    if ((firstFlags & (FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TASK))
        == (FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TASK)) {
      for (ActivityRecord r : new java.util.ArrayList<>(stack)) {
        if (r.state != STATE_RESUMED) finishQuietly(r, RESULT_CANCELED, null);
        else r.finishing = true;  // paused when the last intent starts, then destroyed
      }
    }
    for (int i = 0; i < intents.length - 1; i++) addRecord(intents[i], infos[i], intents[i].getFlags(), null, null, -1);
    int last = intents.length - 1;
    return startActivity(null, packageName, null, intents[last], resolvedTypes != null ? resolvedTypes[last] : null,
        null, null, -1, 0, null, null);
  }

  /** ActivityTaskManagerInternal.sendActivityResult: an activity result pending intent was sent. */
  synchronized void sendActivityResult(IBinder token, String resultWho, int requestCode, int resultCode, Intent data) {
    ActivityRecord r = activities.get(token);
    if (r != null) sendResult(r, resultWho, requestCode, resultCode, data);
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

  /** A new ActivityRecord on top of the task. */
  private ActivityRecord addRecord(Intent intent, ActivityInfo info, int launchFlags, ActivityRecord resultTo,
      String resultWho, int requestCode) {
    ActivityRecord next = new ActivityRecord(new Binder(), intent, info);
    next.noHistory = (launchFlags & FLAG_ACTIVITY_NO_HISTORY) != 0 || (info.flags & INFO_FLAG_NO_HISTORY) != 0;
    if (resultTo != null) {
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

  /** Task.findActivityInHistory: the topmost live instance of the activity. */
  private ActivityRecord findInHistory(ActivityInfo info) {
    for (ActivityRecord r : stack) if (!r.finishing && sameComponent(r.info, info)) return r;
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
    if (rec.state != STATE_STOPPED) stopActivity(rec);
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
    if (to.state == STATE_RESUMED && sApplicationThread != null) {
      java.util.List<Object> list = new java.util.ArrayList<>();
      list.add(Reflect.newInstance(Reflect.type("android.app.ResultInfo"), who, requestCode, resultCode, data,
          new Binder()));
      schedule(Reflect.newInstance(Reflect.type("android.app.servertransaction.ActivityResultItem"), to.token, list));
      return;
    }
    addResult(to, who, requestCode, resultCode, data);
  }

  /**
   * ActivityRecord.deliverNewIntentLocked: onNewIntent at once for a resumed or paused activity
   * (resumed again after it), otherwise kept for its next resume.
   */
  private void deliverNewIntent(ActivityRecord rec, Intent intent, String referrer) {
    Object ri = Reflect.newInstance(Reflect.type("com.android.internal.content.ReferrerIntent"), new Intent(intent),
        referrer);
    if ((rec.state == STATE_RESUMED || rec.state == STATE_PAUSED) && sApplicationThread != null) {
      java.util.List<Object> list = new java.util.ArrayList<>();
      list.add(ri);
      schedule(Reflect.newInstance(Reflect.type("android.app.servertransaction.NewIntentItem"), rec.token, list,
          rec.state == STATE_RESUMED));
      return;
    }
    if (rec.newIntents == null) rec.newIntents = new java.util.ArrayList<>();
    rec.newIntents.add(ri);
  }

  private void schedule(Object item) {
    Object thread = sApplicationThread;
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

  private ActivityInfo resolveActivity(Intent intent) {
    ComponentName cn = intent.getComponent();
    if (cn != null && sPackageService != null) {
      return sPackageService.getActivityInfo(cn, 0, 0);
    }
    if (sPackageService != null) {
      android.content.pm.ResolveInfo ri = sPackageService.resolveIntent(intent, null, 0, 0);
      if (ri != null) return ri.activityInfo;
    }
    return null;
  }

  void onActivityPaused(IBinder token) {
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      if (rec != null) rec.state = STATE_PAUSED;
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
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      if (rec != null && !rec.finishing) rec.state = STATE_RESUMED;
      // An activity finishing before it was ever shown (finish() in onCreate) hides nothing:
      // the activities under it are not stopped (they only stop once another one is visible).
      for (ActivityRecord r : rec != null && rec.finishing ? new ArrayDeque<ActivityRecord>() : stack) {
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
    Runnable r = onResumed;
    if (r != null) r.run();
  }

  private final java.util.List<ActivityRecord> pendingNoHistory = new java.util.ArrayList<>();

  void onActivityStopped(IBinder token) {
    boolean movedToBack;
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      if (rec != null) rec.state = STATE_STOPPED;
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
    ActivityRecord root = stack.peekLast();
    return r != null && r == root && stack.peek() == r && root.launchedFromHome && isMainIntent(root.intent);
  }

  /** ActivityRecord.isMainIntent. */
  private static boolean isMainIntent(Intent intent) {
    return "android.intent.action.MAIN".equals(intent.getAction())
        && intent.hasCategory("android.intent.category.LAUNCHER") && intent.getCategories().size() == 1
        && intent.getData() == null && intent.getType() == null;
  }

  /** moveActivityTaskToBackInner: the home screen comes in front, the activity pauses then stops. */
  private synchronized void moveTaskToBack(IBinder token) {
    ActivityRecord rec = activities.get(token);
    if (rec == null || movingToBack) return;
    movingToBack = true;
    if (rec.state == STATE_RESUMED) {
      pauseActivity(rec, false);
    } else if (rec.state == STATE_PAUSED) {
      stopActivity(rec);
    }
  }

  void onActivityDestroyed(IBinder token) {
    synchronized (this) {
      activities.remove(token);
    }
  }

  boolean doFinishActivity(IBinder token, int resultCode, Intent resultData) {
    synchronized (this) {
      ActivityRecord rec = activities.get(token);
      if (rec == null) return false;
      if (rec.finishing) return true;
      rec.finishing = true;
      // ActivityRecord.finishActivityResults then addResultLocked on the activity that asked.
      if (rec.resultTo != null && !rec.resultTo.finishing) {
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

  private void launchAndResume(ActivityRecord rec) {
    Object thread = sApplicationThread;
    if (thread == null) return;
    rec.state = STATE_RESUMED;  // set when the resume is scheduled, as resumeTopActivity does
    updateRotation();  // ensureVisibilityAndConfig: the display turns before the launch
    rec.lastConfig = DisplayService.displayConfiguration();
    try {
      Object clientController = client;
      Object launch = Reflect.newInstance(Reflect.type("android.app.servertransaction.LaunchActivityItem"),
          rec.token, rec.intent, 0, rec.info, rec.lastConfig,
          Reflect.newInstance(Reflect.type("android.content.res.Configuration")),
          0, null, null, PROCESS_STATE_TOP, null, null, null, null, null, true, null,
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
    Object thread = sApplicationThread;
    if (thread == null) return;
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
    Object thread = sApplicationThread;
    if (thread == null) return;
    rec.state = STATE_RESUMED;  // set when the resume is scheduled, as resumeTopActivity does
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

  private void stopActivity(ActivityRecord rec) {
    Object thread = sApplicationThread;
    if (thread == null) return;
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
    Object thread = sApplicationThread;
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
    schedule(Reflect.newInstance(Reflect.type("android.app.servertransaction.ConfigurationChangeItem"),
        DisplayService.displayConfiguration(), 0));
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
    if (rec.lastConfig == null || sApplicationThread == null) return false;
    Object config = DisplayService.displayConfiguration();
    int changes = (Integer) Reflect.call(rec.lastConfig, "diff", config) & ~CONFIG_WINDOW_CONFIGURATION;
    if (changes == 0) return false;
    rec.lastConfig = config;
    int handled = rec.info.getRealConfigChanged();
    if ((handled & CONFIG_RESOURCES_UNUSED) == 0 && (changes & ~handled) != 0) {
      relaunch(rec, changes);
      return true;
    }
    schedule(Reflect.newInstance(Reflect.type("android.app.servertransaction.ActivityConfigurationChangeItem"),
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
    Object thread = sApplicationThread;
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

  synchronized int getRequestedOrientation(IBinder token) {
    ActivityRecord rec = activities.get(token);
    return rec != null ? rec.requestedOrientation : -1;
  }

  /** The per-activity calls of android.app.ActivityClient. */
  static final class ActivityClient extends IActivityClientController.Stub {
    private final ActivityTaskService service;

    ActivityClient(ActivityTaskService service) {
      this.service = service;
    }

    @Override
    public void setTaskDescription(IBinder token, ActivityManager.TaskDescription description) {}

    @Override
    public void activityResumed(IBinder token, boolean handleSplashScreenExit) {
      service.onActivityResumed(token);
    }

    @Override
    public boolean finishActivity(IBinder token, int resultCode, Intent resultData, int finishTask) {
      return service.doFinishActivity(token, resultCode, resultData);
    }

    @Override
    public void activityPaused(IBinder token) {
      service.onActivityPaused(token);
    }

    @Override
    public void activityStopped(IBinder token, Bundle state, PersistableBundle persistentState,
        HandoffActivityData handoffActivityData, CharSequence description) {
      service.onActivityStopped(token);
    }

    @Override
    public void activityDestroyed(IBinder token) {
      service.onActivityDestroyed(token);
    }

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
      if (callback != null) callback.requestFinish();  // a local callback: no RemoteException
    }
  }
}
