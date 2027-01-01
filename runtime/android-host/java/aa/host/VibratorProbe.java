package aa.host;

import android.content.Context;

/**
 * Vibrator and VibratorManager on a device without a vibrator (e2e process-vibrator, and process-vibrator-refused in an
 * application without the permission VIBRATE): none is there, and to vibrate has no effect.
 */
public final class VibratorProbe {
  private VibratorProbe() {}

  public static Object run(Object app) throws Exception {
    Context context = (Context) app;
    Object vibrator = Reflect.call(context, "getSystemService", "vibrator");
    Object manager = Reflect.call(context, "getSystemService", "vibrator_manager");
    say("services : " + (vibrator != null) + " " + (manager != null) + ", "
        + (android.os.ServiceManager.getService("vibrator_manager") != null));
    say("hasVibrator " + Reflect.call(vibrator, "hasVibrator") + ", amplitude " + Reflect.call(vibrator, "hasAmplitudeControl")
        + ", vibreurs " + ((int[]) Reflect.call(manager, "getVibratorIds")).length + ", par défaut "
        + Reflect.call(Reflect.call(manager, "getDefaultVibrator"), "hasVibrator"));
    Class<?> effects = Reflect.type("android.os.VibrationEffect");
    Object effect = Reflect.callStatic(effects, "createOneShot", 200L, -1);
    Object wave = Reflect.callStatic(effects, "createWaveform", new long[] {0, 100, 50, 100}, 0);
    Object click = Reflect.callStatic(effects, "createPredefined", 0);
    Object both = Reflect.callStatic(Reflect.type("android.os.CombinedVibration"), "createParallel", effect);
    say("vibrate : " + attempt(() -> Reflect.call(vibrator, "vibrate", effect)) + ", "
        + attempt(() -> Reflect.call(vibrator, "vibrate", wave)) + ", " + attempt(() -> Reflect.call(vibrator, "vibrate", click))
        + ", en millisecondes " + attempt(() -> Reflect.call(vibrator, "vibrate", 200L)) + ", ensemble "
        + attempt(() -> Reflect.call(manager, "vibrate", both)));
    say("cancel : " + attempt(() -> Reflect.call(vibrator, "cancel")) + ", " + attempt(() -> Reflect.call(manager, "cancel")));
    say("retour haptique : " + attempt(() -> Reflect.call(manager, "performHapticFeedback", 0, 18, "sonde", 0, 0)));
    say("isVibrating : " + attempt(() -> say("  " + Reflect.call(vibrator, "isVibrating"))));
    return null;
  }

  private static void say(String line) {
    System.out.println("vibreur : " + line);
  }

  private static String attempt(Runnable call) {
    try {
      call.run();
      return "accepté";
    } catch (RuntimeException e) {
      return e.getClass().getSimpleName() + " « " + String.valueOf(e.getMessage()).replaceAll("[0-9]{5,}", "N") + " »";
    }
  }
}
