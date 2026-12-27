package aa.host.services;

import aa.host.Reflect;
import android.graphics.Point;
import android.graphics.Rect;
import android.os.IBinder;
import android.view.Display;
import android.view.IWindow;
import android.view.IWindowManager;
import android.view.IWindowSession;
import android.view.IWindowSessionCallback;
import android.view.InputChannel;
import android.view.SurfaceControl;
import android.view.WindowLayout;
import android.view.WindowManager;
import android.view.WindowRelayoutResult;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The "window" service (ADR-006 J4, J9): what the application side asks the window manager about
 * the display (the one of {@link DisplayService}, without system bars) and its window session:
 * windows, their frames by the framework's WindowLayout, their layers in the compositor's tree, and
 * their input channels.
 */
public final class WindowService extends IWindowManager.Stub {
  public WindowService() {
    super(LocalPermissionEnforcer.INSTANCE);
  }

  @Override
  public boolean hasNavigationBar(int displayId) {
    return false;
  }

  /**
   * getPossibleDisplayInfo (WindowManagerService, PossibleDisplayInfoMapper): the display in each
   * state the device can take; one fixed screen here, so its current information alone.
   */
  public java.util.List<android.view.DisplayInfo> getPossibleDisplayInfo(int displayId) {
    java.util.List<android.view.DisplayInfo> out = new java.util.ArrayList<>();
    Object display = android.os.ServiceManager.getService("display");
    Object info = display == null ? null : Reflect.call(display, "getDisplayInfo", displayId);
    if (info != null) out.add((android.view.DisplayInfo) info);
    return out;
  }

  /** isKeyguardLocked (WindowManagerService, PhoneWindowManager): there is no lock screen. */
  public boolean isKeyguardLocked() {
    return false;
  }

  /** isKeyguardSecure: no lock screen credential (as the "trust" and lock settings services say). */
  public boolean isKeyguardSecure(int userId) {
    return false;
  }

  /**
   * setInTouchMode (WindowManagerService): the mode ViewRootImpl reports for the display. Its one
   * window keeps the mode itself (View.isInTouchMode), so nothing else reads it here.
   */
  public void setInTouchMode(boolean inTouch, int displayId) {}

  @Override
  public IWindowSession openSession(IWindowSessionCallback callback) {
    WindowSession session = new WindowSession();
    synchronized (SESSIONS) {
      SESSIONS.add(session);
    }
    return session;
  }

  private static final List<WindowSession> SESSIONS = new ArrayList<>();

  /** WindowState.mWindowId. */
  private static final class WindowId extends android.view.IWindowId.Stub {
    private final IBinder window;
    private final List<android.view.IWindowFocusObserver> observers = new ArrayList<>();

    WindowId(IBinder window) {
      this.window = window;
    }

    @Override
    public boolean isFocused() {
      return InputWindows.isFocused(window);
    }

    @Override
    public synchronized void registerFocusObserver(android.view.IWindowFocusObserver observer) {
      observers.add(observer);
    }

    @Override
    public synchronized void unregisterFocusObserver(android.view.IWindowFocusObserver observer) {
      observers.remove(observer);
    }
  }

  /**
   * WindowState.reportResized after the display turned (DisplayContent.sendNewConfiguration):
   * the visible windows, those of the top activity and their sub-windows, get their new frames
   * and configuration (IWindow.resized, WindowStateResizeItem's call); their client lays them
   * out again (relayout), which places their layers and input frames. Hidden windows get theirs
   * from their relayout when they show again; a relaunched activity's are removed by its client.
   */
  static void reportResized(IBinder activity) {
    List<WindowRecord> records = new ArrayList<>();
    synchronized (SESSIONS) {
      for (WindowSession s : SESSIONS) {
        synchronized (s.windows) {
          records.addAll(s.windows.values());
        }
      }
    }
    for (WindowRecord rec : records) {
      WindowRecord root = rec;
      while (root.parent != null) root = root.parent;
      if (root.attrs.token != activity) continue;
      WindowRelayoutResult result = (WindowRelayoutResult) Reflect.newInstance(
          Reflect.type("android.view.WindowRelayoutResult"));
      layoutWindow(rec, result);
      Reflect.call(rec.window, "resized", result, true, true, Display.DEFAULT_DISPLAY, false, false);
    }
  }

