package aa.host;

import android.content.Context;
import android.graphics.Rect;
import android.graphics.SurfaceTexture;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Size;
import java.util.Arrays;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * CameraManager of the real framework over "media.camera" (e2e process-camera-service), in the process of platform-demo once
 * its activity is in the foreground (ProcessLauncher --probe): the cameras and what they say of themselves, on a camera made
 * up (AA_HOST_CAMERA); its lamp, which it has not; who may open it and who may not. With AA_HOST_CAMERA=none (e2e
 * process-camera-none), a device without a camera.
 */
public final class CameraProbe {
  private CameraProbe() {}

  /** ImageFormat. */
  static final int JPEG = 0x100, YUV_420_888 = 0x23;
  static final String CAMERA = "android.permission.CAMERA";
  static final LinkedBlockingQueue<String> events = new LinkedBlockingQueue<>();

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

  static void say(String line) {
    System.out.println("caméra : " + line);
  }

  interface Action {
    void run() throws Exception;
  }

  /** The exception of a call, as an application sees it, without the numbers that change. */
  static String attempt(Action a) {
    try {
      a.run();
      return "accepté";
    } catch (CameraAccessException e) {
      return "CameraAccessException " + e.getReason() + " (" + plain(e.getMessage()) + ")";
    } catch (Exception e) {
      return e.getClass().getSimpleName() + " (" + plain(e.getMessage()) + ")";
    }
  }

  private static String plain(String s) {
    return s == null ? "" : s.replaceAll("PID \\d+", "PID n").replaceAll("UID \\d+", "UID n");
  }

  /** The next thing the framework told, within a minute. */
  static String told() throws InterruptedException {
    String e = events.poll(60, TimeUnit.SECONDS);
    return e == null ? "rien" : e;
  }

  static CameraDevice.StateCallback states(LinkedBlockingQueue<CameraDevice> opened) {
    return new CameraDevice.StateCallback() {
      @Override
      public void onOpened(CameraDevice camera) {
        events.add("ouverte " + camera.getId());
        opened.add(camera);
      }

      @Override
      public void onClosed(CameraDevice camera) {
        events.add("fermée");
      }

      @Override
      public void onDisconnected(CameraDevice camera) {
        events.add("déconnectée");
        opened.add(camera);
      }

      @Override
      public void onError(CameraDevice camera, int error) {
        events.add("erreur " + error);
        opened.add(camera);
      }
    };
  }

  static <T> T get(CameraCharacteristics c, String name, Class<T> type) {
    return c.get(new CameraCharacteristics.Key<>(name, type));
  }

  private static String sizes(Size[] sizes) {
    return sizes == null ? "aucune" : sizes.length + " tailles de " + sizes[0] + " à " + sizes[sizes.length - 1];
  }

  private static void describe(CameraManager cameras) throws Exception {
    CameraCharacteristics c = cameras.getCameraCharacteristics("0");
    say("niveau " + get(c, "android.info.supportedHardwareLevel", Integer.class) + ", face "
        + get(c, "android.lens.facing", Integer.class) + ", capteur tourné de "
        + get(c, "android.sensor.orientation", Integer.class) + "°, lampe "
        + get(c, "android.flash.info.available", Boolean.class));
    say("capteur " + get(c, "android.sensor.info.activeArraySize", Rect.class) + ", pixels "
        + get(c, "android.sensor.info.pixelArraySize", Size.class) + ", zoom "
        + get(c, "android.scaler.availableMaxDigitalZoom", Float.class) + ", version "
        + get(c, "android.info.version", String.class));
    say("capacités " + Arrays.toString(get(c, "android.request.availableCapabilities", int[].class)) + ", exposition "
        + Arrays.toString(get(c, "android.control.aeAvailableModes", int[].class)) + ", mise au point "
        + Arrays.toString(get(c, "android.control.afAvailableModes", int[].class)) + ", flux "
        + Arrays.toString(get(c, "android.request.maxNumOutputStreams", int[].class)));
    CameraCharacteristics.Key<?> rates =
        (CameraCharacteristics.Key<?>) Reflect.getStatic(CameraCharacteristics.class, "CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES");
    say("cadences " + Arrays.toString((Object[]) c.get(rates)));
    StreamConfigurationMap map = get(c, "android.scaler.streamConfigurationMap", StreamConfigurationMap.class);
    int[] formats = map.getOutputFormats();
    Arrays.sort(formats);
    say("formats " + Arrays.toString(formats) + ", JPEG " + sizes(map.getOutputSizes(JPEG)) + ", YUV "
        + sizes(map.getOutputSizes(YUV_420_888)) + ", texture " + sizes(map.getOutputSizes(SurfaceTexture.class)));
    Object[] combinations = (Object[]) get(c, "android.scaler.mandatoryStreamCombinations",
        Reflect.type("[Landroid.hardware.camera2.params.MandatoryStreamCombination;"));
    say(combinations.length + " combinaisons garanties ; clés : " + c.getKeys().size() + " de la caméra, "
        + c.getAvailableCaptureRequestKeys().size() + " d'une demande, " + c.getAvailableCaptureResultKeys().size()
        + " d'un résultat");
  }

