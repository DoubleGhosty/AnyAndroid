package aa.host;

import android.app.Activity;
import android.content.Context;
import android.graphics.Canvas;
import android.media.Image;
import android.media.ImageWriter;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;

/**
 * Surfaces made from a SurfaceControl, as a video player keeps its pictures from one view to the next (e2e
 * process-surface-control, in platform-demo's process): under a SurfaceView's own surface (blue), one layer drawn
 * red, made wider by a transaction then drawn green, one drawn yellow over it, and one drawn white whose surface is
 * destroyed and layer removed; one more is filled by an ImageWriter. A layer's surface is one whatever the number of
 * Surface objects.
 */
public final class SurfaceControlProbe implements SurfaceHolder.Callback {
  private final SurfaceView view;

  private SurfaceControlProbe(SurfaceView view) {
    this.view = view;
  }

  /** ProcessLauncher --probe: false leaves the application running. */
  public static Object run(Object application) throws Exception {
    Activity activity = VideoProbe.activity();
    SurfaceView view = new SurfaceView((Context) activity);
    view.getHolder().addCallback(new SurfaceControlProbe(view));
    Activity.class.getMethod("setContentView", View.class).invoke(activity, view);
    return Boolean.FALSE;
  }

  private static String fill(Surface surface, int color) {
    Canvas canvas = surface.lockCanvas(null);
    canvas.drawColor(color);
    String size = canvas.getWidth() + "x" + canvas.getHeight();
    surface.unlockCanvasAndPost(canvas);
    return size;
  }

  private SurfaceControl layer(String name, int width, int height) {
    return new SurfaceControl.Builder().setName(name).setParent(view.getSurfaceControl()).setBufferSize(width, height).build();
  }

  /** An image of one colour (R, G, B and A bytes) for a window, of its size or not; the writer's width and height as one number. */
  private static long write(Surface surface, int width, int height, int abgr) {
    try (ImageWriter writer = width == 0 ? ImageWriter.newInstance(surface, 1) : ImageWriter.newInstance(surface, 1, 1 /* RGBA_8888 */, width, height)) {
      Image image = writer.dequeueInputImage();
      java.nio.ByteBuffer b = image.getPlanes()[0].getBuffer();
      for (int i = 0; i + 4 <= b.capacity(); i += 4) b.putInt(i, abgr);
      writer.queueInputImage(image);
      return writer.getWidth() * 10000L + writer.getHeight();
    }
  }

  @Override
  public void surfaceCreated(SurfaceHolder holder) {
    fill(holder.getSurface(), 0xFF0000FF);
    SurfaceControl written = layer("écrite", 300, 200);
    Surface images = new Surface(written);
    new SurfaceControl.Transaction().setVisibility(written, true).setLayer(written, 1).setPosition(written, 100, 1000).apply();
    long size = write(images, 0, 0, 0xFFFF00FF);
    // Of another size than the window's: it is not shown.
    System.out.println("ImageWriter vers une fenêtre : " + size + " puis " + write(images, 200, 100, 0xFF00FFFF));
    SurfaceControl first = layer("première", 300, 200), over = layer("dessus", 100, 100), removed = layer("retirée", 300, 200);
    Surface surface = new Surface(first), again = new Surface(first), top = new Surface(over), last = new Surface(removed);
    new SurfaceControl.Transaction()
        .setVisibility(first, true).setLayer(first, 1).setPosition(first, 100, 200)
        .setVisibility(over, true).setLayer(over, 2).setPosition(over, 150, 250)
        .setVisibility(removed, true).setLayer(removed, 1).setPosition(removed, 100, 600)
        .apply();
    String sizes = fill(surface, 0xFFFF0000) + " " + fill(top, 0xFFFFFF00) + " " + fill(last, 0xFFFFFFFF);
    new SurfaceControl.Transaction().setBufferSize(first, 500, 200).apply();
    sizes += " puis " + fill(again, 0xFF00FF00);
    Surface copy = new Surface();
    copy.copyFrom(over);
    surface.allocateBuffers();
    boolean throttled = surface.isProducerThrottlingEnabled();
    surface.setProducerThrottlingEnabled(false);
    surface.setSharedBufferModeEnabled(true);
    surface.setAutoRefreshEnabled(true);
    surface.setAutoRefreshEnabled(false);
    surface.setSharedBufferModeEnabled(false);
    System.out.println("surfaces de couches : " + sizes + ", copie valide " + copy.isValid() + ", producteur retenu " + throttled + " puis "
        + again.isProducerThrottlingEnabled());
    last.destroy();
    new SurfaceControl.Transaction().reparent(removed, null).apply();
    removed.release();
    surface.release();
    System.out.println("après destroy : " + last.isValid() + ", l'autre surface de la couche " + again.isValid());
  }

  @Override
  public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}

  @Override
  public void surfaceDestroyed(SurfaceHolder holder) {}
}
