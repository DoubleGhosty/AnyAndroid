package aa.host;

import aa.host.services.ActivityService;
import aa.host.services.ActivityTaskService;
import aa.host.services.DisplayService;
import android.app.ActivityThread;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.IPackageManager;
import android.content.pm.ResolveInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import java.util.ArrayList;

/**
 * Start of an application by the framework's own path (ADR-006 J5), as zygote and
 * system_server do it: ActivityThread.main attaches the process to the "activity" service,
 * which hands it to this launcher; the launcher binds the application (bindApplication) and
 * sends the launch of its launcher activity as a ClientTransaction (LaunchActivityItem then
 * ResumeActivityItem). The real handlers of ActivityThread run both on the main Looper. Once
 * the activity reports itself resumed, the main loop is left by a {@link Stop}.
 */
public final class ProcessLauncher implements ActivityService.AttachHandler {
  /** ActivityManager.PROCESS_STATE_TOP. */
  private static final int PROCESS_STATE_TOP = 2;

  /** Thrown on the main thread to leave Looper.loop (the main Looper cannot quit). */
  static final class Stop extends RuntimeException {
    Stop() {
      super("arrêt du lanceur", null, false, false);
    }
  }

  private final String pkg;
  /** --data URI: the data of the launch intent (a page for a browser), as an "am start -d". */
  private static String launchData;
  /**
   * --action ACTION: the launch intent's action instead of MAIN with LAUNCHER, as an "am start
   * -a" limited to the package (an application without a launcher icon: GmsCore, entered by
   * Settings' "Google", com.android.settings.action.EXTRA_SETTINGS).
   */
  private static String launchAction;
  // --type: the launch intent's MIME type (with --data), resolved with it as an intent filter's
  // <data android:mimeType> requires.
  private static String launchType;

  private ProcessLauncher(String pkg) {
    this.pkg = pkg;
  }

  /**
   * {@code main(package [--until-resumed])}: with --until-resumed (the tests), the process ends
   * once the activity is in the foreground; otherwise the application runs until the process is
   * ended (its window closed).
   */
  /**
   * Diagnostics: with AA_STACKS_AFTER_MS set, every thread's Java stack is written to the error
   * output once that many milliseconds have passed (a process that hangs shows where); with
   * AA_STACKS_EVERY_MS too, again at that interval (a hang whose moment is not known, in an
   * interactive session).
   */
  static void dumpStacksLater() {
    // The host's environment, which System.getenv does not show (the Android environment).
    long after = nativeStacksAfterMs();
    if (after < 0) return;
    long every = nativeStacksEveryMs();
    Thread t = new Thread(() -> {
      long wait = after;
      do {
        try {
          Thread.sleep(wait);
        } catch (InterruptedException e) {
          return;
        }
        // One write per process: they share the error output.
        StringBuilder all = new StringBuilder("piles des fils (" + System.nanoTime() / 1000000 + " ms, processus "
            + ActivityThread.currentProcessName() + ") :\n");
        for (java.util.Map.Entry<Thread, StackTraceElement[]> e : Thread.getAllStackTraces().entrySet()) {
          all.append("pile de « ").append(e.getKey().getName()).append(" » (").append(e.getKey().getState()).append(") :\n");
          for (StackTraceElement f : e.getValue()) all.append("    at ").append(f).append('\n');
        }
        byte[] bytes = all.append("fin des piles\n").toString().getBytes(java.nio.charset.StandardCharsets.UTF_8);
        System.err.write(bytes, 0, bytes.length);
        System.err.flush();
        wait = every;
      } while (every > 0);
    }, "AnyAndroid-stacks");
    t.setDaemon(true);
    t.start();
  }

  /** AA_STACKS_AFTER_MS of the host's environment, -1 when unset (framework_natives.cpp). */
  private static native long nativeStacksAfterMs();

  /** AA_STACKS_EVERY_MS of the host's environment, -1 when unset. */
  private static native long nativeStacksEveryMs();

  /** True in the first process (system_server, and the application's unless --system-server). */
  private static boolean firstProcess;

  /**
   * Ends the run from a probe's own thread, on the main Looper of the first process (see
   * --probe); from a probe that runs in the application's process (--system-server), through
   * the first process's "aa.launcher" service.
   */
  public static void endFromProbe() {
    if (!firstProcess) {
      try {
        android.os.IBinder launcher = android.os.ServiceManager.getService("aa.launcher");
        android.os.Parcel data = android.os.Parcel.obtain();
        android.os.Parcel reply = android.os.Parcel.obtain();
        launcher.transact(1, data, reply, 0);
        data.recycle();
        reply.recycle();
      } catch (android.os.RemoteException e) {
        throw new IllegalStateException(e);
      }
      return;
    }
    new Handler(Looper.getMainLooper()).post(() -> {
      throw new Stop();
    });
  }

