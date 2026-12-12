package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class Bitmap {
  public enum Config { ARGB_8888 }

  public static Bitmap createBitmap(int width, int height, Config config) {
    throw new RuntimeException("stub");
  }
  public void setPixels(int[] pixels, int offset, int stride, int x, int y, int width, int height) {
    throw new RuntimeException("stub");
  }
  public int getWidth() {
    throw new RuntimeException("stub");
  }
  public int getHeight() {
    throw new RuntimeException("stub");
  }
}
