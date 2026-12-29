package aa.host;

import android.content.Context;

/**
 * The camera of native code (e2e process-native-camera), run in the process of samples/native-camera once its activity is in
 * the foreground (ProcessLauncher --probe): it grants the permission once the application was refused. What the application
 * does with it is in its own log, and in its window.
 */
public final class NativeCameraProbe {
  private NativeCameraProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        Context context = (Context) app;
        java.io.File refused = new java.io.File((java.io.File) Reflect.call(context, "getFilesDir"), "refus");
        long patience = android.os.SystemClock.elapsedRealtime() + 60000;
        while (!refused.exists() && android.os.SystemClock.elapsedRealtime() < patience) Thread.sleep(10);
        ProcessLauncher.permissionFromProbe((String) Reflect.call(context, "getPackageName"), CameraProbe.CAMERA, true);
        CameraProbe.say("permission donnée");
      } catch (Throwable t) {
        System.out.println("caméra : échec " + t);
        ProcessLauncher.endFromProbe();
      }
    }, "sonde").start();
    return Boolean.FALSE;
  }
}
