package aa.host.services;

/**
 * Where the PC is (runtime/framework-bridge/host_location.h): Windows' location service, or what AA_HOST_LOCATION says.
 * Read only while LocationService requests it; no position is ever written anywhere.
 */
public final class HostLocation {
  /** location::Access. */
  static final int UNAVAILABLE = 0, DENIED = 1, ALLOWED = 2;

  /** Told on this class's thread. */
  interface Listener {
    void onAccess(int access);

    /** Latitude, longitude, accuracy, altitude, its accuracy, bearing, speed (NaN: unknown), age in milliseconds. */
    void onFix(double[] fix);
  }

  private static final class Present {
    static final boolean YES = nativeAccess() != UNAVAILABLE;
  }

  private static final Object lock = new Object();
  private static Listener listener;
  private static Thread thread;
  private static boolean watching;
  private static long interval = -1;
  private static boolean accurate;

  private HostLocation() {}

  /** Whether the PC has a location service, allowed to this program or not; decided once, as a phone's hardware. */
  public static boolean exists() {
    return Present.YES;
  }

  static int access() {
    return nativeAccess();
  }

  static void listen(Listener l) {
    synchronized (lock) {
      listener = l;
    }
  }

  /** Replaces the last request: the changes of access while `watch`, a position every `intervalMs` (-1: none). */
  static void request(boolean watch, long intervalMs, boolean precise) {
    synchronized (lock) {
      if (watch == watching && intervalMs == interval && precise == accurate) return;
      watching = watch;
      interval = intervalMs;
      accurate = precise;
      nativeRequest(watch, intervalMs, precise);
      if (watch && thread == null) {
        thread = new Thread(HostLocation::take, "HostLocation");
        thread.setDaemon(true);
        thread.start();
      }
      lock.notifyAll();
    }
  }

  private static void take() {
    while (true) {
      Listener l;
      synchronized (lock) {
        while (!watching) {
          try {
            lock.wait();
          } catch (InterruptedException e) {
            thread = null;
            return;
          }
        }
        l = listener;
      }
      double[] news = nativeAwait();
      if (news == null || l == null) continue;
      try {
        if (news[0] >= 0) l.onAccess((int) news[0]);
        if (news.length > 1) l.onFix(java.util.Arrays.copyOfRange(news, 1, news.length));
      } catch (RuntimeException e) {
        // The class only: a message could hold what was read.
        System.err.println("E/LocationManagerService: [AnyAndroid] position non transmise : " + e.getClass().getName());
      }
    }
  }

  private static native int nativeAccess();

  private static native void nativeRequest(boolean watch, long intervalMs, boolean accurate);

  private static native double[] nativeAwait();
}
