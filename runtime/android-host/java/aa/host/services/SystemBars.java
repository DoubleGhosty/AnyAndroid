package aa.host.services;

import android.content.res.Resources;
import android.graphics.Insets;
import android.graphics.Point;
import android.graphics.Rect;
import android.view.InsetsSource;
import android.view.InsetsSourceControl;
import android.view.InsetsState;
import android.view.SurfaceControl;
import android.view.WindowInsets;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

/**
 * The insets of the system bars: InsetsStateController, its InsetsSourceProviders and InsetsPolicy, for the one display.
 * A bar is a source of the InsetsState every window gets; the window that controls it (the one with the focus, or the full
 * screen one under a dialog that would show again a bar it hides) gets an InsetsSourceControl with its leash, and says
 * with its requested visible types whether the bar is visible: the other windows are then told of the new state.
 *
 * The device has no bar by default: no SystemUI draws them, and config_showNavigationBar is false. The file
 * /data/system/system_bars says which ones it has: "status", "navigation" or both. Their place is then kept, of the height
 * the image gives, and their windows are empty.
 *
 * Not done: the bars a swipe shows for a moment (showTransient), those SystemUI forces, the sizes of the configuration
 * without the bars (an application that targets Android 15 has them with the bars too).
 */
final class SystemBars {
  private SystemBars() {}

  /** InsetsControlTarget: a window. */
  interface Target {
    int requestedVisibleTypes();

    /** canBeTopFullscreenOpaqueWindow: an application's window over the whole display. */
    boolean isFullscreen();

    /** notifyInsetsControlChanged. */
    void insetsControlChanged();
  }

  /** InsetsSourceProvider, of a bar's window. */
  private static final class Bar {
    final int type;
    final int layer;
    /** The other sources of the window (InsetsFrameProvider), which nothing hides. */
    final int[] others;
    boolean clientVisible = true;
    Target target;
    InsetsSourceControl control;

    Bar(int type, int layer, int... others) {
      this.type = type;
      this.layer = layer;
      this.others = others;
    }

    InsetsSource source(int sourceType) {
      return new InsetsSource(InsetsSource.createId(this, 0, sourceType), sourceType).setFrame(frame(type));
    }
  }

  private static final List<Bar> BARS = new ArrayList<>();

  static {
    String present = "";
    try {
      present = new String(Files.readAllBytes(Paths.get("/data/system/system_bars")), StandardCharsets.UTF_8);
    } catch (java.io.IOException e) {
      // No such file: no bar.
    }
    // TYPE_STATUS_BAR and TYPE_NAVIGATION_BAR; what StatusBarWindowControllerImpl and NavigationBar (three buttons) provide.
    int tappable = WindowInsets.Type.tappableElement(), gestures = WindowInsets.Type.mandatorySystemGestures();
    if (present.contains("status")) {
      BARS.add(new Bar(WindowInsets.Type.statusBars(), WindowPolicy.windowLayer(2000, true), tappable, gestures));
    }
    if (present.contains("navigation")) {
      BARS.add(new Bar(WindowInsets.Type.navigationBars(), WindowPolicy.windowLayer(2019, true), tappable, gestures));
    }
  }

  static boolean present() {
    return !BARS.isEmpty();
  }

  static boolean hasNavigationBar() {
    for (Bar b : BARS) if (b.type == WindowInsets.Type.navigationBars()) return true;
    return false;
  }

  private static int dimension(String name) {
    Resources res = Resources.getSystem();
    return res.getDimensionPixelSize(res.getIdentifier(name, "dimen", "android"));
  }

  /** At the top; at the bottom, or on the side of the buttons once turned (config_navBarCanMove). */
  private static Rect frame(int type) {
    int width = DisplayService.width(), height = DisplayService.height();
    if (type == WindowInsets.Type.statusBars()) return new Rect(0, 0, width, dimension("status_bar_height"));
    Resources res = Resources.getSystem();
    boolean moves = res.getBoolean(res.getIdentifier("config_navBarCanMove", "bool", "android"));
    int rotation = DisplayService.rotation();
    if (moves && rotation == 1) return new Rect(width - dimension("navigation_bar_width"), 0, width, height);
    if (moves && rotation == 3) return new Rect(0, 0, dimension("navigation_bar_width"), height);
    return new Rect(0, height - dimension("navigation_bar_height"), width, height);
  }

