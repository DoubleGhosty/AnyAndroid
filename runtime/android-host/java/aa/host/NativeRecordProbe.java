package aa.host;

import android.content.Context;
import java.util.List;

/**
 * The microphone of native code (e2e process-native-record), run in the process of samples/native-record once its
 * activity is in the foreground (ProcessLauncher --probe): it grants the permission the application waits for, tells the
 * recordings AudioManager shows meanwhile, then sends the application behind the home screen during the last one and
 * tells when it is silenced. What the application hears is in its own log.
 */
public final class NativeRecordProbe {
  private NativeRecordProbe() {}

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
    System.out.println("micro natif : " + line);
  }

  /** The one recording there is; null: none. */
  private static Object active(Object audio) {
    List<?> all = (List<?>) Reflect.call(audio, "getActiveRecordingConfigurations");
    if (all.size() > 1) say("plusieurs enregistrements : " + all.size());
    return all.isEmpty() ? null : all.get(0);
  }

  private static String describe(Object c) {
    Object format = Reflect.call(c, "getClientFormat");
    return "source " + Reflect.call(c, "getClientAudioSource") + ", " + Reflect.call(format, "getSampleRate") + " Hz, voies "
        + Reflect.call(format, "getChannelMask") + ", codage " + Reflect.call(format, "getEncoding") + ", micro "
        + Reflect.call(Reflect.call(c, "getAudioDevice"), "getType") + ", session " + ((Integer) Reflect.call(c, "getClientAudioSessionId") > 0);
  }

  private static void check(Context context) throws Throwable {
    Object audio = Reflect.call(context, "getSystemService", "audio");
    say("avant la permission : " + (active(audio) == null ? "aucun enregistrement" : "un enregistrement"));
    // The application has tried without it, by both ways.
    java.io.File refused = new java.io.File((java.io.File) Reflect.call(context, "getFilesDir"), "refus");
    long patience = android.os.SystemClock.elapsedRealtime() + 60000;
    while (!refused.exists() && android.os.SystemClock.elapsedRealtime() < patience) Thread.sleep(10);
    ProcessLauncher.permissionFromProbe((String) Reflect.call(context, "getPackageName"), "android.permission.RECORD_AUDIO", true);
    String last = "";
    long end = android.os.SystemClock.elapsedRealtime() + 30000;
    for (int seen = 0; seen < 3 && android.os.SystemClock.elapsedRealtime() < end; Thread.sleep(20)) {
      Object c = active(audio);
      String now = c == null ? last : describe(c);
      if (now.equals(last)) continue;
      last = now;
      seen++;
      say(now);
    }
    Thread.sleep(500);
    ProbeTask.toBack();
    boolean silenced = false;
    Object c;
    while ((c = active(audio)) != null && android.os.SystemClock.elapsedRealtime() < end) {
      if (!silenced && (Boolean) Reflect.call(c, "isClientSilenced")) {
        silenced = true;
        say("en arrière-plan : rendu muet");
      }
      Thread.sleep(20);
    }
    say(c == null ? "terminé" : "enregistre encore");
    Thread.sleep(200);  // the last lines of the application's log
  }
}