  /**
   * The PC's network as system_server sees it, from a probe of any process: `state` (null: none)
   * while `simulated`, Windows' otherwise (ConnectivityService.simulate).
   */
  public static void networkFromProbe(boolean simulated, String[] state) {
    if (firstProcess) {
      aa.host.services.ConnectivityService.simulate(simulated, state);
      return;
    }
    android.os.Parcel data = android.os.Parcel.obtain();
    android.os.Parcel reply = android.os.Parcel.obtain();
    try {
      data.writeInt(simulated ? 1 : 0);
      data.writeInt(state == null ? -1 : state.length);
      if (state != null) {
        for (String line : state) data.writeString(line);
      }
      android.os.ServiceManager.getService("aa.launcher").transact(2, data, reply, 0);
    } catch (android.os.RemoteException e) {
      throw new IllegalStateException(e);
    } finally {
      data.recycle();
      reply.recycle();
    }
  }

  /** `adb shell pm grant` or `pm revoke`, from a probe of any process: a runtime permission of the package. */
  public static void permissionFromProbe(String packageName, String permission, boolean granted) {
    try {
      if (firstProcess) {
        aa.host.services.PermissionService.setFromProbe(
            (aa.host.services.PermissionService) android.os.ServiceManager.getService("permissionmgr"), packageName, permission,
            granted);
        return;
      }
      android.os.Parcel data = android.os.Parcel.obtain();
      android.os.Parcel reply = android.os.Parcel.obtain();
      data.writeString(packageName);
      data.writeString(permission);
      data.writeInt(granted ? 1 : 0);
      android.os.ServiceManager.getService("aa.launcher").transact(3, data, reply, 0);
      Reflect.call(reply, "readException");
      data.recycle();
      reply.recycle();
    } catch (android.os.RemoteException e) {
      throw new IllegalStateException(e);
    }
  }

  /** `adb shell appops set`, from a probe of any process: the mode of a package's operation. */
  public static void appOpFromProbe(String packageName, int op, int mode) {
    if (firstProcess) {
      aa.host.services.AppOpsService.setFromProbe(
          (aa.host.services.AppOpsService) android.os.ServiceManager.getService("appops"), packageName, op, mode);
      return;
    }
    android.os.Parcel data = android.os.Parcel.obtain();
    data.writeString(packageName);
    data.writeInt(op);
    data.writeInt(mode);
    ask(4, data);
  }

  /** The clients of the providers and what is asked of the host (LocationService.stateFromProbe), without a position. */
  public static String locationFromProbe() {
    if (firstProcess) return aa.host.services.LocationService.stateFromProbe();
    return ask(5, android.os.Parcel.obtain());
  }

  private static String ask(int code, android.os.Parcel data) {
    android.os.Parcel reply = android.os.Parcel.obtain();
    try {
      android.os.ServiceManager.getService("aa.launcher").transact(code, data, reply, 0);
      Reflect.call(reply, "readException");
      return reply.readString();
    } catch (android.os.RemoteException e) {
      throw new IllegalStateException(e);
    } finally {
      data.recycle();
      reply.recycle();
    }
  }

  /** What the first process does for a probe of another one: the ...FromProbe methods. */
  private static final class EndService extends android.os.Binder {
    private final boolean probing;

    EndService(boolean probing) {
      this.probing = probing;
    }

    @Override
    protected boolean onTransact(int code, android.os.Parcel data, android.os.Parcel reply, int flags) {
      // Any application can reach this service: without a probe it must not give itself a permission here.
      if (!probing) throw new SecurityException("aa.launcher answers the probes only");
      if (code == 2) {
        boolean simulated = data.readInt() != 0;
        int n = data.readInt();
        String[] state = n < 0 ? null : new String[n];
        for (int i = 0; i < n; i++) state[i] = data.readString();
        networkFromProbe(simulated, state);
        return true;
      }
      if (code == 3) {
        permissionFromProbe(data.readString(), data.readString(), data.readInt() != 0);
        Reflect.call(reply, "writeNoException");
        return true;
      }
      if (code == 4 || code == 5) {
        String answer = null;
        if (code == 4) appOpFromProbe(data.readString(), data.readInt(), data.readInt());
        else answer = locationFromProbe();
        Reflect.call(reply, "writeNoException");
        reply.writeString(answer);
        return true;
      }
      if (code != 1) return false;
      endFromProbe();
      return true;
    }
  }

