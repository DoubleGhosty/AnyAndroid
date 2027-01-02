package aa.host;

/**
 * The other processes of the application (ADR-011): each android:process is a process of its own,
 * started here as a child of this one (the first process, also system_server) and linked to it
 * by a named pipe that carries Binder transactions.
 */
public final class Processes {
  private Processes() {}

  /**
   * Starts the process `name` and waits until it is linked; its pid. `entry`, if not null, is a
   * class whose static method child() the new process runs once linked.
   */
  public static int start(String name, String entry) {
    return start(name, entry, null, -1);
  }

  /**
   * Starts the process `name` of another package (ADR-012): its APK (a system application's:
   * "image:" and its path in the system image) and its uid.
   */
  public static int start(String name, String entry, String apk, int uid) {
    BinderPool.start();
    return nativeStart(name, entry, apk, uid);
  }

  /** Whether each android:process of the application is a process of its own (exec --processes). */
  public static boolean enabled() {
    return nativeEnabled();
  }

  /**
   * exec --system-server (ADR-012 M2e): this first process is system_server alone; the
   * application's main process is a child like its others.
   */
  public static boolean systemServer() {
    return nativeSystemServer();
  }

  /** The name of a child process of this one (null for any other pid). */
  public static String nameOf(int pid) {
    return nativeNameOf(pid);
  }

  /** Told when a child process dies (its link ended). */
  public static volatile java.util.function.IntConsumer onDeath;

  /** Called by the native binder pool when a child process's link ends. */
  static void died(int pid) {
    java.util.function.IntConsumer listener = onDeath;
    if (listener != null) listener.accept(pid);
  }

  /** Asks the process to end and waits for it; its exit code. */
  public static int stop(int pid) {
    return nativeStop(pid);
  }

  /** Gives the child process `pid` the data directories of a package installed with its uid (android:sharedUserId). */
  public static void shareData(int pid, String packageName) {
    nativeShareData(pid, packageName);
  }

  private static native boolean nativeShareData(int pid, String packageName);

  private static native int nativeStart(String name, String entry, String apk, int uid);

  private static native int nativeStop(int pid);

  /** Ends a child process at once (SIGKILL); false when there is none of that pid any more. */
  public static boolean kill(int pid) {
    return nativeKill(pid);
  }

  private static native boolean nativeKill(int pid);

  private static native String nativeNameOf(int pid);

  private static native boolean nativeEnabled();

  private static native boolean nativeSystemServer();
}
