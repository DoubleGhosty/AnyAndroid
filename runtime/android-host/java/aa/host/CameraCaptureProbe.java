package aa.host;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.SurfaceTexture;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureFailure;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.media.ExifInterface;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Surface;
import java.io.ByteArrayInputStream;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * Camera2 of the real framework without a window (e2e process-camera-capture), in the process of platform-demo once its
 * activity is in the foreground (ProcessLauncher --probe), on the camera made up by AA_HOST_CAMERA, a pattern of four colours
 * with a white square in its middle: a preview to a YUV ImageReader and a SurfaceTexture; a photograph and its Exif, read
 * back; a burst; the zoom; what is refused; a reader closed while it is used; the end.
 */
public final class CameraCaptureProbe {
  private CameraCaptureProbe() {}

  private static final int PREVIEW = 1, STILL = 2;
  private static final LinkedBlockingQueue<String> events = CameraProbe.events;
  private static Handler handler;
  private static CameraDevice device;

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        System.out.println("caméra : échec " + t);
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void say(String line) {
    CameraProbe.say(line);
  }

  private static <T> T next(LinkedBlockingQueue<T> queue, String what) throws InterruptedException {
    T t = queue.poll(60, TimeUnit.SECONDS);
    if (t == null) throw new IllegalStateException("n'arrive pas : " + what);
    return t;
  }

  // --- the device and its sessions ---

  static CameraDevice open(Context context, Handler h) throws Exception {
    CameraManager cameras = (CameraManager) Reflect.call(context, "getSystemService", "camera");
    LinkedBlockingQueue<CameraDevice> opened = new LinkedBlockingQueue<>();
    cameras.openCamera("0", CameraProbe.states(opened), h);
    return next(opened, "ouverture");
  }

  /** The session of those surfaces; null when they are refused. */
  static CameraCaptureSession session(CameraDevice camera, Handler h, Surface... surfaces) throws Exception {
    LinkedBlockingQueue<Object> done = new LinkedBlockingQueue<>();
    camera.createCaptureSession(Arrays.asList(surfaces), new CameraCaptureSession.StateCallback() {
      @Override
      public void onConfigured(CameraCaptureSession session) {
        done.add(session);
      }

      @Override
      public void onConfigureFailed(CameraCaptureSession session) {
        done.add(Boolean.FALSE);
      }

      @Override
      public void onReady(CameraCaptureSession session) {
        events.add("prête");
      }

      @Override
      public void onActive(CameraCaptureSession session) {
        events.add("active");
      }

      @Override
      public void onClosed(CameraCaptureSession session) {
        events.add("session fermée");
      }
    }, h);
    Object s = next(done, "session");
    return s instanceof CameraCaptureSession ? (CameraCaptureSession) s : null;
  }

  /** What was told of some requests, in its order. */
  private static final class Captures extends CameraCaptureSession.CaptureCallback {
    final LinkedBlockingQueue<TotalCaptureResult> results = new LinkedBlockingQueue<>();
    final LinkedBlockingQueue<String> ends = new LinkedBlockingQueue<>();
    final List<Long> frames = new ArrayList<>(), times = new ArrayList<>();
    private long started;
    boolean ordered = true;

    @Override
    public void onCaptureStarted(CameraCaptureSession session, CaptureRequest request, long timestamp, long frameNumber) {
      ordered &= started == 0 || timestamp > started;
      started = timestamp;
    }

    @Override
    public void onCaptureCompleted(CameraCaptureSession session, CaptureRequest request, TotalCaptureResult result) {
      synchronized (frames) {
        ordered &= frames.isEmpty() || result.getFrameNumber() > frames.get(frames.size() - 1);
        frames.add(result.getFrameNumber());
        times.add(result.get(new CaptureResult.Key<>("android.sensor.timestamp", Long.class)));
        ordered &= times.get(times.size() - 1) <= started;
      }
      results.add(result);
    }

    @Override
    public void onCaptureFailed(CameraCaptureSession session, CaptureRequest request, CaptureFailure failure) {
      ends.add("manquée " + failure.getReason());
    }

    @Override
    public void onCaptureBufferLost(CameraCaptureSession session, CaptureRequest request, Surface target, long frameNumber) {
      ends.add("image perdue");
    }

    @Override
    public void onCaptureSequenceCompleted(CameraCaptureSession session, int sequenceId, long frameNumber) {
      ends.add("suite finie");
    }

    @Override
    public void onCaptureSequenceAborted(CameraCaptureSession session, int sequenceId) {
      ends.add("suite abandonnée");
    }

    boolean took(long time) {
      synchronized (frames) {
        return times.contains(time);
      }
    }
  }

  static CaptureRequest.Builder request(CameraDevice camera, int template, Surface... targets) throws Exception {
    CaptureRequest.Builder b = camera.createCaptureRequest(template);
    for (Surface s : targets) b.addTarget(s);
    return b;
  }

  static <T> void set(CaptureRequest.Builder b, String name, Class<T> type, T value) {
    b.set(new CaptureRequest.Key<>(name, type), value);
  }

  // --- the pictures ---

