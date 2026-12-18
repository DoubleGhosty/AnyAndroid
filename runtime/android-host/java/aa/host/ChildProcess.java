package aa.host;

/**
 * The entry point of a child process (ADR-011, anyandroid exec --process <name> --binder-pipe
 * <pipe>): links to the parent process, starts its binder threads, runs its entry if any (a class
 * with a static child() method), then serves until told to end or the parent dies.
 */
public final class ChildProcess {
  private ChildProcess() {}

  public static void main(String[] args) throws Exception {
    ProcessLauncher.dumpStacksLater();
    nativeLink();
    BinderPool.start();
    if (args.length > 0) Class.forName(args[0]).getMethod("child").invoke(null);
    nativeAwaitExit();
  }

  private static native void nativeLink();

  private static native void nativeAwaitExit();
}
