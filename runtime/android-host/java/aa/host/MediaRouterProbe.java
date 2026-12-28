package aa.host;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.List;

/**
 * The audio routes as an application sees them (e2e process-media-router), run in the process of platform-demo once
 * its activity is in the foreground (ProcessLauncher --probe): MediaRouter and MediaRouter2 of the real framework over
 * the "media_router" service (MediaRouterService), with the answers of "audio" and "display" they need. The device has
 * one route, its speaker: it is the default one, selected by both, with the volume of the music stream; the display
 * manager knows no wireless display; another package's name is refused. AudioManager names the device a sound goes to,
 * and tells a listener of the players that start and stop. AudioRecord, without a microphone, stays
 * uninitialized. One line per check.
 */
public final class MediaRouterProbe {
  private MediaRouterProbe() {}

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
    System.out.println("routes : " + what + " : " + result);
  }

  private static Object call(Object target, String name, Object... args) throws Throwable {
    for (Method m : target.getClass().getMethods()) {
      if (!m.getName().equals(name) || m.getParameterCount() != args.length || m.isBridge()) continue;
      m.setAccessible(true);
      try {
        return m.invoke(target, args);
      } catch (InvocationTargetException e) {
        throw cause(e);
      }
    }
    throw new NoSuchMethodException(target.getClass().getName() + "." + name);
  }

  private static Object service(Object app, String name) throws Throwable {
    return app.getClass().getMethod("getSystemService", String.class).invoke(app, name);
  }

  /** What a listener of the players is told while a sound of 300 ms plays: the active ones, before and after. */
  private static final class Listener extends android.media.AudioManager.AudioPlaybackCallback {
    final java.util.concurrent.LinkedBlockingQueue<Integer> told = new java.util.concurrent.LinkedBlockingQueue<>();

    @Override
    public void onPlaybackConfigChanged(List<android.media.AudioPlaybackConfiguration> configs) {
      told.add(configs.size());
    }

    /** Waits until it is told of `count` active players. */
    boolean until(int count) throws InterruptedException {
      for (Integer n; (n = told.poll(20, java.util.concurrent.TimeUnit.SECONDS)) != null;) {
        if (n == count) return true;
      }
      return false;
    }
  }

  private static String playback(Object audio, Class<?> attributesType) throws Throwable {
    Object thread = Class.forName("android.os.HandlerThread").getConstructor(String.class).newInstance("sons");
    call(thread, "start");
    Class<?> handlerType = Class.forName("android.os.Handler");
    Object handler = handlerType.getConstructor(Class.forName("android.os.Looper")).newInstance(call(thread, "getLooper"));
    Listener listener = new Listener();
    Class<?> callbackType = Class.forName("android.media.AudioManager$AudioPlaybackCallback");
    audio.getClass().getMethod("registerAudioPlaybackCallback", callbackType, handlerType).invoke(audio, listener, handler);
    String before = call(audio, "isMusicActive") + " " + ((List<?>) call(audio, "getActivePlaybackConfigurations")).size();
    // STREAM_MUSIC, 48000 Hz, CHANNEL_OUT_MONO, ENCODING_PCM_16BIT, MODE_STATIC.
    short[] samples = new short[48000 * 3 / 10];
    Object track = Class.forName("android.media.AudioTrack")
        .getConstructor(int.class, int.class, int.class, int.class, int.class, int.class)
        .newInstance(3, 48000, 4, 2, samples.length * 2, 0);
    track.getClass().getMethod("write", short[].class, int.class, int.class).invoke(track, samples, 0, samples.length);
    call(track, "play");
    boolean started = listener.until(1);
    List<?> active = (List<?>) call(audio, "getActivePlaybackConfigurations");
    Object usage = call(call(active.get(0), "getAudioAttributes"), "getUsage");
    String during = call(audio, "isMusicActive") + " " + active.size() + ", usage " + usage;
    call(track, "stop");
    boolean stopped = listener.until(0);
    call(track, "release");
    audio.getClass().getMethod("unregisterAudioPlaybackCallback", callbackType).invoke(audio, listener);
    call(thread, "quit");
    // The stream ends with what the mixer still plays of the track (removeTrack_l, then stopOutput): soon after, not at once.
    for (int i = 0; i < 50 && (Boolean) call(audio, "isMusicActive"); i++) Thread.sleep(100);
    return "avant " + before + ", pendant " + during + ", après " + call(audio, "isMusicActive") + " "
        + ((List<?>) call(audio, "getActivePlaybackConfigurations")).size() + ", prévenue " + started + " " + stopped;
  }

  public static Object run(Object app) throws Exception {
    try {
      Object audio = service(app, "audio");
      check("volume", () -> "fixe " + call(audio, "isVolumeFixed") + ", A2DP " + call(audio, "isBluetoothA2dpOn"));
      check("sortie", () -> call(audio, "getProperty", "android.media.property.OUTPUT_SAMPLE_RATE") + " Hz, "
          + call(audio, "getProperty", "android.media.property.OUTPUT_FRAMES_PER_BUFFER") + " trames, casque "
          + call(audio, "isWiredHeadsetOn") + ", types " + call(audio, "getSupportedDeviceTypes", 2));
      Class<?> attributesType = Class.forName("android.media.AudioAttributes");
      Object builder = Class.forName("android.media.AudioAttributes$Builder").getConstructor().newInstance();
      call(builder, "setUsage", 1);
      Object attributes = call(builder, "build");
      check("appareils", () -> {
        List<?> devices = (List<?>) audio.getClass().getMethod("getAudioDevicesForAttributes", attributesType)
            .invoke(audio, attributes);
        List<?> communication = (List<?>) call(audio, "getAvailableCommunicationDevices");
        return devices.size() + " pour un média, type " + call(devices.get(0), "getType") + ", " + communication.size()
            + " pour un appel, sonnerie " + call(audio, "getRingerMode") + ", enregistrements "
            + ((List<?>) call(audio, "getActiveRecordingConfigurations")).size();
      });
      check("lecture", () -> playback(audio, attributesType));
      check("affichage sans fil", () -> {
        Object status = call(service(app, "display"), "getWifiDisplayStatus");
        return "état de la fonction " + call(status, "getFeatureState") + ", " + ((Object[]) call(status, "getDisplays")).length
            + " écran";
      });

      Object router = service(app, "media_router");
      Object[] first = new Object[1];
      check("MediaRouter", () -> {
        first[0] = call(router, "getDefaultRoute");
        return call(router, "getRouteCount") + " route, « " + call(first[0], "getName") + " », types "
            + call(first[0], "getSupportedTypes") + ", locale " + call(first[0], "getPlaybackType").equals(0) + ", volume "
            + call(first[0], "getVolume") + "/" + call(first[0], "getVolumeMax");
      });
      check("sélectionnée", () -> "" + (call(router, "getSelectedRoute", 1) == first[0]));

      Class<?> type = Class.forName("android.media.MediaRouter2");
      Object router2 = type.getMethod("getInstance", Class.forName("android.content.Context")).invoke(null, app);
      check("MediaRouter2", () -> {
        Object controller = call(router2, "getSystemController");
        List<?> selected = (List<?>) call(controller, "getSelectedRoutes");
        Object route = selected.get(0);
        return "session « " + call(controller, "getId") + " », " + selected.size() + " route, « " + call(route, "getName")
            + " », " + call(route, "getId") + ", système " + call(route, "isSystemRoute") + ", type " + call(route, "getType")
            + ", volume " + call(route, "getVolume") + "/" + call(route, "getVolumeMax") + ", " + call(route, "getFeatures");
      });
      check("paquet d'autrui", () -> {
        Object binder = Class.forName("android.os.ServiceManager").getMethod("getService", String.class).invoke(null, "media_router");
        Object s = Class.forName("android.media.IMediaRouterService$Stub")
            .getMethod("asInterface", Class.forName("android.os.IBinder")).invoke(null, binder);
        try {
          call(s, "getSystemRoutes", "android", false);
          return "accepté";
        } catch (SecurityException e) {
          return "refusé (" + e.getMessage() + ")";
        }
      });
      check("micro", () -> {
        Class<?> c = Class.forName("android.media.AudioRecord");
        Method size = c.getMethod("getMinBufferSize", int.class, int.class, int.class);
        // MIC, 48 kHz, CHANNEL_IN_MONO, ENCODING_PCM_16BIT; then a rate no input has.
        Object bytes = size.invoke(null, 48000, 16, 2);
        Object record = c.getConstructor(int.class, int.class, int.class, int.class, int.class).newInstance(1, 48000, 16, 2, bytes);
        String start;
        try {
          call(record, "startRecording");
          start = "accepté";
        } catch (IllegalStateException e) {
          start = "refusé";
        }
        Object read = c.getMethod("read", byte[].class, int.class, int.class).invoke(record, new byte[64], 0, 64);
        String line = "tampon " + bytes + ", " + size.invoke(null, 1000, 16, 2) + " sans format, état " + call(record, "getState")
            + ", démarrage " + start + ", lecture " + read;
        call(record, "release");
        return line;
      });
    } catch (Throwable t) {
      System.out.println("routes : échec " + cause(t));
    }
    ProcessLauncher.endFromProbe();
    return Boolean.FALSE;
  }
}
