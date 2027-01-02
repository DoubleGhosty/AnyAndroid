package android.view;

// Declaration of the framework class for javac only (see ../../../README.md).
public class View {
  public interface OnAttachStateChangeListener {
    void onViewAttachedToWindow(View v);
  }

  // Package-private in the framework: for its own subclasses.
  View() {}

  public View(android.content.Context context) {
    throw new RuntimeException("stub");
  }

  public android.content.Context getContext() {
    throw new RuntimeException("stub");
  }
  public final int getWidth() {
    throw new RuntimeException("stub");
  }
  public final int getHeight() {
    throw new RuntimeException("stub");
  }
  public void setVisibility(int visibility) {
    throw new RuntimeException("stub");
  }
  public void setBackgroundColor(int color) {
    throw new RuntimeException("stub");
  }
  public void invalidateDrawable(android.graphics.drawable.Drawable drawable) {
    throw new RuntimeException("stub");
  }
  public void onFrameRateHint(android.graphics.drawable.Drawable who, float fps) {
    throw new RuntimeException("stub");
  }
  public void invalidate() {
    throw new RuntimeException("stub");
  }
  public void setWillNotDraw(boolean willNotDraw) {
    throw new RuntimeException("stub");
  }
  public void setFocusable(boolean focusable) {
    throw new RuntimeException("stub");
  }
  public void setFocusableInTouchMode(boolean focusableInTouchMode) {
    throw new RuntimeException("stub");
  }
  public boolean onCheckIsTextEditor() {
    throw new RuntimeException("stub");
  }
  public android.view.inputmethod.InputConnection onCreateInputConnection(
      android.view.inputmethod.EditorInfo outAttrs) {
    throw new RuntimeException("stub");
  }
  public final boolean requestFocus() {
    throw new RuntimeException("stub");
  }

  public static final int VISIBLE = integer();

  public static final int INVISIBLE = integer();

  public static final int GONE = integer();

  /** Not a constant javac could copy into the host code. */
  private static int integer() {
    throw new RuntimeException("stub");
  }

  public void setPadding(int left, int top, int right, int bottom) {
    throw new RuntimeException("stub");
  }

  public void setOnClickListener(OnClickListener l) {
    throw new RuntimeException("stub");
  }

  public interface OnClickListener {
    void onClick(View v);
  }
}
