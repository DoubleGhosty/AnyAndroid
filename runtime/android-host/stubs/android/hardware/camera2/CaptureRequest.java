package android.hardware.camera2;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class CaptureRequest extends CameraMetadata<CaptureRequest.Key<?>> {
  public static final class Key<T> {
    public Key(String name, Class<T> type) {
      throw new RuntimeException("stub");
    }

    public String getName() {
      throw new RuntimeException("stub");
    }
  }

  public static final class Builder {
    public void addTarget(android.view.Surface outputTarget) {
      throw new RuntimeException("stub");
    }

    public <T> void set(Key<T> key, T value) {
      throw new RuntimeException("stub");
    }

    public <T> T get(Key<T> key) {
      throw new RuntimeException("stub");
    }

    public CaptureRequest build() {
      throw new RuntimeException("stub");
    }
  }

  public android.hardware.camera2.impl.CameraMetadataNative getNativeCopy() {
    throw new RuntimeException("stub");
  }

  public int[] getStreamIds() {
    throw new RuntimeException("stub");
  }

  public int[] getSurfaceIds() {
    throw new RuntimeException("stub");
  }

  public boolean isReprocess() {
    throw new RuntimeException("stub");
  }

  public java.util.Collection<android.view.Surface> getTargets() {
    throw new RuntimeException("stub");
  }
}
