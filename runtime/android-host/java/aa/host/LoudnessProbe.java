package aa.host;

import android.content.Context;
import android.media.MediaCodec;
import android.media.MediaFormat;
import java.io.ByteArrayOutputStream;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Proxy;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * What an application asks of the spatializer and of the loudness of its decoders (e2e process-loudness), run in the
 * process of platform-demo (ProcessLauncher --probe): Spatializer and LoudnessCodecController of the real framework over
 * "audio". There is no spatializer, and the parameters are those of the built-in speaker of a phone. One line per check.
 */
public final class LoudnessProbe {
  private static final java.util.concurrent.Executor DIRECT = Runnable::run;

  private LoudnessProbe() {}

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
      result = "échec : " + cause(t);
    }
    System.out.println("sonie : " + what + " : " + result);
  }

  private static String refused(Check c) throws Throwable {
    try {
      return "accepté " + c.run();
    } catch (Throwable t) {
      Throwable e = cause(t);
      if (!(e instanceof SecurityException) && !(e instanceof IllegalArgumentException)) throw e;
      // The hash of the codec, in the message, changes at each run.
      return "refusé (" + e.getClass().getSimpleName() + ", " + e.getMessage().replaceAll("@[0-9a-f]+", "") + ")";
    }
  }

  private static final String[] KEYS = {"aac-target-ref-level", "aac-drc-heavy-compression", "aac-drc-effect-type"};

  private static String parameters(Object bundle) {
    StringBuilder out = new StringBuilder();
    for (String key : KEYS) {
      if (!(Boolean) Reflect.call(bundle, "containsKey", key)) continue;
      out.append(out.length() == 0 ? "" : ", ").append(key).append(' ').append(Reflect.call(bundle, "getInt", key));
    }
    return out.length() == 0 ? "aucun" : out.toString();
  }

  private static Object listener(String type, java.util.function.BiFunction<String, Object[], Object> told) throws Exception {
    return Proxy.newProxyInstance(LoudnessProbe.class.getClassLoader(), new Class<?>[] {Class.forName(type)}, (p, m, a) -> {
      switch (m.getName()) {
        case "hashCode":
          return 1;
        case "equals":
          return p == a[0];
        case "toString":
          return type;
        default:
          return told.apply(m.getName(), a);
      }
    });
  }

  private static MediaCodec decoder() throws Exception {
    ByteArrayOutputStream config = new ByteArrayOutputStream();
    MediaCodecProbe.adtsFrames(MediaCodecProbe.sample(MediaCodecProbe.AAC), config);
    MediaCodec codec = MediaCodec.createDecoderByType("audio/mp4a-latm");
    codec.configure(MediaCodecProbe.aacFormat(config.toByteArray()), null, null, 0);
    codec.start();
    return codec;
  }

  public static Object run(Object app) throws Exception {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        System.out.println("sonie : échec " + cause(t));
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void check(Context context) throws Throwable {
    Object audio = Reflect.call(context, "getSystemService", "audio");
    Object spatializer = Reflect.call(audio, "getSpatializer");
    check("spatialiseur", () -> "niveau " + Reflect.call(spatializer, "getImmersiveAudioLevel") + ", disponible "
        + Reflect.call(spatializer, "isAvailable") + ", activé " + Reflect.call(spatializer, "isEnabled") + ", suivi de la tête "
        + Reflect.call(spatializer, "isHeadTrackerAvailable") + ", canaux " + Reflect.call(spatializer, "getSpatializedChannelMasks"));
    check("5.1 spatialisé", () -> {
      Object attributes = Reflect.newInstance(Reflect.type("android.media.AudioAttributes$Builder"));
      Reflect.call(attributes, "setUsage", 1);
      Object format = Reflect.newInstance(Reflect.type("android.media.AudioFormat$Builder"));
      Reflect.call(format, "setEncoding", 2);
      Reflect.call(format, "setChannelMask", 0xfc);
      return "" + Reflect.call(spatializer, "canBeSpatialized", Reflect.call(attributes, "build"), Reflect.call(format, "build"));
    });
    check("écouteur du spatialiseur", () -> {
      Object l = listener("android.media.Spatializer$OnSpatializerStateChangedListener", (m, a) -> null);
      Reflect.call(spatializer, "addOnSpatializerStateChangedListener", DIRECT, l);
      Reflect.call(spatializer, "removeOnSpatializerStateChangedListener", l);
      return "ajouté, retiré, retiré encore : " + refused(() -> {
        Reflect.call(spatializer, "removeOnSpatializerStateChangedListener", l);
        return "";
      });
    });
    check("spatialiseur d'un appareil", () -> refused(() -> {
      Object speaker = Reflect.newInstance(Reflect.type("android.media.AudioDeviceAttributes"), 2, "");
      return "" + Reflect.call(spatializer, "isAvailableForDevice", speaker);
    }));

    MediaCodec codec;
    try {
      codec = decoder();
    } catch (Exception e) {
      System.out.println("[SKIP] sans décodeur AAC : " + e);
      return;
    }
    int session = (Integer) Reflect.call(audio, "generateAudioSessionId");
    LinkedBlockingQueue<String> told = new LinkedBlockingQueue<>();
    Object updates = listener("android.media.LoudnessCodecController$OnLoudnessCodecUpdateListener", (m, a) -> {
      told.add((a[0] == codec ? "" : "autre décodeur ") + parameters(a[1]));
      return a[1];
    });
    Class<?> type = Reflect.type("android.media.LoudnessCodecController");
    Object controller = Reflect.callStatic(type, "create", session, DIRECT, updates);
    check("décodeur ajouté", () -> Reflect.call(controller, "addMediaCodec", codec) + ", " + told.poll(20, TimeUnit.SECONDS));
    check("décodeur ajouté deux fois", () -> refused(() -> "" + Reflect.call(controller, "addMediaCodec", codec)));
    check("lecture de la session", () -> {
      Object track = Reflect.newInstance(Reflect.type("android.media.AudioTrack"), 3, 48000, 4, 2, 9600, 1, session);
      Reflect.call(track, "play");
      String line = told.poll(20, TimeUnit.SECONDS);
      Reflect.call(track, "release");
      return line;
    });
    check("paramètres", () -> parameters(Reflect.call(controller, "getLoudnessCodecParams", codec)));
    check("décodeur retiré", () -> {
      Reflect.call(controller, "removeMediaCodec", codec);
      return "puis " + refused(() -> parameters(Reflect.call(controller, "getLoudnessCodecParams", codec)));
    });
    check("mises à jour arrêtées", () -> {
      Reflect.call(controller, "close");
      Reflect.call(controller, "addMediaCodec", codec);
      return "ajout sans suite " + told.poll(1, TimeUnit.SECONDS);
    });
    codec.release();
  }
}