  @Override
  public void getInitialDisplaySize(int displayId, Point size) {
    if (displayId == Display.DEFAULT_DISPLAY) size.set(DisplayService.WIDTH, DisplayService.HEIGHT);
  }

  @Override
  public void getBaseDisplaySize(int displayId, Point size) {
    getInitialDisplaySize(displayId, size);
  }

  @Override
  public int getInitialDisplayDensity(int displayId) {
    return displayId == Display.DEFAULT_DISPLAY ? DisplayService.DENSITY_DPI : -1;
  }

  @Override
  public int getBaseDisplayDensity(int displayId) {
    return getInitialDisplayDensity(displayId);
  }

  /**
   * The application's window session (ADR-006 J5, J9): its windows as WindowManagerService keeps
   * them (WindowState), their frames, their layers and their input channels, real pairs whose
   * window manager's end goes to {@link InputWindows} (J8).
   */
  private static final class WindowSession extends IWindowSession.Stub {
    private final Map<IBinder, WindowRecord> windows = new HashMap<>();

    @Override
    public int addToDisplayAsUser(IWindow window, WindowManager.LayoutParams attrs, int viewVisibility, int displayId,
        int userId, int requestedVisibleTypes, InputChannel outInputChannel, WindowRelayoutResult outResult) {
      if (displayId != Display.DEFAULT_DISPLAY) return ADD_INVALID_DISPLAY;
      WindowRecord rec;
      synchronized (windows) {
        WindowRecord parent = null;
        if (WindowPolicy.isSubWindow(attrs.type)) {
          parent = attrs.token != null ? windows.get(attrs.token) : null;
          if (parent == null) return ADD_BAD_SUBWINDOW_TOKEN;
        }
        rec = new WindowRecord(window, attrs, parent, requestedVisibleTypes);
        windows.put(window.asBinder(), rec);
      }
      layoutWindow(rec, outResult);
      rec.placeSurface(null, viewVisibility == VISIBLE);
      if (outInputChannel != null) {
        InputChannel[] pair = InputChannel.openInputChannelPair(String.valueOf(window));
        // Input (J8): the window joins the dispatcher's list with the server end.
        InputWindows.add(window, attrs, viewVisibility, pair[0], rec.frame);
        pair[1].copyTo(outInputChannel);
      }
      return ADD_FLAG_IN_TOUCH_MODE | ADD_FLAG_APP_VISIBLE;  // ADD_OKAY (0) with these flags
    }

    /**
     * WindowManagerService.relayoutWindow: new attributes and requested size, the frames of a
     * new layout, the client's surface put under the window's layer (WindowState.setClientSurface).
     */
    @Override
    public int relayout(IWindow window, WindowManager.LayoutParams attrs, int requestedWidth, int requestedHeight,
        int viewVisibility, int flags, int seq, int lastSyncSeqId, SurfaceControl surfaceControl,
        WindowRelayoutResult outRelayoutResult) {
      WindowRecord rec;
      synchronized (windows) {
        rec = window != null ? windows.get(window.asBinder()) : null;
      }
      if (rec == null) return 0;
      if (attrs != null) rec.attrs.copyFrom(attrs);
      rec.requestedWidth = requestedWidth;
      rec.requestedHeight = requestedHeight;
      if (outRelayoutResult != null) {
        layoutWindow(rec, outRelayoutResult);
      }
      boolean visible = viewVisibility == VISIBLE;
      rec.placeSurface(visible ? surfaceControl : null, visible);
      // From another process, it came in the call's Parcel for the window manager alone, which has
      // its copy of it: without this, the layer would wait for a garbage collection.
      if (surfaceControl != null && !(window instanceof IWindow.Stub)) surfaceControl.release();
      // Input (J8): attributes, visibility and frame of the window for the dispatcher.
      InputWindows.update(window, attrs, viewVisibility, outRelayoutResult != null ? rec.frame : null);
      return 0;
    }

    @Override
    public void relayoutAsync(IWindow window, WindowManager.LayoutParams attrs, int requestedWidth,
        int requestedHeight, int viewVisibility, int flags, int seq, int lastSyncSeqId,
        SurfaceControl surfaceControl) {
      relayout(window, attrs, requestedWidth, requestedHeight, viewVisibility, flags, seq, lastSyncSeqId,
          surfaceControl, null);
    }

