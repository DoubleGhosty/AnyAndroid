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
    BinderPool.start();
    return nativeStart(name, entry);
  }

  /** Asks the process to end and waits for it; its exit code. */
  public static int stop(int pid) {
    return nativeStop(pid);
  }

  private static native int nativeStart(String name, String entry);

  private static native int nativeStop(int pid);
}
