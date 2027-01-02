package android.view;

import android.content.ClipData;
import android.content.ClipDescription;
import com.android.internal.view.IDragAndDropPermissions;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class DragEvent {
  public static DragEvent obtain(int action, float x, float y, float offsetX, float offsetY, int displayId, int flags,
      int inputSource, int metaState, Object localState, ClipDescription description, ClipData data,
      SurfaceControl dragSurface, IDragAndDropPermissions dragAndDropPermissions, boolean result) {
    throw new RuntimeException("stub");
  }

  public final void recycle() {
    throw new RuntimeException("stub");
  }
}
