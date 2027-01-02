package aa.host.services;

import aa.host.services.WindowService.WindowRecord;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.Intent;
import android.net.Uri;
import android.os.Binder;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.RemoteException;
import android.view.DragEvent;
import android.view.IWindow;
import android.view.SurfaceControl;
import com.android.internal.view.IDragAndDropPermissions;
import java.util.ArrayList;
import java.util.List;

/**
 * Drag and drop (DragDropController, DragState and DragAndDropPermissionsHandler of android-17.0.0_r1): the gesture of
 * the window that starts a drag goes here (InputWindows.startDrag); the windows that may take what is dragged hear of it
 * (ACTION_DRAG_STARTED), then the one under the finger of where it is, and of the drop; its shadow follows the finger,
 * above all windows, and goes back where it came from when nobody takes it.
 *
 * <p>Where the finger is reaches the windows by IWindow.dispatchDragEvent, as the drop does, not by their input channel
 * (InputDispatcher::enqueueDragEventLocked): ViewRootImpl makes the same event of both. Not done: accessibility drags,
 * the listener of a launcher (drops that nobody takes, windows that take every drag), a second display, and the pause of
 * the rotation meanwhile.
 */
final class DragDrop {
  // View.DRAG_FLAG_*
  private static final int DRAG_FLAG_GLOBAL = 1 << 8, DRAG_FLAG_GLOBAL_URI_READ = 1, DRAG_FLAG_GLOBAL_URI_WRITE = 1 << 1,
      DRAG_FLAG_GLOBAL_PERSISTABLE_URI_PERMISSION = 1 << 6, DRAG_FLAG_GLOBAL_PREFIX_URI_PERMISSION = 1 << 7,
      DRAG_FLAG_OPAQUE = 1 << 9, DRAG_FLAG_ACCESSIBILITY_ACTION = 1 << 10,
      DRAG_FLAG_REQUEST_SURFACE_FOR_RETURN_ANIMATION = 1 << 11, DRAG_FLAG_GLOBAL_SAME_APPLICATION = 1 << 12;
  private static final int DRAG_FLAGS_URI_ACCESS = DRAG_FLAG_GLOBAL_URI_READ | DRAG_FLAG_GLOBAL_URI_WRITE;
  private static final int DRAG_FLAGS_URI_PERMISSIONS = DRAG_FLAGS_URI_ACCESS
      | DRAG_FLAG_GLOBAL_PERSISTABLE_URI_PERMISSION | DRAG_FLAG_GLOBAL_PREFIX_URI_PERMISSION;
  // DragEvent.ACTION_*
  private static final int ACTION_DRAG_STARTED = 1, ACTION_DRAG_LOCATION = 2, ACTION_DROP = 3, ACTION_DRAG_ENDED = 4,
      ACTION_DRAG_EXITED = 6;
  private static final int MOTION_UP = 1, MOTION_MOVE = 2, MOTION_CANCEL = 3;  // MotionEvent.ACTION_*
  private static final int SOURCE_MOUSE = 0x2002;  // InputDevice
  private static final float DRAG_SHADOW_ALPHA_TRANSPARENT = .7071f;
  private static final long DRAG_TIMEOUT_MS = 5000;
  private static final long MIN_ANIMATION_DURATION_MS = 195, MAX_ANIMATION_DURATION_MS = 375;
  private static final int ABOVE_ALL_WINDOWS = 1 << 30;
  private static final int N = 24;  // Build.VERSION_CODES

  private static final Object lock = new Object();
  private static Drag drag;
  private static Handler handler;
  /** DisplayContent's overlay layer. */
  private static SurfaceControl overlay;

  private DragDrop() {}

  /** DragState. */
  private static final class Drag {
    IBinder token = new Binder();  // the client's once the drop is its own
    final WindowRecord source;  // null: another program of the PC
    final int flags, uid, inputSource;
    int metaState;
    final ClipData data;
    final ClipDescription description;
    SurfaceControl surface;
    final float thumbX, thumbY, startX, startY, startAlpha;
    float x, y;
    final List<WindowRecord> notified = new ArrayList<>();
    WindowRecord hovered;
    boolean dropped, returning;
    Runnable timeout;

    Drag(WindowRecord source, int uid, int flags, int inputSource, int metaState, SurfaceControl surface, float x, float y,
        float thumbX, float thumbY, ClipData data) {
      this.source = source;
      this.uid = uid;
      this.flags = flags;
      this.inputSource = inputSource;
      this.metaState = metaState;
      this.surface = surface;
      this.startX = this.x = x;
      this.startY = this.y = y;
      this.thumbX = thumbX;
      this.thumbY = thumbY;
      this.data = data;
      this.description = data == null ? null : data.getDescription();
      this.startAlpha = (flags & DRAG_FLAG_OPAQUE) == 0 ? DRAG_SHADOW_ALPHA_TRANSPARENT : 1;
    }

