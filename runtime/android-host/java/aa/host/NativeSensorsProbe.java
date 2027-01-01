package aa.host;

import android.content.Context;
import android.hardware.SensorManager;
import android.os.SystemClock;
import java.io.File;

/**
 * The sensors of native code (e2e process-native-sensors), run in the process of samples/native-sensors, which holds
 * HIGH_SAMPLING_RATE_SENSORS: what Java sees of their delay, then the application is sent behind the home screen when it
 * is ready and comes back when it has heard nothing for a while. What it reads is in its own log.
 */
public final class NativeSensorsProbe {
  private NativeSensorsProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        say("échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void say(String line) {
    System.out.println("capteurs natifs : " + line);
  }

  private static boolean await(Context context, String name) throws InterruptedException {
    File file = new File((File) Reflect.call(context, "getFilesDir"), name);
    long end = SystemClock.elapsedRealtime() + 90000;
    while (!file.exists() && SystemClock.elapsedRealtime() < end) Thread.sleep(20);
    return file.exists();
  }

  private static void check(Context context) throws Exception {
    SensorManager manager = (SensorManager) Reflect.call(context, "getSystemService", "sensor");
    say("avec la permission : " + manager.getDefaultSensor(1).getMinDelay() + " µs");
    say("prête " + await(context, "pret"));
    ProbeTask.toBack();
    say("silence " + await(context, "silence"));
    ProbeTask.toFront(context);
    say("finie " + await(context, "fini"));
    Thread.sleep(200);  // the last lines of the application's log
  }
}
