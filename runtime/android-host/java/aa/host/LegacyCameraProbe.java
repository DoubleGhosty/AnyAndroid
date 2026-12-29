package aa.host;

import android.content.Context;
import android.graphics.BitmapFactory;
import android.graphics.SurfaceTexture;
import android.hardware.Camera;
import android.media.ExifInterface;
import android.view.SurfaceHolder;
import java.io.ByteArrayInputStream;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * The old android.hardware.Camera of the real framework on a pattern of four colours (e2e process-camera-legacy), in the
 * process of platform-demo: who may open it, its parameters and those it refuses, the pictures given to PreviewCallback in
 * both formats and in the application's buffers, a photograph with its Exif, what is refused out of turn, the end.
 * {@link Window} (e2e process-camera-legacy-window-back, -front): its preview in a SurfaceView, turned by
 * setDisplayOrientation as Android's documentation says.
 */
public final class LegacyCameraProbe {
  private LegacyCameraProbe() {}

  /** ImageFormat. */
  private static final int NV21 = 17, YV12 = 0x32315659;

  private static final LinkedBlockingQueue<byte[]> frames = new LinkedBlockingQueue<>();
  private static final LinkedBlockingQueue<String> events = new LinkedBlockingQueue<>();

  public static Object run(Object app) {
    return CameraLossProbe.start(() -> check((Context) app));
  }

  private static <T> T next(LinkedBlockingQueue<T> queue, String what) throws Exception {
    T t = queue.poll(60, TimeUnit.SECONDS);
    if (t == null) throw new IllegalStateException("n'arrive pas : " + what);
    return t;
  }

  private static String size(Camera.Size s) {
    return s.width + "x" + s.height;
  }

  /** The corners of a picture given to PreviewCallback. */
  private static String picture(byte[] data, int width, int height, boolean yv12) {
    int stride = yv12 ? (width + 15) / 16 * 16 : width, chroma = yv12 ? (stride / 2 + 15) / 16 * 16 : width;
    return data.length + " octets " + CameraCaptureProbe.corners(width, height, (x, y) -> {
      int at = stride * height + y / 2 * chroma + (yv12 ? x / 2 : x / 2 * 2);
      double l = data[y * stride + x] & 0xFF, v = (data[at] & 0xFF) - 128;
      double u = (data[yv12 ? at + chroma * (height / 2) : at + 1] & 0xFF) - 128;
      return CameraCaptureProbe.name(CameraCaptureProbe.clamp(l + 1.402 * v), CameraCaptureProbe.clamp(l - 0.344 * u - 0.714 * v),
          CameraCaptureProbe.clamp(l + 1.772 * u));
    });
  }

  private static String set(Camera camera, String key, String value) {
    Camera.Parameters p = camera.getParameters();
    p.set(key, value);
    return CameraProbe.attempt(() -> camera.setParameters(p));
  }

  private static void check(Context context) throws Exception {
    Camera.CameraInfo info = new Camera.CameraInfo();
    Camera.getCameraInfo(0, info);
    CameraProbe.say("ancienne : " + Camera.getNumberOfCameras() + " caméra, face " + info.facing + ", orientation "
        + info.orientation + ", une autre : " + CameraProbe.attempt(() -> Camera.getCameraInfo(1, info)));
    CameraProbe.say("sans permission : " + CameraProbe.attempt(() -> Camera.open(0).release()));
    ProcessLauncher.permissionFromProbe((String) Reflect.call(context, "getPackageName"), CameraProbe.CAMERA, true);
    Camera camera = Camera.open(0);
    camera.setErrorCallback((error, c) -> events.add("erreur " + error));
    parameters(camera);
    preview(camera);
    photograph(camera);
    order(camera);
    camera.release();
    CameraProbe.say("libérée : " + CameraProbe.attempt(camera::startPreview));
    Camera again = Camera.open(0);
    CameraProbe.say("rouverte : " + size(again.getParameters().getPreviewSize()) + ", erreurs " + events);
    again.release();
  }

