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
    public static final int MATCH_PARENT = integer();
    public static final int WRAP_CONTENT = integer();

    /** Not a constant javac could copy into the host code. */
    private static int integer() {
      throw new RuntimeException("stub");
    }

    public int width;
    public int height;
  }

  public static class MarginLayoutParams extends LayoutParams {
    public MarginLayoutParams(int width, int height) {
      throw new RuntimeException("stub");
    }
  }
}