    DragEvent event(int action, float x, float y, ClipDescription description, ClipData data, SurfaceControl surface,
        IDragAndDropPermissions permissions, boolean result) {
      return DragEvent.obtain(action, x, y, thumbX, thumbY, 0, flags, inputSource, metaState, null, description, data,
          surface, permissions, result);
    }
  }

  private static synchronized Handler handler() {
    if (handler == null) {
      HandlerThread thread = new HandlerThread("android.drag");
      thread.start();
      handler = new Handler(thread.getLooper());
    }
    return handler;
  }

  /** performDrag: the token of the drag, null when it cannot start; the surface is its shadow. */
  static IBinder start(WindowRecord source, int uid, int flags, SurfaceControl surface, int inputSource, int metaState,
      float x, float y, float thumbX, float thumbY, ClipData data) {
    synchronized (lock) {
      if (drag != null || (flags & DRAG_FLAG_ACCESSIBILITY_ACTION) != 0 || source == null
          || !InputWindows.startDrag(source.window.asBinder())) {
        System.err.println("W/WindowManager: " + (drag != null ? "Drag already in progress" : "Unable to transfer touch focus"));
        remove(surface);
        return null;
      }
      drag = new Drag(source, uid, flags, inputSource, metaState, surface, x, y, thumbX, thumbY, data);
      for (WindowRecord w : WindowService.allWindows()) sendStarted(w);
      if (surface != null) {
        if (overlay == null) {
          overlay = new SurfaceControl.Builder().setContainerLayer().setName("Display Overlays")
              .setCallsite("DragDrop").build();
          new SurfaceControl.Transaction().setLayer(overlay, ABOVE_ALL_WINDOWS).show(overlay).apply();
        }
        new SurfaceControl.Transaction().setAlpha(surface, drag.startAlpha).show(surface).reparent(surface, overlay)
            .setPosition(surface, x - thumbX, y - thumbY).apply();
      }
      return drag.token;
    }
  }

  /**
   * From the host (host_drag): what the user drags from another program of the PC, which draws it; the shell drags it, to
   * every window, with the permission to read its files (HostFiles). Steps: enters, moves, is dropped, leaves.
   */
  private static void onHostDrag(int step, float x, float y, String[] clip) {
    synchronized (lock) {
      if (step == 0) {
        ClipData data = drag == null ? HostFiles.clip("host drag", clip, true) : null;
        if (data == null) return;
        drag = new Drag(null, HostFiles.UID, DRAG_FLAG_GLOBAL | DRAG_FLAG_GLOBAL_URI_READ, SOURCE_MOUSE, 0, null, x, y, 0, 0, data);
        for (WindowRecord w : WindowService.allWindows()) sendStarted(w);
      }
      if (drag == null || drag.source != null) return;
      onMotion(step == 2 ? MOTION_UP : step == 3 ? MOTION_CANCEL : MOTION_MOVE, x, y, 0);
    }
  }

  /** sendDragStartedIfNeededLocked: a window that appears during the drag. */
  static void windowShown(WindowRecord w) {
    synchronized (lock) {
      if (drag != null && !drag.dropped && !drag.returning && !drag.notified.contains(w)) sendStarted(w);
    }
  }

  private static void sendStarted(WindowRecord w) {
    if (!isValidDropTarget(w)) return;
    if (send(w, drag.event(ACTION_DRAG_STARTED, drag.x - w.frame.left, drag.y - w.frame.top, drag.description, null, null,
        null, false))) {
      drag.notified.add(w);
    }
  }

  private static boolean isValidDropTarget(WindowRecord w) {
    boolean local = w == drag.source;
    if (!local && drag.description != null && (drag.description.hasMimeType("application/vnd.android.activity")
        || drag.description.hasMimeType("application/vnd.android.shortcut")
        || drag.description.hasMimeType("application/vnd.android.task"))) {
      return false;
    }
    if (!w.visible) return false;
    if (!local && ((drag.flags & (DRAG_FLAG_GLOBAL | DRAG_FLAG_GLOBAL_SAME_APPLICATION)) == 0 || !w.supportsGlobalDrag(N))) {
      return false;
    }
    return (drag.flags & DRAG_FLAG_GLOBAL_SAME_APPLICATION) == 0 || drag.uid == w.uid;
  }