  public static void main(String[] args) {
    firstProcess = true;
    dumpStacksLater();
    for (int i = 1; i + 1 < args.length; i++) {
      if (args[i].equals("--data")) launchData = args[i + 1];
      if (args[i].equals("--action")) launchAction = args[i + 1];
      if (args[i].equals("--type")) launchType = args[i + 1];
    }
    ActivityService.onAttach(new ProcessLauncher(args[0]));
    boolean untilResumed = args.length > 1 && args[1].equals("--until-resumed");
    // --probe <class>: once the activity is in the foreground, <class>.run(Application) on the
    // main thread (PlatformProbe), then the process ends; a run that returns Boolean.FALSE leaves
    // the process running (the main Looper free) and ends it itself later (endFromProbe).
    String probe = args.length > 2 && args[1].equals("--probe") ? args[2] : null;
    boolean[] probed = {false};
    // The application's process tells when an activity is in the foreground: this one when it
    // is the application's, else the child (ADR-012 M2e, Launcher.LifecycleLog).
    boolean apart = Processes.systemServer();
    ActivityTaskService.onResumed = () -> new Handler(Looper.getMainLooper()).post(() -> {
      if (!apart) Launcher.log("activité au premier plan");
      onForeground(untilResumed, probe, probed);
    });
    ActivityTaskService.onStackEmpty = () -> new Handler(Looper.getMainLooper()).post(() -> {
      Launcher.log("pile d'activités vide");
      throw new Stop();
    });
    // Without a home screen to show, a task sent to the back ends the process, as the system
    // would end a cached process later; not while a probe runs, which ends the run itself.
    ActivityTaskService.onTaskMovedToBack = () -> new Handler(Looper.getMainLooper()).post(() -> {
      Launcher.log("tâche passée en arrière-plan");
      if (!probed[0]) throw new Stop();
    });
    prelude();
    if (Processes.systemServer()) android.os.ServiceManager.addService("aa.launcher", new EndService(probe != null));
    Launcher.log("démarrage : ActivityThread.main");
    try {
      ActivityThread.main(new String[0]);
    } catch (Stop stop) {
      Launcher.log("boucle principale quittée");
    }
    // An Android process ends when it is killed, not when main returns: the
    // framework's HandlerThreads are not daemons.
    System.exit(ActivityTaskService.emptiedByCrash ? 1 : 0);
  }

  /** On the main Looper once an activity is in the foreground: --until-resumed, then --probe. */
  private static void onForeground(boolean untilResumed, String probe, boolean[] probed) {
    if (untilResumed) {
      // The application is a child (M2e): its first frame reaches the compositor before the end.
      if (Processes.systemServer()) {
        try {
          ProcessDebug.awaitDrawn(ActivityTaskService.topProcessName());
        } catch (Exception e) {
          throw new IllegalStateException(e);
        }
      }
      throw new Stop();
    }
    if (probe != null && !probed[0]) {
      probed[0] = true;
      try {
        if (Processes.systemServer()) {
          // The application is a child (M2e): the probe runs there, with its Application.
          if (ProcessDebug.runProbe(ActivityTaskService.topProcessName(), probe)) return;
        } else {
          Object result = Class.forName(probe).getMethod("run", Object.class).invoke(null, ActivityThread.currentApplication());
          if (Boolean.FALSE.equals(result)) return;
        }
      } catch (Exception e) {
        throw new IllegalStateException(e);
      }
      throw new Stop();
    }
  }

  /** What every process of an application does before ActivityThread.main (also a child, ADR-011). */
  static void prelude() {
    preload();
    identified();
  }

  /** The part of it that does not depend on the application (ChildProcess.prepare). */
  static void preload() {
    // Software drawing (ADR-006 §3): ViewRootImpl draws through drawSoftware, without HWUI.
    Reflect.setStatic(Reflect.type("android.view.ThreadedRenderer"), "sRendererEnabled", false);
    // What zygote preloads for every process (ZygoteInit.preloadCompatConfig): the compat rules
    // of /system/etc/compatconfig. AppCompatCallbacks checks a change against them with the
    // application's target SDK. Without them, every change reads as enabled, those gated on a
    // newer target SDK too: ENFORCE_EDGE_TO_EDGE then drew the content under the action bar.
    Reflect.callStatic(Reflect.type("com.android.internal.compat.CompatibilityRules"), "loadSystemRules");
  }

  /** The part that needs the process's uid. */
  static void identified() {
    // The application's WebView over WebView2, when it is there (ADR-010).
    aa.host.webkit.WebViewHost.install();
    // The cameras it opens live in this process, where its surfaces are.
    CameraClient.install();
  }

