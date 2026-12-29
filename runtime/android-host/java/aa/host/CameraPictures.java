package aa.host;

import android.view.Surface;

/** The pictures of the camera and the surfaces they go to (runtime/framework-bridge/framework_camera.cpp). */
final class CameraPictures {
  /** camera::Status, negated in what nativeNext returns. */
  static final int ABSENT = 1, BUSY = 2, DENIED = 3, FAILED = 4, WAITING = 5;

  private CameraPictures() {}

  /** The camera opens on a thread of its own; its feed. */
  static native long nativeOpen();

  /** Any thread's: who waits in nativeNext comes back. */
  static native void nativeStop(long feed);

  /** Returns once the camera is closed. */
  static native void nativeClose(long feed);

  /**
   * The next picture after the one numbered `after`, `ms` at most: its number, or a status negated. `turn`: how many degrees
   * clockwise the sensor, of width x height, has the scene turned.
   */
  static native long nativeNext(long feed, long after, int ms, int turn, int width, int height);

  /** When the last one was taken (System.nanoTime). */
  static native long nativeTime(long feed);

  static native boolean nativeShow(long feed, long output, int[] crop, int width, int height, int transform, int turn,
      boolean mirror);

  /** how: {width, height, quality, orientation, width, height and quality of the thumbnail}. */
  static native byte[] nativeJpeg(long feed, int[] crop, int[] how, double[] place, long placeSeconds, String placeMethod,
      String date, int milliseconds, float focalLength, float aperture);

  /** The last picture as NV21, or YV12, in `into`, long enough; false when there is none. */
  static native boolean nativeFrame(long feed, int[] crop, int width, int height, boolean yv12, byte[] into);

  static native boolean nativeQueueJpeg(long output, byte[] jpeg, int width, int height, long timestamp);

  /** {format, width, height, 1 for a window, 1 for the input of an encoder}; null when the surface is gone. */
  static native int[] nativeDescribe(Surface surface);

  /** 0 when the surface is gone. */
  static native long nativeOutput(Surface surface);

  static native void nativeRelease(long output);

  static native boolean nativeRoom(long output, int ms);
}
