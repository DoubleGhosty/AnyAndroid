package aa.host;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.media.MediaRouter2;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Proxy;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * The volumes as an application changes them (e2e process-volume, then process-volume-restart on the same device), run in
 * the process of platform-demo once its activity is in the foreground (ProcessLauncher --probe): AudioManager,
 * MediaSessionManager and MediaRouter2 of the real framework over "audio" (StreamVolumes, AudioModes), and an AudioTrack
 * whose samples are all 16384. What is heard is read in the mix this process renders, after the volumes: the loudest
 * sample of 100 ms. What an application may not do is refused as on a device. One line per check.
 */
public final class VolumeProbe {
  private static final int MUSIC = 3, ALARM = 4, RING = 2, VOICE_CALL = 0;

  private VolumeProbe() {}

  /** The loudest sample this process has mixed since the last call. */
  private static native int takeMixPeak();

  private interface Check {
    String run() throws Throwable;
  }

  private static Throwable cause(Throwable t) {
    while (t instanceof InvocationTargetException && t.getCause() != null) t = t.getCause();
    return t;
  }

  private static void check(String what, Check c) {
    String result;
    try {
      result = c.run();
    } catch (Throwable t) {
      Throwable e = cause(t);
      result = "échec : " + e.getClass().getName() + (e.getMessage() == null ? "" : " (" + e.getMessage() + ")");
    }
    System.out.println("volume : " + what + " : " + result);
  }

  private static String refused(Check c) throws Throwable {
    try {
      return "accepté " + c.run();
    } catch (Throwable t) {
      Throwable e = cause(t);
      if (!(e instanceof SecurityException) && !(e instanceof IllegalArgumentException)) throw e;
      return "refusé (" + e.getMessage() + ")";
    }
  }

  /** What the receiver was told, in order. */
  private static final LinkedBlockingQueue<String> told = new LinkedBlockingQueue<>();

  /** The next broadcast that begins with `prefix`; those before it are left out. */
  private static String next(String prefix) throws InterruptedException {
    for (String e; (e = told.poll(20, TimeUnit.SECONDS)) != null;) {
      if (e.startsWith(prefix)) return e;
    }
    return "(rien : " + prefix + ")";
  }

  private static int extra(Intent intent, String name) {
    return (Integer) Reflect.call(intent, "getIntExtra", "android.media." + name, -1);
  }

  private static Object audio;

  private static int volume(int stream) {
    return (Integer) Reflect.call(audio, "getStreamVolume", stream);
  }

  private static void set(int stream, int index) {
    Reflect.call(audio, "setStreamVolume", stream, index, 0);
  }

  /** The mix once the change is heard: three times the same loudest sample over 50 ms, whatever the machine is doing. */
  private static int heard() throws InterruptedException {
    Thread.sleep(50);
    takeMixPeak();
    int last = -1;
    for (int same = 0, tries = 0; same < 2 && tries < 400; tries++) {
      Thread.sleep(50);
      int peak = takeMixPeak();
      if (peak == -1) continue;  // nothing mixed meanwhile
      same = peak == last ? same + 1 : 0;
      last = peak;
    }
    return last;
  }

  /** A sound of that stream that goes on: 100 ms at 48 kHz, mono, 16 bits, repeated; once it is heard. */
  private static Object sound(int stream) throws InterruptedException {
    short[] samples = new short[4800];
    java.util.Arrays.fill(samples, (short) 16384);
    Object track = Reflect.newInstance(Reflect.type("android.media.AudioTrack"), stream, 48000, 4, 2, samples.length * 2, 0);
    Reflect.call(track, "write", samples, 0, samples.length);
    Reflect.call(track, "setLoopPoints", 0, samples.length, -1);
    takeMixPeak();
    Reflect.call(track, "play");
    for (int i = 0; i < 1000 && takeMixPeak() <= 0; i++) Thread.sleep(20);
    return track;
  }

  private static void volumeKey(Object sessions, int code) {
    long now = (Long) Reflect.callStatic(Reflect.type("android.os.SystemClock"), "uptimeMillis");
    for (int action = 0; action <= 1; action++) {
      Object event = Reflect.newInstance(Reflect.type("android.view.KeyEvent"), now, now, action, code, 0);
      // USE_DEFAULT_STREAM_TYPE.
      Reflect.call(sessions, "dispatchVolumeKeyEvent", event, Integer.MIN_VALUE, false);
    }
  }