  @Override
  public void attached(android.app.IApplicationThread thread) {
    try {
      IPackageManager pm = ActivityThread.getPackageManager();
      ApplicationInfo ai = pm.getApplicationInfo(pkg, 0, 0);
      if (Processes.systemServer()) {
        attachedAsSystemServer(thread, ai, pm);
        return;
      }
      Launcher.log("processus attaché : " + ai.processName);
      ActivityTaskService.sApplicationThread = thread;
      ActivityTaskService.sPackageName = pkg;
      ActivityTaskService.sPackageService = (aa.host.services.PackageService) android.os.ServiceManager.getService("package");
      bindApplication(thread, ai, ai.processName, pm, true);
      // After BIND_APPLICATION, before the launch: the Application exists.
      new Handler(Looper.getMainLooper()).post(() -> {
        ActivityThread.currentApplication().registerActivityLifecycleCallbacks(new Launcher.LifecycleLog());
        Launcher.log("application : " + ActivityThread.currentApplication().getClass().getName());
      });
      launch(thread, pm);
    } catch (Exception e) {
      throw e instanceof RuntimeException ? (RuntimeException) e : new IllegalStateException(e);
    }
  }

  /**
   * exec --system-server (ADR-012 M2e): this process is system_server alone, bound as the
   * platform package ("android", process "system") as ActivityThread.systemMain makes it; the
   * application's main process is started as a child, its initial activity launched there once
   * it attaches. If it dies (an application that restarts itself), the run goes on and its
   * activities are relaunched in a new one (ActivityTaskService.processDied).
   */
  private void attachedAsSystemServer(android.app.IApplicationThread thread, ApplicationInfo app, IPackageManager pm)
      throws Exception {
    ApplicationInfo system = pm.getApplicationInfo("android", 0, 0);
    Launcher.log("processus attaché : " + system.processName + " (system_server seul)");
    ActivityTaskService.sApplicationThread = thread;
    ActivityTaskService.sPackageName = pkg;
    ActivityTaskService.sPackageService = (aa.host.services.PackageService) android.os.ServiceManager.getService("package");
    bindApplication(thread, system, system.processName, pm, true);
    // The initial activity's process: its android:process, else the application's main one.
    ActivityInfo initial = launchIntent(pm).info;
    String main = initial.processName != null ? initial.processName : app.processName;
    ActivityTaskService.whenProcessAttached(main, pkg, () -> {
      try {
        launch(ActivityTaskService.processThread(main), pm);
      } catch (Exception e) {
        throw e instanceof RuntimeException ? (RuntimeException) e : new IllegalStateException(e);
      }
    }, () -> {
      Launcher.log("processus principal " + main + " non démarré");
      endFromProbe();
    });
  }

  private static Object systemSharedMemoryFd;

  /**
   * IApplicationThread.bindApplication, with what system_server passes for a plain app, for the
   * process `processName` of the application. `sameProcess`: the application's first process,
   * which is also system_server here; a child process (ADR-011) is a fresh process of its own.
   */
  public static void bindApplication(Object thread, ApplicationInfo ai, String processName, IPackageManager pm,
      boolean sameProcess) throws android.os.RemoteException {
    Class<?> asm = Reflect.type("com.android.internal.os.ApplicationSharedMemory");
    // system_server's read-only descriptor of its shared memory (AMS keeps it from boot): taken
    // before the first process's application replaces the instance with its own mapping.
    synchronized (ProcessLauncher.class) {
      if (systemSharedMemoryFd == null) {
        systemSharedMemoryFd = Reflect.call(Reflect.callStatic(asm, "getInstance"), "getReadOnlyFileDescriptor");
      }
    }
    Object sharedMemoryFd = systemSharedMemoryFd;
    // ContentProviderHelper.generateApplicationProvidersLocked: the providers of the process,
    // which ActivityThread installs before Application.onCreate (STOCK_PM_FLAGS
    // GET_SHARED_LIBRARY_FILES, GET_URI_PERMISSION_PATTERNS, MATCH_DIRECT_BOOT_AUTO).
    java.util.List<?> own = pm.queryContentProviders(processName, ai.uid, 0x400 | 0x800 | 0x10000000L, null).getList();
    Object providers = Reflect.callStatic(Reflect.type("android.content.pm.ProviderInfoList"), "fromList", new ArrayList<>(own));
    Object compat = Reflect.getStatic(Reflect.type("android.content.res.CompatibilityInfo"), "DEFAULT_COMPATIBILITY_INFO");
    // system_server and the application share this process: the application installs its own
    // copy of the system features, read back from the shared memory, as in a fresh process.
    if (sameProcess) {
      // A transaction would give the application a duplicate of the descriptor, which it closes
      // once mapped: the direct call does the same, system_server's own one stays open for the
      // application's other processes (ADR-011).
      sharedMemoryFd = Reflect.callStatic(Reflect.type("android.system.Os"), "dup", sharedMemoryFd);
      Reflect.callStatic(Reflect.type("android.content.pm.SystemFeaturesCache"), "clearInstance");
      Reflect.setStatic(asm, "sInstance", null);  // likewise its read-only mapping of the shared memory
    }
    Reflect.call(thread, "bindApplication",
        processName, ai, null, null, false, providers,
        null, null, null, null, null,  // instrumentation, profiler, arguments, watcher, UI automation
        0, false, false, false, false,  // debug mode, binder tracking, allocations, backup, persistent
        configuration(), compat, null, new Bundle(), "unknown",  // services, core settings, serial
        // Autofill, content capture, then the compat changes: system_server only sends the ones
        // that differ from the preloaded rules, that is overrides (none here) and the changes
        // of the APEX modules' compat configs, which zygote does not preload and this host does
        // not read (they stay enabled); none to log.
        null, null, new long[0], new long[0], new long[0], false,
        null, sharedMemoryFd, 0L, 0L);  // font map: the preinstalled one is loaded
  }

