package aa.host;

import android.content.Context;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import java.util.Arrays;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * An open camera that the application loses, through the real framework, in the process of platform-demo once its activity is
 * in the foreground (ProcessLauncher --probe): unplugged, taken by another program, refused by Windows (e2e
 * process-camera-unplugged, -busy, -denied: the device is AA_HOST_CAMERA's). {@link Access} (e2e process-camera-access): the
 * application leaves the screen, then its permission is taken back.
 */
public final class CameraLossProbe {
  private CameraLossProbe() {}

  static final class Preview {
    final LinkedBlockingQueue<Long> images = new LinkedBlockingQueue<>();
    final ImageReader reader = ImageReader.newInstance(640, 480, CameraProbe.YUV_420_888, 3);
    CameraDevice camera;

    /** Images come from now on, unless the camera is lost before the first one. */
    void start(Context context, Handler handler) throws Exception {
      reader.setOnImageAvailableListener(r -> {
        try (Image image = r.acquireNextImage()) {
          if (image != null) images.add(image.getTimestamp());
        } catch (IllegalStateException e) {  // closed meanwhile
        }
      }, handler);
      camera = CameraCaptureProbe.open(context, handler);
      CameraCaptureSession session = CameraCaptureProbe.session(camera, handler, reader.getSurface());
      session.setRepeatingRequest(CameraCaptureProbe.request(camera, 1, reader.getSurface()).build(), null, handler);
    }

    boolean image() throws InterruptedException {
      return images.poll(60, TimeUnit.SECONDS) != null;
    }

    void close() {
      camera.close();
      reader.close();
    }
  }

  /** What the framework told of the device, the state of its session left aside. */
  static String lost() throws InterruptedException {
    String e = CameraProbe.told();
    while (e.equals("prête") || e.equals("active") || e.startsWith("session")) e = CameraProbe.told();
    return e;
  }

  static Object start(CameraProbe.Action check) {
    new Thread(() -> {
      try {
        check.run();
      } catch (Throwable t) {
        System.out.println("caméra : échec " + t);
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  static Handler handler() {
    HandlerThread thread = new HandlerThread("caméra");
    thread.start();
    return new Handler(thread.getLooper());
  }

  public static Object run(Object app) {
    return start(() -> {
      Context context = (Context) app;
      Handler handler = handler();
      ProcessLauncher.permissionFromProbe((String) Reflect.call(context, "getPackageName"), CameraProbe.CAMERA, true);
      CameraManager cameras = (CameraManager) Reflect.call(context, "getSystemService", "camera");
      Preview p = new Preview();
      p.start(context, handler);
      CameraProbe.say(lost());
      CameraProbe.say("perdue : " + lost());
      p.close();
      CameraProbe.say("puis : " + lost() + ", liste " + Arrays.toString(cameras.getCameraIdList()));
    });
  }

  /** The application behind the home screen, then without the permission. */
  public static final class Access {
    private Access() {}

    public static Object run(Object app) {
      return start(() -> {
        Context context = (Context) app;
        String pkg = (String) Reflect.call(context, "getPackageName");
        Handler handler = handler();
        ProcessLauncher.permissionFromProbe(pkg, CameraProbe.CAMERA, true);
        Object ops = Reflect.call(context, "getSystemService", "appops");
        int uid = android.os.Process.myUid();

        Preview p = new Preview();
        p.start(context, handler);
        CameraProbe.say(lost() + ", image " + p.image() + ", opération en cours " + Reflect.call(ops, "isOpActive",
            "android:camera", uid, pkg));
        ProbeTask.toBack();
        CameraProbe.say("derrière l'écran d'accueil : " + lost());
        CameraProbe.say("sur l'appareil perdu : " + CameraProbe.attempt(() -> p.camera.createCaptureRequest(1)));
        p.close();
        CameraProbe.say("puis : " + lost() + ", opération en cours " + Reflect.call(ops, "isOpActive", "android:camera", uid, pkg));

        ProbeTask.toFront(context);
        Preview again = new Preview();
        long until = System.nanoTime() + 60_000_000_000L;
        while (true) {  // until its activity is in front again
          try {
            again.start(context, handler);
            break;
          } catch (CameraAccessException e) {
            CameraProbe.events.clear();
            if (System.nanoTime() > until) throw e;
          }
        }
        CameraProbe.say("de retour : " + lost() + ", image " + again.image());
        ProcessLauncher.permissionFromProbe(pkg, CameraProbe.CAMERA, false);
        CameraProbe.say("permission retirée : " + lost());
        again.close();
        CameraProbe.say("puis : " + lost());
      });
    }
  }
}