  private static void parameters(Camera camera) {
    Camera.Parameters p = camera.getParameters();
    int[] fps = p.getSupportedPreviewFpsRange().get(0);
    CameraProbe.say("paramètres : aperçu " + size(p.getPreviewSize()) + " parmi " + p.getSupportedPreviewSizes().size() + ", photo "
        + size(p.getPictureSize()) + ", cadence " + fps[0] + "-" + fps[1] + ", mises au point " + p.getSupportedFocusModes()
        + ", lampe " + p.getSupportedFlashModes() + ", zoom " + p.getMaxZoom());
    CameraProbe.say("paramètres rendus tels quels : " + CameraProbe.attempt(() -> camera.setParameters(camera.getParameters())));
    CameraProbe.say("paramètres refusés : taille " + set(camera, "preview-size", "641x480") + ", lampe "
        + set(camera, "flash-mode", "torch") + ", rotation " + set(camera, "rotation", "45") + ", zoom " + set(camera, "zoom", "100")
        + ", qualité " + set(camera, "jpeg-quality", "101") + ", ni taille : " + set(camera, "picture-size", "x"));
  }

  private static void preview(Camera camera) throws Exception {
    Camera.Parameters p = camera.getParameters();
    p.setPreviewSize(640, 480);
    camera.setParameters(p);
    CameraProbe.say("photo avant l'aperçu : " + CameraProbe.attempt(() -> camera.takePicture(null, null, null, null)));
    SurfaceTexture texture = new SurfaceTexture(false);
    LinkedBlockingQueue<String> drawn = new LinkedBlockingQueue<>();
    texture.setOnFrameAvailableListener(t -> drawn.add("image"), CameraLossProbe.handler());
    camera.setPreviewTexture(texture);
    camera.startPreview();
    next(drawn, "texture");
    camera.setPreviewCallback((data, c) -> frames.add(data));
    byte[] first = next(frames, "image");
    next(frames, "deuxième image");
    CameraProbe.say("images NV21 : " + picture(first, 640, 480, false));
    camera.setPreviewCallback(null);
    CameraProbe.say("taille pendant l'aperçu : " + set(camera, "preview-size", "1280x720"));
    camera.stopPreview();

    p = camera.getParameters();
    p.setPreviewFormat(YV12);
    p.setPreviewSize(176, 144);
    camera.setParameters(p);
    frames.clear();
    byte[] mine = new byte[176 * 144 + 2 * 96 * 72], other = new byte[mine.length];
    // For a buffer that is too small, null, as android_hardware_Camera.cpp does.
    camera.setPreviewCallbackWithBuffer((data, c) -> frames.add(data == null ? new byte[0] : data));
    camera.startPreview();
    camera.addCallbackBuffer(new byte[10]);
    camera.addCallbackBuffer(mine);
    camera.addCallbackBuffer(other);
    int small = next(frames, "tampon trop petit").length;
    byte[] one = next(frames, "tampon"), two = next(frames, "second tampon");
    Thread.sleep(300);
    CameraProbe.say("tampons : trop petit " + small + ", les miens " + (one == mine && two == other) + ", rien de plus " + frames.isEmpty() + ", YV12 "
        + picture(one, 176, 144, true));
    camera.addCallbackBuffer(mine);
    CameraProbe.say("tampon rendu : le même " + (next(frames, "tampon rendu") == mine));
    camera.setPreviewCallbackWithBuffer(null);
    camera.stopPreview();
    p.setPreviewFormat(NV21);
    camera.setParameters(p);
  }

