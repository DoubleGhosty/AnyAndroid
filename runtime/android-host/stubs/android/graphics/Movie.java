package android.graphics;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class Movie {
  private Movie() {}

  public static native Movie decodeByteArray(byte[] data, int offset, int length);
  public static Movie decodeStream(java.io.InputStream is) {
    throw new RuntimeException("stub");
  }
  public native int width();
  public native int height();
  public native boolean isOpaque();
  public native int duration();
  public native boolean setTime(int relativeMilliseconds);
  public void draw(Canvas canvas, float x, float y) {
    throw new RuntimeException("stub");
  }
}
