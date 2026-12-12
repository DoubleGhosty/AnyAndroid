package android.view;

// Declaration of the framework class for javac only (see ../../../README.md).
public class View {
  public interface OnAttachStateChangeListener {
    void onViewAttachedToWindow(View v);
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
  public final boolean requestFocus() {
    throw new RuntimeException("stub");
  }
}
