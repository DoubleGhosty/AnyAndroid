package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class BitmapRegionDecoder {
  private BitmapRegionDecoder() {}

  public static BitmapRegionDecoder newInstance(byte[] data, int offset, int length)
      throws java.io.IOException {
    throw new RuntimeException("stub");
  }
  public static BitmapRegionDecoder newInstance(java.io.InputStream is) throws java.io.IOException {
    throw new RuntimeException("stub");
  }
  public static BitmapRegionDecoder newInstance(String pathName) throws java.io.IOException {
    throw new RuntimeException("stub");
  }
  public Bitmap decodeRegion(Rect rect, BitmapFactory.Options options) {
    throw new RuntimeException("stub");
  }
  public int getWidth() {
    throw new RuntimeException("stub");
  }
  public int getHeight() {
    throw new RuntimeException("stub");
  }
  public void recycle() {
    throw new RuntimeException("stub");
  }
}