  public static Object run(Object app) throws Exception {
    // On a thread of its own: MediaRouter2 is told of its routes on the main one.
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        System.out.println("volume : échec " + cause(t));
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void check(Context context) throws Throwable {
    audio = Reflect.call(context, "getSystemService", "audio");
    Object thread = Reflect.newInstance(Reflect.type("android.os.HandlerThread"), "volume");
    Reflect.call(thread, "start");
    Object handler = Reflect.newInstance(Reflect.type("android.os.Handler"), Reflect.call(thread, "getLooper"));

    // The device of process-volume, started again: what it left.
    boolean again = volume(ALARM) == 3;
    System.out.println("volume : " + (again ? "redémarrage" : "premier démarrage") + " : musique " + volume(MUSIC) + "/"
        + Reflect.call(audio, "getStreamMaxVolume", MUSIC) + ", alarme " + volume(ALARM) + ", sonnerie " + volume(RING)
        + ", appel " + volume(VOICE_CALL) + "/" + Reflect.call(audio, "getStreamMaxVolume", VOICE_CALL) + ", mode de sonnerie "
        + Reflect.call(audio, "getRingerMode"));
    if (again) {
      check("entendu", () -> {
        Object track = sound(MUSIC);
        String line = "" + heard();
        Reflect.call(track, "release");
        return line;
      });
      Reflect.call(thread, "quit");
      return;
    }

    Object filter = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), "android.media.VOLUME_CHANGED_ACTION");
    Reflect.call(filter, "addAction", "android.media.STREAM_MUTE_CHANGED_ACTION");
    Reflect.call(filter, "addAction", "android.media.RINGER_MODE_CHANGED");
    Reflect.call(context, "registerReceiver", new BroadcastReceiver() {
      @Override
      public void onReceive(Context c, Intent intent) {
        int stream = extra(intent, "EXTRA_VOLUME_STREAM_TYPE");
        switch (intent.getAction()) {
          case "android.media.VOLUME_CHANGED_ACTION":
            told.add("volume " + stream + " " + extra(intent, "EXTRA_PREV_VOLUME_STREAM_VALUE") + "->"
                + extra(intent, "EXTRA_VOLUME_STREAM_VALUE"));
            break;
          case "android.media.STREAM_MUTE_CHANGED_ACTION":
            told.add("muet " + stream + " " + Reflect.call(intent, "getBooleanExtra", "android.media.EXTRA_STREAM_VOLUME_MUTED", false));
            break;
          default:
            told.add("sonnerie " + extra(intent, "EXTRA_RINGER_MODE"));
        }
      }
    }, filter, null, handler, 2);  // RECEIVER_EXPORTED
    check("diffusion conservée", () -> next("sonnerie"));

    Object track = sound(MUSIC);
    check("entendu", () -> {
      StringBuilder line = new StringBuilder();
      for (int index : new int[] {15, 10, 5, 1, 0, 15}) {
        set(MUSIC, index);
        line.append(line.length() == 0 ? "" : ", ").append(volume(MUSIC)).append(" -> ").append(heard());
      }
      return line.toString();
    });
    // A volume of 0 mutes the stream before it is told, and the next one unmutes it after (updateVolumeGroupIndex).
    check("prévenu", () -> {
      StringBuilder line = new StringBuilder();
      for (String e = ""; !e.startsWith("muet 3 false") && !e.startsWith("(");) {
        e = next("");
        if (e.contains(" 3 ") || e.startsWith("(")) line.append(line.length() == 0 ? "" : ", ").append(e);
      }
      return line.toString();
    });
    check("un autre flux", () -> {
      set(ALARM, 3);
      return "alarme " + volume(ALARM) + ", au moins " + Reflect.call(audio, "getStreamMinVolume", ALARM) + ", musique toujours " + heard();
    });
    check("pas à pas", () -> {
      Reflect.call(audio, "adjustStreamVolume", MUSIC, -1, 0);
      int lower = volume(MUSIC);
      Reflect.call(audio, "adjustStreamVolume", MUSIC, -100, 0);
      String muted = Reflect.call(audio, "isStreamMute", MUSIC) + " " + volume(MUSIC) + " -> " + heard();
      Reflect.call(audio, "adjustStreamVolume", MUSIC, 101, 0);
      return lower + ", muet " + muted + ", rendu " + volume(MUSIC) + " -> " + heard();
    });
    check("appel sans son", () -> {
      set(VOICE_CALL, 0);
      return "ignoré, " + volume(VOICE_CALL);
    });
    check("flux inconnu", () -> refused(() -> {
      set(42, 1);
      return "";
    }));
    check("groupes", () -> refused(() -> "" + ((List<?>) Reflect.callStatic(Reflect.type("android.media.AudioManager"), "getAudioVolumeGroups")).size()));

