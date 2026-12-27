package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public class Path {
  public enum Direction { CW, CCW }

  public Path() {}

  public void addPath(Path src, Matrix matrix) {}

  public void addRect(float left, float top, float right, float bottom, Direction dir) {}

  public void moveTo(float x, float y) {}

  public void lineTo(float x, float y) {}

  public void quadTo(float x1, float y1, float x2, float y2) {}

  public void close() {}

  public boolean isEmpty() {
    throw new RuntimeException("stub");
  }

  public void computeBounds(RectF bounds, boolean exact) {}

  public PathIterator getPathIterator() {
    throw new RuntimeException("stub");
  }
}
