package android.view;

public final class Choreographer {
  public static Choreographer getInstance() {
    throw new RuntimeException("stub");
  }

  public void postFrameCallback(FrameCallback callback) {}

  public interface FrameCallback {
    void doFrame(long frameTimeNanos);
  }
}
