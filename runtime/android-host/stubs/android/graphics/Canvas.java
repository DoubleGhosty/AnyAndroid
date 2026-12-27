package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public class Canvas {
  public Canvas(Bitmap bitmap) {}

  public int getWidth() {
    throw new RuntimeException("stub");
  }

  public int getHeight() {
    throw new RuntimeException("stub");
  }

  public boolean isHardwareAccelerated() {
    throw new RuntimeException("stub");
  }

  public void translate(float dx, float dy) {}

  public void drawPicture(Picture picture) {}

  public void drawPicture(Picture picture, Rect dst) {}

  public void drawBitmap(Bitmap bitmap, Rect src, Rect dst, Paint paint) {
    throw new RuntimeException("stub");
  }
  public void drawColor(int color) {
    throw new RuntimeException("stub");
  }

  public void drawRect(float left, float top, float right, float bottom, Paint paint) {
    throw new RuntimeException("stub");
  }
}
