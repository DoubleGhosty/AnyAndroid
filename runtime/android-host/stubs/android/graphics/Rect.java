package android.graphics;

public class Rect {
  public int left;
  public int top;
  public int right;
  public int bottom;

  public Rect() {}

  public Rect(int left, int top, int right, int bottom) {
    this.left = left;
    this.top = top;
    this.right = right;
    this.bottom = bottom;
  }

  public Rect(Rect r) {
    throw new RuntimeException("stub");
  }

  public void set(Rect src) {}

  public native boolean contains(int x, int y);
}
