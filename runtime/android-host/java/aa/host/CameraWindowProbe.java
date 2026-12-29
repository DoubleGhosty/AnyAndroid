package aa.host;

import android.app.Activity;
import android.content.Context;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraDevice;
import android.os.Handler;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Camera2's preview in the window of platform-demo (e2e process-camera-window-back, -front): a SurfaceView over all the
 * activity, whose pixels the test reads. The pattern of AA_HOST_CAMERA is upright there, mirrored for a front camera, though the
 * sensor is on its side. {@link Landscape} (e2e process-camera-window-landscape): on a display turned by the activity.
 */
public final class CameraWindowProbe implements SurfaceHolder.Callback {
  private final CountDownLatch ready = new CountDownLatch(1);

  private CameraWindowProbe() {}

  @Override
  public void surfaceCreated(SurfaceHolder holder) {}

  @Override
  public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
    ready.countDown();
  }

  @Override
  public void surfaceDestroyed(SurfaceHolder holder) {}

  /** The same, once the activity has asked for the landscape and has it. */
  public static final class Landscape {
    private Landscape() {}

    public static Object run(Object app) {
      return start(app, true);
    }
  }

  public static Object run(Object app) {
    return start(app, false);
  }

  private static Object start(Object app, boolean landscape) {
    new Thread(() -> {
      try {
        if (landscape) turn();
        new CameraWindowProbe().check((Context) app);
      } catch (Throwable t) {
        System.out.println("caméra : échec " + t);
        t.printStackTrace(System.out);
        ProcessLauncher.endFromProbe();
      }
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void turn() throws Exception {
    ProbeTask.onMain(() -> Reflect.call(VideoProbe.activity(), "setRequestedOrientation", 0 /* SCREEN_ORIENTATION_LANDSCAPE */));
    boolean[] turned = new boolean[1];
    long until = System.nanoTime() + 60_000_000_000L;
    while (!turned[0]) {
      if (System.nanoTime() > until) throw new IllegalStateException("l'écran ne tourne pas");
      Thread.sleep(50);
      ProbeTask.onMain(() -> {
        Object configuration = Reflect.call(Reflect.call(VideoProbe.activity(), "getResources"), "getConfiguration");
        turned[0] = (Integer) Reflect.get(configuration, "orientation") == 2 /* ORIENTATION_LANDSCAPE */;
      });
    }
  }

  private void check(Context context) throws Exception {
    ProcessLauncher.permissionFromProbe((String) Reflect.call(context, "getPackageName"), CameraProbe.CAMERA, true);
    SurfaceView[] view = new SurfaceView[1];
    ProbeTask.onMain(() -> {
      Activity activity = VideoProbe.activity();
      view[0] = new SurfaceView((Context) activity);
      view[0].getHolder().addCallback(this);
      try {
        Activity.class.getMethod("setContentView", View.class).invoke(activity, view[0]);
      } catch (ReflectiveOperationException e) {
        throw new IllegalStateException(e);
      }
    });
    if (!ready.await(60, TimeUnit.SECONDS)) throw new IllegalStateException("pas de surface");
    Handler handler = CameraLossProbe.handler();
    CameraDevice camera = CameraCaptureProbe.open(context, handler);
    CameraCaptureSession session = CameraCaptureProbe.session(camera, handler, view[0].getHolder().getSurface());
    session.setRepeatingRequest(CameraCaptureProbe.request(camera, 1, view[0].getHolder().getSurface()).build(), null, handler);
    CameraProbe.say("aperçu dans la fenêtre");
  }
}
