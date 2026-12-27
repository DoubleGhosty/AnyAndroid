package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public class Region {
  public Region() {}

  public Region(int left, int top, int right, int bottom) {}

  public boolean setPath(Path path, Region clip) {
    throw new RuntimeException("stub");
  }

  public boolean getBoundaryPath(Path path) {
    throw new RuntimeException("stub");
  }

  public Rect getBounds() {
    throw new RuntimeException("stub");
  }

  public boolean contains(int x, int y) {
    throw new RuntimeException("stub");
  }
}
