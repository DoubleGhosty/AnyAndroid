package android.view;

import android.os.Binder;
import android.os.IBinder;

public interface IWindowSession {
  abstract class Stub extends Binder implements IWindowSession {
    public Stub() {}

    public static IWindowSession asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }
  }

  int addToDisplayAsUser(IWindow window, WindowManager.LayoutParams attrs, int viewVisibility, int displayId,
      int userId, int requestedVisibleTypes, InputChannel outInputChannel, WindowRelayoutResult outRelayoutResult);

  int relayout(IWindow window, WindowManager.LayoutParams attrs, int requestedWidth, int requestedHeight,
      int viewVisibility, int flags, int seq, int lastSyncSeqId, SurfaceControl outSurfaceControl,
      WindowRelayoutResult outRelayoutResult);

  void relayoutAsync(IWindow window, WindowManager.LayoutParams attrs, int requestedWidth, int requestedHeight,
      int viewVisibility, int flags, int seq, int lastSyncSeqId, SurfaceControl outSurfaceControl);

  void remove(IBinder clientToken);

  IBinder performDrag(IWindow window, int flags, SurfaceControl surface, int touchSource, int touchDeviceId,
      int touchPointerId, int metaState, float touchX, float touchY, float thumbCenterX, float thumbCenterY,
      android.content.ClipData data);

  void reportDropResult(IWindow window, boolean consumed);

  void cancelDragAndDrop(IBinder dragToken, boolean skipAnimation);

  void dragRecipientEntered(IWindow window);

  void dragRecipientExited(IWindow window);

  void updateRequestedVisibleTypes(IWindow window, int requestedVisibleTypes,
      android.view.inputmethod.ImeTracker.Token imeStatsToken);

  void updateAnimatingTypes(IWindow window, int animatingTypes, android.view.inputmethod.ImeTracker.Token statsToken);

  void onRectangleOnScreenRequested(IBinder token, android.graphics.Rect rectangle, int source);

  void reportSystemGestureExclusionChanged(IWindow window, java.util.List<android.graphics.Rect> exclusionRects);

  void reportDecorViewGestureInterceptionChanged(IWindow window, boolean intercepted);
}