  private static final String[] NAMES = {"noir", "rouge", "vert", "jaune", "bleu", "violet", "cyan", "blanc"};

  /** The nearest of eight colours, "?" when none is near. */
  static String name(int r, int g, int b) {
    for (int v : new int[] {r, g, b}) if (v > 60 && v < 195) return "?(" + r + "," + g + "," + b + ")";
    return NAMES[(r > 127 ? 1 : 0) + (g > 127 ? 2 : 0) + (b > 127 ? 4 : 0)];
  }

  private interface Pixels {
    String at(int x, int y);
  }

  /** The four corners, row by row, and the middle. */
  private static String corners(int width, int height, Pixels p) {
    int x = width / 8, y = height / 8;
    return p.at(x, y) + " " + p.at(width - 1 - x, y) + " / " + p.at(x, height - 1 - y) + " "
        + p.at(width - 1 - x, height - 1 - y) + ", milieu " + p.at(width / 2, height / 2);
  }

  private static int clamp(double v) {
    return Math.max(0, Math.min(255, (int) Math.round(v)));
  }

  private static String yuv(Image image) {
    Image.Plane[] planes = image.getPlanes();
    return corners(image.getWidth(), image.getHeight(), (x, y) -> {
      int[] v = new int[3];
      for (int i = 0; i < 3; i++) {
        int px = i == 0 ? x : x / 2, py = i == 0 ? y : y / 2;
        v[i] = planes[i].getBuffer().get(py * planes[i].getRowStride() + px * planes[i].getPixelStride()) & 0xFF;
      }
      double u = v[1] - 128, w = v[2] - 128;
      return name(clamp(v[0] + 1.402 * w), clamp(v[0] - 0.344 * u - 0.714 * w), clamp(v[0] + 1.772 * u));
    });
  }

  private static String bitmap(Bitmap b) {
    return b.getWidth() + "x" + b.getHeight() + " " + corners(b.getWidth(), b.getHeight(), (x, y) -> {
      int c = b.getPixel(x, y);
      return name(c >> 16 & 0xFF, c >> 8 & 0xFF, c & 0xFF);
    });
  }

  private static byte[] bytes(Image image) {
    ByteBuffer b = image.getPlanes()[0].getBuffer();
    byte[] out = new byte[b.remaining()];
    b.get(out);
    return out;
  }

  /** A reader whose images wait in a queue. */
  private static LinkedBlockingQueue<Image> images(ImageReader reader) {
    LinkedBlockingQueue<Image> queue = new LinkedBlockingQueue<>();
    reader.setOnImageAvailableListener(r -> {
      Image image = r.acquireNextImage();
      if (image != null) queue.add(image);
    }, handler);
    return queue;
  }

  private static void check(Context context) throws Exception {
    ProcessLauncher.permissionFromProbe((String) Reflect.call(context, "getPackageName"), CameraProbe.CAMERA, true);
    HandlerThread thread = new HandlerThread("caméra");
    thread.start();
    handler = new Handler(thread.getLooper());
    device = open(context, handler);
    say(CameraProbe.told());
    preview();
    photograph();
    refusals();
    closedReader();
    device.close();
    String e = CameraProbe.told();
    while (!e.equals("fermée") && !e.equals("rien")) e = CameraProbe.told();
    say("fin : " + e);
  }

  /** Two outputs at once; the sensor's picture is on its side. */
  private static void preview() throws Exception {
    ImageReader reader = ImageReader.newInstance(640, 480, CameraProbe.YUV_420_888, 3);
    LinkedBlockingQueue<Image> images = images(reader);
    SurfaceTexture texture = new SurfaceTexture(false);
    texture.setDefaultBufferSize(1280, 720);
    LinkedBlockingQueue<String> frames = new LinkedBlockingQueue<>();
    texture.setOnFrameAvailableListener(t -> frames.add("image"), handler);
    Surface drawn = new Surface(texture);
    events.clear();
    CameraCaptureSession session = session(device, handler, reader.getSurface(), drawn);
    say("aperçu : " + CameraProbe.told());
    Captures told = new Captures();
    session.setRepeatingRequest(request(device, PREVIEW, reader.getSurface(), drawn).build(), told, handler);
    say("aperçu : " + CameraProbe.told());
    boolean known = true;
    for (int i = 0; i < 10; i++) {
      try (Image image = next(images, "image")) {
        if (i == 0) say("aperçu : " + image.getWidth() + "x" + image.getHeight() + " " + yuv(image));
        while (told.results.poll(60, TimeUnit.SECONDS) != null && !told.took(image.getTimestamp())) {
          // its result may come after it
        }
        known &= told.took(image.getTimestamp());
      }
    }
    next(frames, "texture");
    session.stopRepeating();
    say("aperçu : dix images, chacune avec son résultat " + known + ", dans l'ordre " + told.ordered + ", "
        + next(told.ends, "fin de la suite") + ", " + CameraProbe.told());
    images.clear();
    session.close();
    say("aperçu : " + CameraProbe.told());
    reader.close();
    drawn.release();
    texture.release();
  }

