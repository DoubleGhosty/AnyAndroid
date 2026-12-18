package aa.host;

/**
 * The binder threads of this process (ADR-011, libbinder's thread pool): each one runs the
 * transactions other processes send, one at a time. One thread at first; another is started
 * whenever none is left waiting, up to 15.
 */
final class BinderPool {
  private static boolean started;
  private static int count;

  private BinderPool() {}

  static synchronized void start() {
    if (started) return;
    started = true;
    spawn();
  }

  /** Called by the native pool when its last idle thread takes work. */
  static synchronized void spawn() {
    Thread t = new Thread(BinderPool::loop, "binder:" + android.os.Process.myPid() + "_" + (++count));
    t.setDaemon(true);
    t.start();
  }

  private static void loop() {
    while (true) {
      try {
        nativeRunOne();
      } catch (RuntimeException e) {
        System.err.println("W/Binder: [AnyAndroid] transaction : " + e);
      }
    }
  }

  private static native void nativeRunOne();
}