  private static void photograph(Camera camera) throws Exception {
    Camera.Parameters p = camera.getParameters();
    p.setPictureSize(1280, 720);
    p.setRotation(90);
    p.setGpsLatitude(48.8584);
    p.setGpsLongitude(2.2945);
    p.setGpsAltitude(35);
    p.setGpsTimestamp(1_700_000_000L);
    p.setGpsProcessingMethod("gps");
    p.setZoom(33);
    camera.setParameters(p);
    camera.startPreview();
    camera.autoFocus((success, c) -> events.add("nette " + success));
    String order = next(events, "mise au point");
    LinkedBlockingQueue<byte[]> photos = new LinkedBlockingQueue<>();
    camera.takePicture(() -> events.add("obturateur"), (data, c) -> events.add("brute " + (data != null)), null, (data, c) -> {
      events.add("photo");
      photos.add(data);
      c.startPreview();
      events.add("aperçu repris");
    });
    for (int i = 0; i < 4; i++) order += ", " + next(events, "photo");
    byte[] jpeg = next(photos, "photo");
    ExifInterface exif = new ExifInterface(new ByteArrayInputStream(jpeg));
    float[] at = new float[2];
    exif.getLatLong(at);
    CameraProbe.say("photo : " + order);
    CameraProbe.say("photo : " + CameraCaptureProbe.bitmap(BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, null))
        + ", orientation " + exif.getAttributeInt("Orientation", 0) + ", lieu " + Math.round(at[0] * 1e4) / 1e4 + " "
        + Math.round(at[1] * 1e4) / 1e4);
    camera.setOneShotPreviewCallback((data, c) -> frames.add(data));
    next(frames, "image après la photo");
  }

  private static void order(Camera camera) {
    CameraProbe.say("orientation de 45 degrés : " + CameraProbe.attempt(() -> camera.setDisplayOrientation(45)));
    camera.unlock();
    CameraProbe.say("déverrouillée : " + CameraProbe.attempt(camera::startPreview) + ", "
        + CameraProbe.attempt(camera::getParameters));
    camera.lock();
    CameraProbe.say("reverrouillée : " + CameraProbe.attempt(camera::startPreview));
    camera.stopPreview();
    CameraProbe.say("mise au point sans aperçu : " + CameraProbe.attempt(() -> camera.autoFocus(null)));
  }

  /** The camera is unplugged during the preview: onError(CAMERA_ERROR_EVICTED), then nothing works. */
  public static final class Loss {
    private Loss() {}

    public static Object run(Object app) {
      return CameraLossProbe.start(() -> {
        ProcessLauncher.permissionFromProbe((String) Reflect.call(app, "getPackageName"), CameraProbe.CAMERA, true);
        Camera camera = Camera.open(0);
        camera.setErrorCallback((error, c) -> events.add("erreur " + error));
        SurfaceTexture texture = new SurfaceTexture(false);
        camera.setPreviewTexture(texture);
        camera.startPreview();
        CameraProbe.say("débranchée : " + next(events, "erreur") + ", photo : "
            + CameraProbe.attempt(() -> camera.takePicture(null, null, null, null)));
        camera.release();
        CameraProbe.say("après : " + Camera.getNumberOfCameras() + " caméra, "
            + CameraProbe.attempt(() -> Camera.open(0).release()));
        texture.release();
      });
    }
  }

  /** Opened and shown on the main thread, as applications do. */
  public static final class Window implements SurfaceHolder.Callback {
    private final Camera camera;

    private Window() {
      camera = Camera.open(0);
      Camera.CameraInfo info = new Camera.CameraInfo();
      Camera.getCameraInfo(0, info);
      camera.setDisplayOrientation(info.facing == 1 ? (360 - info.orientation) % 360 : info.orientation);
    }

    public static Object run(Object app) {
      new Thread(() -> {
        try {
          ProcessLauncher.permissionFromProbe((String) Reflect.call(app, "getPackageName"), CameraProbe.CAMERA, true);
          ProbeTask.onMain(() -> {
            try {
              VideoProbe.show(new Window());
            } catch (Exception e) {
              throw new IllegalStateException(e);
            }
          });
        } catch (Throwable t) {
          System.out.println("caméra : échec " + t);
          ProcessLauncher.endFromProbe();
        }
      }, "sonde").start();
      return Boolean.FALSE;
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
      try {
        camera.setPreviewDisplay(holder);
        camera.startPreview();
        CameraProbe.say("ancienne : aperçu dans la fenêtre");
      } catch (java.io.IOException e) {
        CameraProbe.say("échec " + e);
      }
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
      camera.release();
    }
  }
}
