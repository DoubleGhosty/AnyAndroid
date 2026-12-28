package android.view;

// Declaration of the framework class for javac only (see ../../../README.md).
public abstract class ViewGroup extends View {
  public ViewGroup(android.content.Context context) {
    super(context);
  }

  public void addView(View child, LayoutParams params) {
    throw new RuntimeException("stub");
  }

  public static class LayoutParams {
    public int width;
    public int height;
  }

  public static class MarginLayoutParams extends LayoutParams {
    public MarginLayoutParams(int width, int height) {
      throw new RuntimeException("stub");
    }
  }
}
