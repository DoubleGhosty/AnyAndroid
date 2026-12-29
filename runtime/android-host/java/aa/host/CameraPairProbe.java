package aa.host;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.hardware.camera2.CameraManager;
import android.os.Handler;
import java.io.File;
import java.util.Collections;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * One camera for two applications (e2e process-camera-two-apps), in the process of installer-demo once its activity is in the
 * foreground (ProcessLauncher --probe): it installs camera-demo (/sdcard/install-me.apk), opens the camera, then starts the
 * other one, which takes it; it may not have it back from behind; the other's process is killed, camera open, and the camera
 * is free again.
 */
public final class CameraPairProbe {
  private CameraPairProbe() {}

  private static final String OTHER = "com.anyandroid.samples.camera";

  public static Object run(Object app) {
    return CameraLossProbe.start(() -> check((Context) app));
  }

  private static void check(Context context) throws Exception {
    Handler handler = CameraLossProbe.handler();
    String pkg = (String) Reflect.call(context, "getPackageName");
    CountDownLatch installed = new CountDownLatch(1);
    BroadcastReceiver receiver = new BroadcastReceiver() {
      @Override
      public void onReceive(Context c, Intent intent) {
        System.out.println("installation : statut " + Reflect.call(intent, "getIntExtra", "android.content.pm.extra.STATUS", -100));
        installed.countDown();
      }
    };
    Class.forName("android.content.Context").getMethod("registerReceiver", BroadcastReceiver.class,
        Class.forName("android.content.IntentFilter"), String.class, Handler.class, int.class)
        .invoke(context, receiver, Reflect.newInstance(Class.forName("android.content.IntentFilter"), InstallProbe.ACTION), null,
            handler, 4 /* RECEIVER_NOT_EXPORTED */);
    InstallProbe.install(context, Collections.singletonList(new File("/sdcard/install-me.apk")), null);
    if (!installed.await(120, TimeUnit.SECONDS)) throw new IllegalStateException("pas installée");
    ProcessLauncher.permissionFromProbe(pkg, CameraProbe.CAMERA, true);
    ProcessLauncher.permissionFromProbe(OTHER, CameraProbe.CAMERA, true);

    CameraLossProbe.Preview mine = new CameraLossProbe.Preview();
    mine.start(context, handler);
    CameraProbe.say("la première : " + CameraLossProbe.lost() + ", image " + mine.image());

    Intent launch = (Intent) Reflect.call(Reflect.call(context, "getPackageManager"), "getLaunchIntentForPackage", OTHER);
    Reflect.call(launch, "addFlags", 0x10000000 /* FLAG_ACTIVITY_NEW_TASK */);
    Reflect.call(context, "startActivity", launch);
    CameraProbe.say("la seconde vient devant : " + CameraLossProbe.lost());
    mine.close();
    CameraProbe.say("la première : " + CameraLossProbe.lost());

    CameraManager cameras = (CameraManager) Reflect.call(context, "getSystemService", "camera");
    LinkedBlockingQueue<String> states = new LinkedBlockingQueue<>();
    cameras.registerAvailabilityCallback(new CameraManager.AvailabilityCallback() {
      @Override
      public void onCameraAvailable(String cameraId) {
        states.add("disponible");
      }

      @Override
      public void onCameraUnavailable(String cameraId) {
        states.add("prise");
      }
    }, handler);
    String state = states.poll(60, TimeUnit.SECONDS);
    while ("disponible".equals(state)) state = states.poll(60, TimeUnit.SECONDS);
    CameraProbe.say("la caméra : " + state);
    // Refused as less important, or as behind once five seconds have passed: no matter which.
    String refusal = CameraProbe.attempt(
        () -> cameras.openCamera("0", CameraProbe.states(new LinkedBlockingQueue<>()), handler));
    CameraProbe.say("de derrière : " + (refusal.equals("accepté") ? refusal : "refusée") + ", " + CameraLossProbe.lost()
        .replaceAll("erreur [13]", "erreur"));

    Intent end = new Intent();
    Reflect.call(end, "setClassName", OTHER, OTHER + ".EndReceiver");
    Reflect.call(context, "sendBroadcast", end);
    CameraProbe.say("la seconde est tuée, la caméra : " + states.poll(60, TimeUnit.SECONDS));
    CameraProbe.events.clear();
    ProbeTask.toFront(context);
    CameraLossProbe.Preview again = new CameraLossProbe.Preview();
    long until = System.nanoTime() + 60_000_000_000L;
    while (true) {  // until it is in front again
      try {
        again.start(context, handler);
        break;
      } catch (android.hardware.camera2.CameraAccessException e) {
        CameraProbe.events.clear();
        if (System.nanoTime() > until) throw e;
      }
    }
    CameraProbe.say("la première, revenue : " + CameraLossProbe.lost() + ", image " + again.image());
    again.close();
  }
}