  private static void photograph() throws Exception {
    ImageReader reader = ImageReader.newInstance(1280, 720, CameraProbe.JPEG, 4);
    LinkedBlockingQueue<Image> images = images(reader);
    CameraCaptureSession session = session(device, handler, reader.getSurface());
    CaptureRequest.Builder b = request(device, STILL, reader.getSurface());
    set(b, "android.jpeg.orientation", Integer.class, 90);
    set(b, "android.jpeg.quality", Byte.class, (byte) 90);
    android.location.Location place = new android.location.Location("gps");
    place.setLatitude(48.8584);
    place.setLongitude(2.2945);
    place.setTime(1_700_000_000_000L);
    set(b, "android.jpeg.gpsLocation", android.location.Location.class, place);
    Captures told = new Captures();
    session.capture(b.build(), told, handler);
    try (Image image = next(images, "photo")) {
      byte[] jpeg = bytes(image);
      say("photo : format " + image.getFormat() + ", " + bitmap(BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, null)));
      ExifInterface exif = new ExifInterface(new ByteArrayInputStream(jpeg));
      float[] at = new float[2];
      exif.getLatLong(at);
      byte[] small = exif.getThumbnailBytes();
      String date = exif.getAttribute("DateTime");
      say("photo : Exif : orientation " + exif.getAttributeInt("Orientation", 0) + ", " + exif.getAttribute("ImageWidth") + "x"
          + exif.getAttribute("ImageLength") + ", lieu " + Math.round(at[0] * 1e4) / 1e4 + " " + Math.round(at[1] * 1e4) / 1e4
          + ", datée " + (date != null && date.matches("\\d{4}:\\d\\d:\\d\\d \\d\\d:\\d\\d:\\d\\d")) + ", vignette "
          + bitmap(BitmapFactory.decodeByteArray(small, 0, small.length, null)));
    }
    TotalCaptureResult result = next(told.results, "résultat");
    say("photo : résultat : orientation " + result.get(new CaptureResult.Key<>("android.jpeg.orientation", Integer.class))
        + ", exposition " + result.get(new CaptureResult.Key<>("android.control.aeState", Integer.class)) + ", "
        + next(told.ends, "fin"));

    // Three in a row, the last one as near as it can.
    List<CaptureRequest> burst = new ArrayList<>();
    for (float zoom : new float[] {1, 2, 4}) {
      CaptureRequest.Builder one = request(device, STILL, reader.getSurface());
      set(one, "android.control.zoomRatio", Float.class, zoom);
      burst.add(one.build());
    }
    session.captureBurst(burst, told, handler);
    for (int i = 0; i < 3; i++) {
      try (Image image = next(images, "rafale")) {
        byte[] jpeg = bytes(image);
        say("rafale : zoom " + next(told.results, "résultat").get(new CaptureResult.Key<>("android.control.zoomRatio",
            Float.class)) + " : " + bitmap(BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, null)));
      }
    }
    say("rafale : " + next(told.ends, "fin") + ", dans l'ordre " + told.ordered);
    session.close();
    reader.close();
  }

  private static void refusals() throws Exception {
    ImageReader reader = ImageReader.newInstance(640, 480, CameraProbe.YUV_420_888, 2);
    ImageReader odd = ImageReader.newInstance(641, 479, CameraProbe.YUV_420_888, 2);
    ImageReader raw = ImageReader.newInstance(640, 480, 0x20 /* RAW_SENSOR */, 2);
    say("taille inconnue : " + (session(device, handler, odd.getSurface()) == null ? "refusée" : "acceptée") + ", format RAW : "
        + (session(device, handler, raw.getSurface()) == null ? "refusé" : "accepté"));
    CameraCaptureSession session = session(device, handler, reader.getSurface());
    say("sans surface : " + CameraProbe.attempt(() -> session.capture(request(device, PREVIEW).build(), null, handler)));
    say("surface d'une autre session : "
        + CameraProbe.attempt(() -> session.capture(request(device, PREVIEW, odd.getSurface()).build(), null, handler)));
    say("modèle manuel : " + CameraProbe.attempt(() -> device.createCaptureRequest(6 /* MANUAL */)));
    session.close();
    say("session fermée : "
        + CameraProbe.attempt(() -> session.capture(request(device, PREVIEW, reader.getSurface()).build(), null, handler)));
    odd.close();
    raw.close();
    reader.close();
  }

  /** The application closes a reader that a repeating request still fills: the request ends by itself. */
  private static void closedReader() throws Exception {
    ImageReader reader = ImageReader.newInstance(640, 480, CameraProbe.YUV_420_888, 2);
    LinkedBlockingQueue<Image> images = images(reader);
    CameraCaptureSession session = session(device, handler, reader.getSurface());
    Captures told = new Captures();
    session.setRepeatingRequest(request(device, PREVIEW, reader.getSurface()).build(), told, handler);
    next(images, "image").close();
    reader.close();
    String end = next(told.ends, "fin");
    while (end.equals("image perdue")) end = next(told.ends, "fin");
    say("lecteur fermé pendant l'aperçu : " + end);
    session.close();
  }
}
