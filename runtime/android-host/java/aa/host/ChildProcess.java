package aa.host;

/**
 * The entry point of a child process (ADR-011, anyandroid exec --process <name> --binder-pipe
 * <pipe>): links to the parent process and starts its binder threads; then runs its entry if
 * any (a class with a static child() method, for tests) and serves until told to end, or else
 * is an application process (ActivityThread.main). It ends when told to, or when its parent
 * (system_server) dies.
 */
public final class ChildProcess {
  private ChildProcess() {}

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
    // ZygoteInit.warmUpJcaProviders: every process gets the AndroidKeyStore providers (the first
    // one installs them in SystemServer, after keystore2).
    Reflect.callStatic(Reflect.type("android.security.keystore2.AndroidKeyStoreProvider"), "install");
    ProcessLauncher.prelude();
    android.app.ActivityThread.main(new String[0]);
  }

  private static native void nativeLink();

  private static native void nativeAwaitExit();
}
