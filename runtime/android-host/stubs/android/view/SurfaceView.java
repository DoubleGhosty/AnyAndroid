package android.view;

import android.content.Context;

// Declaration of the framework class for javac only (see ../../../README.md).
public class SurfaceView extends View {
  public SurfaceView(Context context) {
    super(context);
  }

  public SurfaceControl getSurfaceControl() {
    throw new RuntimeException("stub");
  }

  public SurfaceHolder getHolder() {
    throw new RuntimeException("stub");
  }
}
