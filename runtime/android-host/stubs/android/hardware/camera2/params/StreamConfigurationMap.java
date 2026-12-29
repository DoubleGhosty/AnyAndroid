package android.hardware.camera2.params;

import android.util.Size;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class StreamConfigurationMap {
  public int[] getOutputFormats() {
    throw new RuntimeException("stub");
  }

  public Size[] getOutputSizes(int format) {
    throw new RuntimeException("stub");
  }

  public <T> Size[] getOutputSizes(Class<T> klass) {
    throw new RuntimeException("stub");
  }

  public long getOutputMinFrameDuration(int format, Size size) {
    throw new RuntimeException("stub");
  }
}
