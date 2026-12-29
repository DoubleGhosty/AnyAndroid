package android.hardware.camera2;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class CaptureResult extends CameraMetadata<CaptureResult.Key<?>> {
  public static final class Key<T> {
    public Key(String name, Class<T> type) {
      throw new RuntimeException("stub");
    }

    public String getName() {
      throw new RuntimeException("stub");
    }
  }

  public <T> T get(Key<T> key) {
    throw new RuntimeException("stub");
  }

  public long getFrameNumber() {
    throw new RuntimeException("stub");
  }

  public int getSequenceId() {
    throw new RuntimeException("stub");
  }
}