    /**
     * WindowManagerService.finishDrawingWindow: the client drew the window; its post-draw
     * transaction (the layers it changes once drawn) is applied.
     */
    public void finishDrawing(IWindow window, SurfaceControl.Transaction postDrawTransaction, int seqId) {
      if (postDrawTransaction != null) postDrawTransaction.apply();
    }

    /**
     * setOnBackInvokedCallbackInfo: the window's top back callback, which the system's back
     * gesture would call. BACK arrives here as a key event (KEYCODE_BACK), which ViewRootImpl
     * hands to the same callbacks: the information is kept, nothing else needs it.
     */
    public void setOnBackInvokedCallbackInfo(IWindow window, android.window.OnBackInvokedCallbackInfo callbackInfo) {
      synchronized (backCallbacks) {
        if (callbackInfo == null) backCallbacks.remove(window.asBinder()); else backCallbacks.put(window.asBinder(), callbackInfo);
      }
    }

    private final Map<IBinder, Object> backCallbacks = new HashMap<>();

    /**
     * getWindowId: the window's WindowState.mWindowId, whose isFocused says whether the window
     * has the focus. Focus observers are kept; focus changes are not reported to them.
     */
    public android.view.IWindowId getWindowId(IBinder window) {
      synchronized (windows) {
        if (!windows.containsKey(window)) return null;
      }
      return new WindowId(window);
    }

    /** The window goes away with its layers (and its sub-windows'), and its input channel (J8). */
    @Override
    public void remove(IBinder clientToken) {
      if (clientToken == null) return;
      WindowRecord rec;
      List<WindowRecord> children = new ArrayList<>();
      synchronized (windows) {
        rec = windows.remove(clientToken);
        for (WindowRecord w : windows.values()) {
          if (rec != null && w.parent == rec) children.add(w);
        }
        for (WindowRecord child : children) windows.remove(child.window.asBinder());
      }
      for (WindowRecord child : children) {
        child.removeSurfaces();
        InputWindows.remove(child.window.asBinder());
      }
      if (rec != null) rec.removeSurfaces();
      InputWindows.remove(clientToken);
    }
  }

  /**
   * A window as WindowManagerService keeps it (WindowState): attributes, requested size, frame, and
   * its layer, under which the application's own surface goes, with Dimmer's dim layer when the
   * window dims behind it.
   */
  private static final class WindowRecord {
    final IWindow window;
    final WindowManager.LayoutParams attrs = new WindowManager.LayoutParams();
    final WindowRecord parent;  // a sub-window's: the window of attrs.token
    final int requestedVisibleTypes;
    int requestedWidth = UNSPECIFIED_LENGTH, requestedHeight = UNSPECIFIED_LENGTH;
    final Rect frame = new Rect();
    final SurfaceControl surface;  // WindowContainer.mSurfaceControl
    SurfaceControl clientSurface;  // WindowStateAnimator.mSurfaceControl, a copy (isClientLocal)
    SurfaceControl dimSurface;     // Dimmer's, while the window dims

    WindowRecord(IWindow window, WindowManager.LayoutParams a, WindowRecord parent, int requestedVisibleTypes) {
      this.window = window;
      this.attrs.copyFrom(a);
      this.parent = parent;
      this.requestedVisibleTypes = requestedVisibleTypes;
      this.surface = new SurfaceControl.Builder().setContainerLayer().setName(toString())
          .setCallsite("WindowContainer.setInitialSurfaceControlProperties").build();
    }