    Object sessions = Reflect.call(context, "getSystemService", "media_session");
    check("touches", () -> {
      told.clear();
      volumeKey(sessions, 25);  // KEYCODE_VOLUME_DOWN
      String down = next("volume 3");
      volumeKey(sessions, 24);
      String up = next("volume 3");
      volumeKey(sessions, 164);  // KEYCODE_VOLUME_MUTE
      String mute = next("muet 3");
      volumeKey(sessions, 164);
      return down + ", " + up + ", " + mute + ", " + next("muet 3");
    });
    Object session = Reflect.newInstance(Reflect.type("android.media.session.MediaSession"), context, "sonde");
    Object controller = Reflect.newInstance(Reflect.type("android.media.session.MediaController"), context,
        Reflect.call(session, "getSessionToken"));
    check("session", () -> {
      told.clear();
      Reflect.call(controller, "adjustVolume", -1, 0);
      String step = next("volume 3");
      Reflect.call(controller, "setVolumeTo", 8, 0);
      String line = step + ", " + next("volume 3") + ", lu " + Reflect.call(Reflect.call(controller, "getPlaybackInfo"), "getCurrentVolume");
      Reflect.call(session, "release");
      return line;
    });
    check("route", () -> {
      Object router = Reflect.type("android.media.MediaRouter2").getMethod("getInstance", Context.class).invoke(null, context);
      // A router is told of the changes of its routes once it has a callback.
      Object callback = new MediaRouter2.RouteCallback() {};
      Object nothing = Reflect.call(Reflect.newInstance(Reflect.type("android.media.RouteDiscoveryPreference$Builder"),
          new java.util.ArrayList<String>(), false), "build");
      java.util.concurrent.Executor direct = Runnable::run;
      Reflect.call(router, "registerRouteCallback", direct, callback, nothing);
      Object route = ((List<?>) Reflect.call(Reflect.call(router, "getSystemController"), "getSelectedRoutes")).get(0);
      int before = (Integer) Reflect.call(route, "getVolume");
      set(MUSIC, 6);
      next("volume 3 8->6");
      Object now = before;
      for (int i = 0; i < 200 && !now.equals(6); i++) {
        Thread.sleep(20);
        route = ((List<?>) Reflect.call(Reflect.call(router, "getSystemController"), "getSelectedRoutes")).get(0);
        now = Reflect.call(route, "getVolume");
      }
      Reflect.call(router, "unregisterRouteCallback", callback);
      return before + ", puis " + now;
    });

    check("mode", () -> {
      LinkedBlockingQueue<Integer> modes = new LinkedBlockingQueue<>();
      Class<?> type = Reflect.type("android.media.AudioManager$OnModeChangedListener");
      Object listener = Proxy.newProxyInstance(VolumeProbe.class.getClassLoader(), new Class<?>[] {type}, (p, m, a) -> {
        if (m.getName().equals("onModeChanged")) modes.add((Integer) a[0]);
        return m.getName().equals("hashCode") ? (Object) 1 : m.getName().equals("equals") ? (Object) (p == a[0]) : null;
      });
      java.util.concurrent.Executor direct = Runnable::run;
      Reflect.call(audio, "addOnModeChangedListener", direct, listener);
      Reflect.call(audio, "setMode", 2);  // MODE_IN_CALL, for the telephone alone
      String line = "appel ignoré " + Reflect.call(audio, "getMode");
      Reflect.call(audio, "setMode", 3);
      line += ", communication " + Reflect.call(audio, "getMode") + " " + modes.poll(20, TimeUnit.SECONDS);
      Reflect.call(audio, "setSpeakerphoneOn", true);
      line += ", haut-parleur " + Reflect.call(audio, "isSpeakerphoneOn");
      Reflect.call(audio, "setMode", 0);
      line += ", normal " + Reflect.call(audio, "getMode") + " " + modes.poll(20, TimeUnit.SECONDS);
      Reflect.call(audio, "setSpeakerphoneOn", false);
      return line + ", haut-parleur " + Reflect.call(audio, "isSpeakerphoneOn") + ", oreillette Bluetooth "
          + Reflect.call(audio, "isBluetoothScoOn");
    });

    Reflect.call(track, "release");
    Object ring = sound(RING);
    check("sonnerie", () -> {
      String line = volume(RING) + " -> " + heard();
      line += ", silence " + refused(() -> {
        Reflect.call(audio, "setRingerMode", 0);
        return "";
      });
      // Without a vibrator, vibrating is silence, which this mode does not ask the access for.
      told.clear();
      Reflect.call(audio, "setRingerMode", 1);
      line += ", vibreur " + Reflect.call(audio, "getRingerMode") + " " + next("sonnerie") + ", " + volume(RING) + " -> " + heard();
      return line + ", retour " + refused(() -> {
        Reflect.call(audio, "setRingerMode", 2);
        return "";
      });
    });
    Reflect.call(ring, "release");
    Reflect.call(thread, "quit");
    Thread.sleep(1500);  // AudioService saves the volumes half a second after a change
  }
}