  /** Its process makes a copy of it, unless it is this one. */
  private static boolean send(WindowRecord w, DragEvent event) {
    try {
      w.window.dispatchDragEvent(event);
      return true;
    } catch (RemoteException e) {
      System.err.println("W/WindowManager: Unable to send a drag event to window " + w);
      return false;
    } finally {
      if (!(w.window instanceof IWindow.Stub)) event.recycle();
    }
  }

  private static WindowRecord notifiedAt(float x, float y) {
    IBinder client = InputWindows.touchedAt(x, y);
    for (WindowRecord w : drag.notified) {
      if (w.window.asBinder() == client) return w;
    }
    return null;
  }

  /** From the input dispatcher (drag_locked): the finger, or the mouse, that drags. */
  private static void onMotion(int action, float x, float y, int metaState) {
    synchronized (lock) {
      if (drag == null || drag.dropped || drag.returning) return;
      drag.x = x;
      drag.y = y;
      drag.metaState = metaState;
      x = (int) x;
      y = (int) y;
      if (action == MOTION_MOVE) {
        if (drag.surface != null) {
          new SurfaceControl.Transaction().setPosition(drag.surface, drag.x - drag.thumbX, drag.y - drag.thumbY).apply();
        }
        WindowRecord under = notifiedAt(x, y);
        if (drag.hovered != null && drag.hovered != under) sendLocation(drag.hovered, ACTION_DRAG_EXITED, x, y);
        drag.hovered = under;
        if (under != null) sendLocation(under, ACTION_DRAG_LOCATION, x, y);
      } else if (action == MOTION_UP) {
        drop(x, y);
      } else {
        end(false);
      }
    }
  }

  private static void sendLocation(WindowRecord w, int action, float x, float y) {
    send(w, DragEvent.obtain(action, x - w.frame.left, y - w.frame.top, 0, 0, 0, 0, drag.inputSource, drag.metaState, null,
        null, null, null, null, false));
  }

  /** reportDropWindowLock: the window under the finger has DRAG_TIMEOUT_MS to say whether it takes it. */
  private static void drop(float x, float y) {
    WindowRecord w = notifiedAt(x, y);
    if (w == null) {
      end(false);
      return;
    }
    Permissions permissions = null;
    if ((drag.flags & DRAG_FLAG_GLOBAL) != 0 && (drag.flags & DRAG_FLAGS_URI_ACCESS) != 0 && drag.data != null) {
      permissions = new Permissions(drag.data, drag.uid, w.packageName(), drag.flags & DRAG_FLAGS_URI_PERMISSIONS);
    }
    if (!send(w, drag.event(ACTION_DROP, x - w.frame.left, y - w.frame.top, drag.description, drag.data, null, permissions,
        false))) {
      end(false);
      return;
    }
    Drag dropped = drag;
    drag.dropped = true;
    drag.token = w.window.asBinder();
    drag.timeout = () -> {
      synchronized (lock) {
        if (drag == dropped && !drag.returning) end(false);
      }
    };
    handler().postDelayed(drag.timeout, DRAG_TIMEOUT_MS);
  }

  /** reportDropResult. */
  static void dropResult(IWindow window, boolean consumed) {
    synchronized (lock) {
      if (drag == null) {
        System.err.println("W/WindowManager: Drop result given but no drag in progress");
        return;
      }
      if (drag.token != window.asBinder()) throw new IllegalStateException("reportDropResult() by non-recipient");
      if (drag.timeout != null) handler().removeCallbacks(drag.timeout);
      if (!drag.returning) end(consumed);
    }
  }

  /** cancelDragAndDrop: its shadow shrinks away. */
  static void cancel(IBinder token, boolean skipAnimation) {
    synchronized (lock) {
      if (drag == null) throw new IllegalStateException("cancelDragAndDrop() without prepareDrag()");
      if (drag.token != token) throw new IllegalStateException("cancelDragAndDrop() does not match prepareDrag()");
      if (drag.returning) return;
      InputWindows.stopDrag();
      if (skipAnimation || drag.surface == null) {
        close(false);
      } else {
        animate(MIN_ANIMATION_DURATION_MS, drag.x, drag.y, 0, 0);
      }
    }
  }