    /**
     * The layers' state after a layout: WindowState.setClientSurface (a new client surface goes
     * under the window's layer), updateSurfacePosition (the frame, less the surface insets, relative
     * to the parent window for a sub-window), the layer by the policy, visibility, and the dim of
     * FLAG_DIM_BEHIND (Dimmer: a black color layer of alpha dimAmount just below the window; no
     * fade).
     */
    void placeSurface(SurfaceControl client, boolean visible) {
      SurfaceControl.Transaction t = new SurfaceControl.Transaction();
      if (client != null && client.isValid()
          && (clientSurface == null || !clientSurface.isSameSurface(client))) {
        removeClientSurface(t);
        clientSurface = new SurfaceControl(client, "setClientSurface");
        t.reparent(clientSurface, surface);
      }
      int x = frame.left - attrs.surfaceInsets.left, y = frame.top - attrs.surfaceInsets.top;
      if (parent != null) {
        t.reparent(surface, parent.surface);
        x += parent.attrs.surfaceInsets.left - parent.frame.left;
        y += parent.attrs.surfaceInsets.top - parent.frame.top;
        t.setLayer(surface, WindowPolicy.subWindowLayer(attrs.type));
      } else {
        t.setLayer(surface, WindowPolicy.windowLayer(attrs.type, false));
      }
      t.setPosition(surface, x, y);
      if (visible) {
        t.show(surface);
      } else {
        // tryStartExitingAnimation without an animation: WindowState.destroySurface.
        removeClientSurface(t);
        t.hide(surface);
      }
      if (visible && (attrs.flags & FLAG_DIM_BEHIND) != 0) {
        if (dimSurface == null) {
          dimSurface = new SurfaceControl.Builder().setColorLayer().setName("Dim Layer for - " + this)
              .setCallsite("DimLayer.makeDimLayer").build();
          t.setColor(dimSurface, new float[] {0f, 0f, 0f});  // Color.BLACK
        }
        t.setRelativeLayer(dimSurface, surface, -1);
        t.setAlpha(dimSurface, attrs.dimAmount);
        t.show(dimSurface);
      } else if (dimSurface != null) {
        t.remove(dimSurface);
        dimSurface = null;
      }
      t.apply();
    }

    /** WindowStateAnimator.removeClientSurfaceWithSync: out of the tree, for its owner alone to keep. */
    private void removeClientSurface(SurfaceControl.Transaction t) {
      if (clientSurface == null) return;
      t.reparent(clientSurface, null);
      clientSurface.release();
      clientSurface = null;
    }

    /** removeImmediately: the window's layer leaves the tree, and the layers under it. */
    void removeSurfaces() {
      SurfaceControl.Transaction t = new SurfaceControl.Transaction();
      removeClientSurface(t);
      if (dimSurface != null) t.remove(dimSurface);
      t.remove(surface);
      t.apply();
      dimSurface = null;
    }

    @Override
    public String toString() {
      return "Window{" + Integer.toHexString(System.identityHashCode(this)) + " u0 " + attrs.getTitle() + "}";
    }
  }

  // WindowManagerGlobal's results of addToDisplay.
  private static final int ADD_BAD_SUBWINDOW_TOKEN = -2, ADD_INVALID_DISPLAY = -9;
  /** WindowManagerGlobal.ADD_FLAG_IN_TOUCH_MODE (phones start in touch mode), ADD_FLAG_APP_VISIBLE. */
  private static final int ADD_FLAG_IN_TOUCH_MODE = 1, ADD_FLAG_APP_VISIBLE = 2;
  /** WindowLayout.UNSPECIFIED_LENGTH, WindowConfiguration.WINDOWING_MODE_FULLSCREEN. */
  private static final int UNSPECIFIED_LENGTH = -1, WINDOWING_MODE_FULLSCREEN = 1;
  private static final int FLAG_DIM_BEHIND = 0x2;  // WindowManager.LayoutParams
  private static final int VISIBLE = 0;  // View.VISIBLE

  /** DisplayPolicy's, used under its own lock. */
  private static final WindowLayout WINDOW_LAYOUT = new WindowLayout();

  /**
   * DisplayPolicy.layoutWindowLw: the frames of the framework's own WindowLayout.computeFrames, on
   * a display without bars nor cutout, in full screen; then the configuration of the window.
   */
  private static void layoutWindow(WindowRecord rec, WindowRelayoutResult out) {
    Rect display = new Rect(0, 0, DisplayService.width(), DisplayService.height());
    out.insetsState.setDisplayFrame(display);
    Rect cutoutSafe = new Rect();
    out.insetsState.getDisplayCutoutSafe(cutoutSafe);
    out.frames.attachedFrame = rec.parent != null ? new Rect(rec.parent.frame) : null;
    synchronized (WINDOW_LAYOUT) {
      WINDOW_LAYOUT.computeFrames(rec.attrs, out.insetsState, cutoutSafe, display, WINDOWING_MODE_FULLSCREEN,
          rec.requestedWidth, rec.requestedHeight, rec.requestedVisibleTypes, 1f, out.frames);
    }
    out.frames.compatScale = 1f;
    rec.frame.set(out.frames.frame);
    Object override = Reflect.newInstance(Reflect.type("android.content.res.Configuration"));
    DisplayService.fillWindowConfiguration(override);
    Reflect.call(out.mergedConfiguration, "setConfiguration", DisplayService.displayConfiguration(), override);
  }
}