  /** The sources of the bars in the state of a window. */
  static synchronized void addTo(InsetsState state) {
    for (Bar b : BARS) {
      state.addSource(b.source(b.type).setVisible(b.clientVisible));
      for (int other : b.others) state.addSource(b.source(other).setVisible(true));
    }
  }

  /** getControlsForDispatch; null for a window that controls nothing. */
  static synchronized InsetsSourceControl[] controlsOf(Target target) {
    List<InsetsSourceControl> out = new ArrayList<>();
    for (Bar b : BARS) if (b.target == target) out.add(b.control);
    return out.isEmpty() ? null : out.toArray(new InsetsSourceControl[0]);
  }

  /**
   * updateBarControlTarget, for the window that has the focus and the topmost full screen one: those who lose or get a
   * control are told, then a new target is heard. True if a bar is shown or hidden by it.
   */
  static synchronized boolean updateControlTarget(Target focused, Target topFullscreen) {
    Set<Target> changed = new LinkedHashSet<>();
    List<Bar> given = new ArrayList<>();
    for (Bar b : BARS) {
      Target target = focused;
      if ((focused == null || !focused.isFullscreen()) && topFullscreen != null
          && (topFullscreen.requestedVisibleTypes() & b.type) == 0) {
        target = topFullscreen;  // topAppHidesSystemBar
      }
      if (target == b.target) continue;
      if (b.target != null) changed.add(b.target);
      if (target != null) changed.add(target);
      give(b, target);
      if (target != null) given.add(b);
    }
    boolean shown = false;
    for (Target t : changed) t.insetsControlChanged();
    for (Bar b : given) shown |= setVisible(b, (b.target.requestedVisibleTypes() & b.type) != 0);
    // A bar nobody controls any more is visible, as by default (updateControlForTarget).
    for (Bar b : BARS) if (b.target == null) shown |= setVisible(b, true);
    return shown;
  }

  private static boolean setVisible(Bar b, boolean visible) {
    boolean changed = b.clientVisible != visible;
    b.clientVisible = visible;
    return changed;
  }

  /** onRequestedVisibleTypesChanged: only the target of a bar shows or hides it. */
  static synchronized boolean requestedVisibleTypesChanged(Target caller, int changedTypes) {
    boolean changed = false;
    for (Bar b : BARS) {
      if (b.target == caller && (b.type & changedTypes) != 0) {
        changed |= setVisible(b, (caller.requestedVisibleTypes() & b.type) != 0);
      }
    }
    return changed;
  }

  /** The display turned: the bars have another place, their targets another control. */
  static synchronized void displayChanged() {
    Set<Target> targets = new LinkedHashSet<>();
    for (Bar b : BARS) {
      if (b.target == null) continue;
      targets.add(b.target);
      give(b, b.target);
    }
    for (Target t : targets) t.insetsControlChanged();
  }

  /** updateControlForTarget: a new leash, which its target moves and fades. */
  private static void give(Bar b, Target target) {
    SurfaceControl.Transaction t = new SurfaceControl.Transaction();
    if (b.control != null) t.remove(b.control.getLeash());
    b.control = null;
    b.target = target;
    if (target != null) {
      Rect frame = frame(b.type);
      Rect display = new Rect(0, 0, DisplayService.width(), DisplayService.height());
      SurfaceControl leash = new SurfaceControl.Builder().setContainerLayer()
          .setName("animation-leash of insets_animation").setCallsite("SurfaceAnimator.createAnimationLeash").build();
      t.setLayer(leash, WindowPolicy.surfaceLayer(b.layer, 0));
      t.setPosition(leash, frame.left, frame.top);
      if (b.clientVisible) t.show(leash);
      Insets hint = b.source(b.type).calculateInsets(display, display, true);
      b.control = new InsetsSourceControl(InsetsSource.createId(b, 0, b.type), b.type, leash, b.clientVisible,
          new Point(frame.left, frame.top), hint);
    }
    t.apply();
  }
}
