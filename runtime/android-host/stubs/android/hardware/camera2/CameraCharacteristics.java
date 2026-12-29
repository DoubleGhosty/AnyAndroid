package android.hardware.camera2;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class CameraCharacteristics extends CameraMetadata<CameraCharacteristics.Key<?>> {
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

  public java.util.List<CaptureRequest.Key<?>> getAvailableCaptureRequestKeys() {
    throw new RuntimeException("stub");
  }

  public java.util.List<CaptureResult.Key<?>> getAvailableCaptureResultKeys() {
    throw new RuntimeException("stub");
  }
}
