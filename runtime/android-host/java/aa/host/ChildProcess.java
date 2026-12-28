package aa.host;

/**
 * The entry point of a child process (ADR-011, anyandroid exec --process <name> --binder-pipe
 * <pipe>): links to the parent process and starts its binder threads; then runs its entry if
 * any (a class with a static child() method, for tests) and serves until told to end, or else
 * is an application process (ActivityThread.main). It ends when told to, or when its parent
 * (system_server) dies.
 */
public final class ChildProcess {
  private static boolean prepared;

  private ChildProcess() {}

  /**
   * exec --prepared: what every application process does first, whoever it becomes, done before it
   * is asked for (called by cmd_exec, which then waits for the process's identity). As zygote's
   * ZygoteInit.preload and Zygote.usapMain: nothing here may depend on the package or its uid.
   */
  static void prepareAhead() {
    prepare();
    preloadWhileUnidentified();
  }

  private static void prepare() {
    // Every process gets the AndroidKeyStore providers (the first one installs them in SystemServer,
    // after keystore2).
    Reflect.callStatic(Reflect.type("android.security.keystore2.AndroidKeyStoreProvider"), "install");
    ProcessLauncher.preload();
    prepared = true;
  }

  /**
   * Zygote's preloading that only saves time later, a step at a time until the identity is there:
   * by then the application is waiting. Android's list of preloaded classes is not read: with no
   * image to share, loading its 18 000 classes would cost far more than the wait.
   */
  private static void preloadWhileUnidentified() {
    // Typeface's initialisation reads /system/etc/fonts.xml, with ICU4J's locale data.
    if (!nativeIdentified()) Reflect.type("android.graphics.Typeface");
    // ZygoteInit.preload, warmUpJcaProviders.
    if (!nativeIdentified()) Reflect.callStatic(Reflect.type("android.content.res.Resources"), "preloadResources");
    for (java.security.Provider provider : java.security.Security.getProviders()) {
      if (nativeIdentified()) return;
      Reflect.call(provider, "warmUpServiceProvision");
    }
  }

  public static void main(String[] args) throws Exception {
    ProcessLauncher.dumpStacksLater();
    nativeLink();
    BinderPool.start();
    if (args.length > 0) {
      Class.forName(args[0]).getMethod("child").invoke(null);
      nativeAwaitExit();
      return;
    }
    // An application process: ActivityThread.main attaches to the parent's ActivityManager,
    // which binds it with its process name and sends it its components. It ends when killed.
    if (!prepared) prepare();
    ProcessLauncher.identified();
    mountSharedUserData();
    android.os.Looper.setObserver(new LifecycleHook());
    android.app.ActivityThread.main(new String[0]);
  }

  /**
   * The data directories of the packages with this process's uid (android:sharedUserId) are its to use too; those of a
   * package installed later come from system_server (Processes.shareData).
   */
  private static void mountSharedUserData() {
    try {
      String[] names = android.app.ActivityThread.getPackageManager().getPackagesForUid(android.os.Process.myUid());
      if (names == null) return;
      for (String name : names) if (!name.equals("android")) nativeMountSharedUserData(name);
    } catch (android.os.RemoteException e) {
      throw new IllegalStateException(e);
    }
  }

  /** installd's data directories of another package, those of its own processes. */
  public static native boolean nativeMountSharedUserData(String packageName);

  /**
   * The lifecycle log of the activities of this process (ADR-012 M2c), as the first process has
   * it: registered on the main thread right after the message that created the Application
   * (BIND_APPLICATION), before any activity is launched; then the observer goes.
   */
  private static final class LifecycleHook implements android.os.Looper.Observer {
    @Override
    public Object messageDispatchStarting() {
      return null;
    }

    @Override
    public void messageDispatched(Object token, android.os.Message msg) {
      if (android.os.Looper.myLooper() != android.os.Looper.getMainLooper()) return;
      android.app.Application app = android.app.ActivityThread.currentApplication();
      if (app == null) return;
      android.os.Looper.setObserver(null);
      // With a system_server of its own (its "aa.launcher" service, ADR-012 M2e), this process
      // also tells when one of its activities is in the foreground.
      boolean foreground = Reflect.callStatic(Reflect.type("android.os.ServiceManager"), "checkService", "aa.launcher") != null;
      app.registerActivityLifecycleCallbacks(new Launcher.LifecycleLog(foreground));
      ProcessDebug.publish(android.app.Application.getProcessName());
      // The application's main process (a child with a system_server of its own, ADR-012 M2e)
      // tells its Application, as the first process does when it is the application's.
      android.content.pm.ApplicationInfo ai = (android.content.pm.ApplicationInfo) Reflect.call(app, "getApplicationInfo");
      if (android.app.Application.getProcessName().equals(ai.processName)) {
        Launcher.log("application : " + app.getClass().getName());
      }
    }

    @Override
    public void dispatchingThrewException(Object token, android.os.Message msg, Exception exception) {}
  }

  private static native void nativeLink();

  /** In a process prepared in advance: whether system_server has already told who it becomes. */
  private static native boolean nativeIdentified();

  private static native void nativeAwaitExit();
}
