package android.hardware;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class Camera {
  public static class CameraInfo {
    public int facing;
    public int orientation;
    public boolean canDisableShutterSound;
  }
}