  /** LaunchActivityItem then ResumeActivityItem, in one ClientTransaction. */
  /** The launch intent and its activity. */
  private static final class LaunchIntent {
    Intent intent;
    ActivityInfo info;
  }

  private static void setData(Intent intent, android.net.Uri data) {
    if (data != null && launchType != null) Reflect.call(intent, "setDataAndType", data, launchType);
    if (data != null && launchType == null) Reflect.call(intent, "setData", data);
  }

  /** The launch intent (MAIN and LAUNCHER, or --action, with --data and --type) and its activity. */
  private LaunchIntent launchIntent(IPackageManager pm) throws Exception {
    Intent intent = new Intent(launchAction != null ? launchAction : "android.intent.action.MAIN");
    if (launchAction == null) intent.addCategory("android.intent.category.LAUNCHER");
    intent.setPackage(pkg);
    // With --action, the data takes part in the resolution, as for startActivity (the filters'
    // <data>); the launcher activity (MAIN, LAUNCHER) is found without it, the data then given to it.
    android.net.Uri data = launchData != null ? android.net.Uri.parse(launchData) : null;
    if (launchAction != null) setData(intent, data);
    ResolveInfo ri = pm.resolveIntent(intent, launchAction != null ? launchType : null, 0, 0);
    if (ri == null) throw new IllegalStateException("[AnyAndroid] pas d'activité de lancement dans " + pkg);
    ActivityInfo info = ri.activityInfo;
    intent.setComponent(new ComponentName(pkg, info.name));
    if (launchAction == null) setData(intent, data);
    LaunchIntent out = new LaunchIntent();
    out.intent = intent;
    out.info = info;
    return out;
  }

  private void launch(Object thread, IPackageManager pm) throws Exception {
    LaunchIntent launch0 = launchIntent(pm);
    Intent intent = launch0.intent;
    ActivityInfo info = launch0.info;
    IBinder token = new Binder();
    Object client = Reflect.call(Reflect.callStatic(Reflect.type("android.app.ActivityTaskManager"), "getService"),
        "getActivityClientController");
    Object launch = Reflect.newInstance(Reflect.type("android.app.servertransaction.LaunchActivityItem"),
        token, intent, 0, info, configuration(), Reflect.newInstance(Reflect.type("android.content.res.Configuration")),
        0, null, null, PROCESS_STATE_TOP, null, null, null, null, null, true, null,
        new Binder(), client, new Binder(), false, null, new Binder(),
        Reflect.newInstance(Reflect.type("android.window.ActivityWindowInfo")), 0);
    Object resume = Reflect.newInstance(Reflect.type("android.app.servertransaction.ResumeActivityItem"),
        token, PROCESS_STATE_TOP, true, false);
    ActivityTaskService.recordInitialActivity(token, intent, info, thread);
    Object transaction = Reflect.newInstance(Reflect.type("android.app.servertransaction.ClientTransaction"), thread);
    Reflect.call(transaction, "addTransactionItem", launch);
    Reflect.call(transaction, "addTransactionItem", resume);
    Reflect.call(thread, "scheduleTransaction", transaction);
  }

  /** The global configuration, with the window configuration of a full-screen window. */
  private static Object configuration() {
    return DisplayService.displayConfiguration();
  }
}
