package android.webkit;

import android.graphics.Rect;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;
import android.view.WindowInsets;

// Declaration of the framework class for javac only (see ../../../README.md).
public class WebView extends ViewGroup {
  public WebView(android.content.Context context) {
    super(context);
  }
  public abstract static class VisualStateCallback {
    public VisualStateCallback() {}
    public abstract void onComplete(long requestId);
  }
  public void setWebViewClient(WebViewClient client) {
    throw new RuntimeException("stub");
  }
  public WebViewProvider getWebViewProvider() {
    throw new RuntimeException("stub");
  }
  public class PrivateAccess {
    public void setMeasuredDimension(int measuredWidth, int measuredHeight) {
      throw new RuntimeException("stub");
    }
    public boolean super_dispatchKeyEvent(KeyEvent event) {
      throw new RuntimeException("stub");
    }
    public boolean super_requestFocus(int direction, Rect previouslyFocusedRect) {
      throw new RuntimeException("stub");
    }
    public void super_setLayoutParams(ViewGroup.LayoutParams params) {
      throw new RuntimeException("stub");
    }
    public boolean super_setFrame(int left, int top, int right, int bottom) {
      throw new RuntimeException("stub");
    }
    public boolean super_onGenericMotionEvent(MotionEvent event) {
      throw new RuntimeException("stub");
    }
    public boolean super_onHoverEvent(MotionEvent event) {
      throw new RuntimeException("stub");
    }
    public boolean super_performLongClick() {
      throw new RuntimeException("stub");
    }
    public WindowInsets super_onApplyWindowInsets(WindowInsets insets) {
      throw new RuntimeException("stub");
    }
    public void super_scrollTo(int scrollX, int scrollY) {
      throw new RuntimeException("stub");
    }
    public int super_getScrollBarStyle() {
      throw new RuntimeException("stub");
    }
  }
}
