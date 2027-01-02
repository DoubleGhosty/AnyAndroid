package aa.host;

/**
 * Windows Hello (runtime/framework-bridge/host_hello.h): whether the PC's owner is there. Windows takes a face, a finger or the
 * PIN and does not tell which: for the device it is its screen lock credential.
 */
public final class HostHello {
  /** What {@link Request#await} answers. Only VERIFIED is a success. */
  public static final int FAILED = 0, VERIFIED = 1, CANCELED = 2, RETRIES_EXHAUSTED = 3, NOT_CONFIGURED = 4, BUSY = 5;

  public static final class Request {
    private final int number;

    Request(int number) {
      this.number = number;
    }

    /** Called once; as long as the person takes. */
    public int await() {
      return nativeWait(number);
    }

    /** From any thread: {@link #await} ends, and not with VERIFIED. */
    public void cancel() {
      nativeCancel(number);
    }
  }

  private HostHello() {}

  /** Whether this device may ever ask; does not change. */
  public static boolean exists() {
    return nativeExists();
  }

  /** Whether the person has set up Windows Hello; may change. */
  public static boolean configured() {
    return nativeConfigured();
  }

  /** Null when nothing could be asked. */
  public static Request start(String message) {
    int number = nativeStart(message);
    return number > 0 ? new Request(number) : null;
  }

  private static native boolean nativeExists();

  private static native boolean nativeConfigured();

  private static native int nativeStart(String message);

  private static native int nativeWait(int number);

  private static native void nativeCancel(int number);
}
