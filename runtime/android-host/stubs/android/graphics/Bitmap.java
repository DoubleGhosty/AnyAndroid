package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class Bitmap {
  public enum Config { ALPHA_8, RGB_565, ARGB_8888 }
  public enum CompressFormat { JPEG, PNG, WEBP, WEBP_LOSSY, WEBP_LOSSLESS }

  public static Bitmap createBitmap(int width, int height, Config config) {
    throw new RuntimeException("stub");
  }
  public static Bitmap createBitmap(int[] colors, int width, int height, Config config) {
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
  public final Config getConfig() {
    throw new RuntimeException("stub");
  }
  public final boolean hasAlpha() {
    throw new RuntimeException("stub");
  }
  public final boolean isMutable() {
    throw new RuntimeException("stub");
  }
  public final boolean isPremultiplied() {
    throw new RuntimeException("stub");
  }
  public int getDensity() {
    throw new RuntimeException("stub");
  }
  public void getPixels(int[] pixels, int offset, int stride, int x, int y, int width, int height) {
    throw new RuntimeException("stub");
  }
  public int getPixel(int x, int y) {
    throw new RuntimeException("stub");
  }
  public void eraseColor(int c) {
    throw new RuntimeException("stub");
  }
  public final int getAllocationByteCount() {
    throw new RuntimeException("stub");
  }
  public boolean sameAs(Bitmap other) {
    throw new RuntimeException("stub");
  }
  public boolean compress(CompressFormat format, int quality, java.io.OutputStream stream) {
    throw new RuntimeException("stub");
  }
}
