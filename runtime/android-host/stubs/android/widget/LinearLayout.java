package android.widget;

import android.content.Context;
import android.view.ViewGroup;

// Declaration of the framework class for javac only (see ../../../README.md).
public class LinearLayout extends ViewGroup {
  public LinearLayout(Context context) {
    super(context);
  }

  public void setOrientation(int orientation) {
    throw new RuntimeException("stub");
  }

  public static class LayoutParams extends ViewGroup.MarginLayoutParams {
    public LayoutParams(int width, int height, float weight) {
      super(width, height);
    }
  }

  public static final int VERTICAL = integer();

  /** Not a constant javac could copy into the host code. */
  private static int integer() {
    throw new RuntimeException("stub");
  }
}