  /** endDragLocked: what nobody took goes back to where it was. */
  private static void end(boolean consumed) {
    if (consumed || drag.surface == null || (drag.flags & DRAG_FLAG_REQUEST_SURFACE_FOR_RETURN_ANIMATION) != 0) {
      close(consumed);
      return;
    }
    double width = DisplayService.width(), height = DisplayService.height();
    double distance = Math.hypot(drag.startX - drag.x, drag.startY - drag.y) / Math.hypot(width, height);
    animate(MIN_ANIMATION_DURATION_MS + (long) (distance * (MAX_ANIMATION_DURATION_MS - MIN_ANIMATION_DURATION_MS)),
        drag.startX - drag.thumbX, drag.startY - drag.thumbY, drag.startAlpha / 2, 1);
  }

  /** createReturnAnimationLocked, createCancelAnimationLocked: the shadow goes there, then the drag is over. */
  private static void animate(long duration, float toX, float toY, float toAlpha, float toScale) {
    Drag ending = drag;
    ending.returning = true;
    float fromX = drag.x - drag.thumbX, fromY = drag.y - drag.thumbY;
    long start = android.os.SystemClock.uptimeMillis();
    handler().post(new Runnable() {
      @Override
      public void run() {
        float t = Math.min(1f, (android.os.SystemClock.uptimeMillis() - start) / (float) duration);
        float f = (float) (1 - Math.pow(1 - t, 3));  // DecelerateInterpolator(1.5)
        float scale = 1 + (toScale - 1) * f;
        synchronized (lock) {
          new SurfaceControl.Transaction().setPosition(ending.surface, fromX + (toX - fromX) * f, fromY + (toY - fromY) * f)
              .setAlpha(ending.surface, ending.startAlpha + (toAlpha - ending.startAlpha) * f)
              .setMatrix(ending.surface, scale, 0, 0, scale).apply();
          if (t >= 1) close(false);
        }
        if (t < 1) handler().postDelayed(this, 16);
      }
    });
  }

  /** closeLocked: every window that heard of the drag hears of its end, its source where it ended if nobody took it. */
  private static void close(boolean result) {
    Drag over = drag;
    drag = null;
    boolean keepsSurface = !result && (over.flags & DRAG_FLAG_REQUEST_SURFACE_FOR_RETURN_ANIMATION) != 0;
    for (WindowRecord w : over.notified) {
      boolean owner = !result && over.source != null && w.pid == over.source.pid;
      send(w, over.event(ACTION_DRAG_ENDED, owner ? over.x - w.frame.left : 0, owner ? over.y - w.frame.top : 0, null, null,
          owner && keepsSurface ? over.surface : null, null, result));
    }
    if (keepsSurface) {
      handler().postDelayed(() -> remove(over.surface), DRAG_TIMEOUT_MS);
    } else {
      remove(over.surface);
    }
  }

  private static void remove(SurfaceControl surface) {
    if (surface == null) return;
    new SurfaceControl.Transaction().remove(surface).apply();
  }

  /** DragAndDropPermissionsHandler: the window that got the drop asks for what its URIs give (requestDragAndDropPermissions). */
  private static final class Permissions extends IDragAndDropPermissions.Stub {
    private final List<Uri> uris = new ArrayList<>();
    private final int sourceUid, mode;
    private final String targetPackage;
    private UriGrants.Owner owner;  // of an activity, or of the drop itself
    private boolean taken;

    Permissions(ClipData data, int sourceUid, String targetPackage, int mode) {
      this.sourceUid = sourceUid;
      this.targetPackage = targetPackage;
      this.mode = mode;
      for (int i = 0; i < data.getItemCount(); i++) {  // ClipData.collectUris
        ClipData.Item item = data.getItemAt(i);
        if (item.getUri() != null) uris.add(item.getUri());
        Intent intent = item.getIntent();
        if (intent == null) continue;
        if (intent.getData() != null) uris.add(intent.getData());
        if (intent.getClipData() != null) uris.addAll(new Permissions(intent.getClipData(), 0, null, 0).uris);
      }
    }

    @Override
    public synchronized void take(IBinder activityToken) {
      if (taken) return;
      take(ActivityTaskService.uriPermissionOwner(activityToken));
    }

    @Override
    public synchronized void takeTransient() {
      if (taken) return;
      take(ActivityTaskService.sActivityService.uriGrants().newOwner());
    }

    private void take(UriGrants.Owner owner) {
      if (owner == null) return;
      this.taken = true;
      this.owner = owner;
      for (Uri uri : uris) {
        if (!"content".equals(uri.getScheme())) continue;
        ActivityTaskService.sActivityService.uriGrants().grantFromOwner(owner, sourceUid, targetPackage, uri, mode);
      }
    }

    @Override
    public synchronized void release() {
      if (!taken) return;
      taken = false;
      for (Uri uri : uris) owner.removeUriPermission(uri, mode);
      owner = null;
    }
  }
}
