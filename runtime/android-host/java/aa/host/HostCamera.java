package aa.host;

/**
 * The PC's camera (runtime/framework-bridge/host_camera.h): the webcam, or what AA_HOST_CAMERA says. What it is, without
 * opening it.
 */
public final class HostCamera {
  /** The degrees its pictures are turned clockwise to stand upright on the device as it is made: those of most phones. */
  private static final int BACK_ORIENTATION = 90, FRONT_ORIENTATION = 270;

  private HostCamera() {}

  /** The sensor: how many pixels, how many pictures a second. */
  public static final class Sensor {
    public final boolean front;
    public final int width, height, fps, orientation;

    Sensor(int[] info) {
      front = info[0] != 0;
      width = info[1];
      height = info[2];
      fps = info[3];
      orientation = front ? FRONT_ORIENTATION : BACK_ORIENTATION;
    }
  }

  private static final class Info {
    static final Sensor SENSOR = new Sensor(nativeInfo());
  }

  /** Whether there is one now: a webcam comes and goes. */
  public static boolean present() {
    return nativePresent();
  }

  public static Sensor sensor() {
    return Info.SENSOR;
  }

  /** What the process that had it open saw: it is asked for again. */
  public static void gone() {
    nativeGone();
  }

  private static native boolean nativePresent();

  private static native void nativeGone();

  /** {front, width, height, pictures a second}. */
  private static native int[] nativeInfo();
}