  private static void check(Context context) throws Exception {
    String pkg = (String) Reflect.call(context, "getPackageName");
    CameraManager cameras = (CameraManager) Reflect.call(context, "getSystemService", "camera");
    Object packages = Reflect.call(context, "getPackageManager");
    HandlerThread thread = new HandlerThread("caméra");
    thread.start();
    Handler handler = new Handler(thread.getLooper());
    LinkedBlockingQueue<CameraDevice> opened = new LinkedBlockingQueue<>();

    say("liste " + Arrays.toString(cameras.getCameraIdList()) + ", android.hardware.camera "
        + Reflect.call(packages, "hasSystemFeature", "android.hardware.camera") + ", .any "
        + Reflect.call(packages, "hasSystemFeature", "android.hardware.camera.any") + ", .front "
        + Reflect.call(packages, "hasSystemFeature", "android.hardware.camera.front") + ", .flash "
        + Reflect.call(packages, "hasSystemFeature", "android.hardware.camera.flash"));
    say("caractéristiques de la caméra 7 : " + attempt(() -> cameras.getCameraCharacteristics("7")));
    CameraManager.TorchCallback torch = new CameraManager.TorchCallback() {
      @Override
      public void onTorchModeUnavailable(String cameraId) {
        events.add("lampe indisponible " + cameraId);
      }

      @Override
      public void onTorchModeChanged(String cameraId, boolean enabled) {
        events.add("lampe " + cameraId + " " + enabled);
      }
    };
    cameras.registerTorchCallback(torch, handler);
    if (cameras.getCameraIdList().length == 0) {
      say("ouverture : " + attempt(() -> cameras.openCamera("0", states(opened), handler)));
      ProcessLauncher.permissionFromProbe(pkg, CAMERA, true);
      say("ouverture permise : " + attempt(() -> cameras.openCamera("0", states(opened), handler)));
      say("lampe : " + attempt(() -> cameras.setTorchMode("0", true)) + ", prévenue " + !events.isEmpty());
      return;
    }
    describe(cameras);
    say("lampe : " + attempt(() -> cameras.setTorchMode("0", true)));

    CameraManager.AvailabilityCallback availability = new CameraManager.AvailabilityCallback() {
      @Override
      public void onCameraAvailable(String cameraId) {
        events.add("disponible " + cameraId);
      }

      @Override
      public void onCameraUnavailable(String cameraId) {
        events.add("prise " + cameraId);
      }
    };
    cameras.registerAvailabilityCallback(availability, handler);
    say("au départ : " + told());

    say("sans la permission : " + attempt(() -> cameras.openCamera("0", states(opened), handler)));
    ProcessLauncher.permissionFromProbe(pkg, CAMERA, true);
    say("avec la permission : " + attempt(() -> cameras.openCamera("0", states(opened), handler)));
    String[] both = {told(), told()};  // from two processes: in one order or the other
    Arrays.sort(both);
    say("prévenue : " + both[0] + ", " + both[1]);
    opened.take().close();
    both = new String[] {told(), told()};
    Arrays.sort(both);
    say("fermeture : " + both[0] + ", " + both[1]);

    // Behind the home screen, five seconds later: refused until it is back.
    ProbeTask.toBack();
    Object ops = Reflect.call(context, "getSystemService", "appops");
    long until = System.nanoTime() + 60_000_000_000L;
    while ((Integer) Reflect.call(ops, "unsafeCheckOpNoThrow", "android:camera", android.os.Process.myUid(), pkg) == 0
        && System.nanoTime() < until) {
      Thread.sleep(100);
    }
    say("derrière l'écran d'accueil : " + attempt(() -> cameras.openCamera("0", states(opened), handler)));
    say("prévenue : " + told());
    events.clear();
    cameras.unregisterAvailabilityCallback(availability);
    cameras.unregisterTorchCallback(torch);
  }
}
