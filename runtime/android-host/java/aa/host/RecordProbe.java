package aa.host;

import android.content.Context;
import android.content.Intent;
import java.lang.reflect.Proxy;
import java.util.List;

/**
 * The microphone (e2e process-record), run in the process of platform-demo once its activity is in the foreground
 * (ProcessLauncher --probe): AudioRecord and AudioManager of the real framework. The device's microphone is a sine of
 * 1000 Hz at half scale (AA_HOST_MICROPHONE): what is recorded is measured, its frequency by the zeros it crosses and its
 * peak. Without the permission no recorder; muted, or five seconds after the application has left the screen, silence;
 * with a foreground service of type microphone, the sound goes on.
 */
public final class RecordProbe {
  private static final int RATE = 16000;
  /** AudioFormat.CHANNEL_IN_MONO, CHANNEL_IN_STEREO, ENCODING_PCM_16BIT, ENCODING_PCM_FLOAT, ENCODING_PCM_24BIT_PACKED. */
  private static final int MONO = 16, STEREO = 12, PCM16 = 2, FLOAT = 4, PCM24 = 21;
  /** MediaRecorder.AudioSource. */
  private static final int MIC = 1, VOICE_CALL = 4;

  private RecordProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        System.out.println("micro : échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void say(String line) {
    System.out.println("micro : " + line);
  }

  private static Object recorder(int source, int rate, int channels, int encoding, int bytes) {
    return Reflect.newInstance(Reflect.type("android.media.AudioRecord"), source, rate, channels, encoding, bytes);
  }

  /** What `samples` hold, one channel: its frequency, its peak out of 32768. */
  private static String sound(short[] samples, int n, int rate) {
    int peak = 0, first = -1, last = -1, crossings = 0;
    for (int i = 0; i < n; i++) {
      peak = Math.max(peak, Math.abs(samples[i]));
      if (i > 0 && samples[i - 1] < 0 && samples[i] >= 0) {
        if (first < 0) first = i;
        last = i;
        crossings++;
      }
    }
    if (peak == 0) return "silence";
    long hertz = crossings < 2 ? 0 : Math.round((double) (crossings - 1) * rate / (last - first));
    return (Math.abs(hertz - 1000) <= 3 ? "1000 Hz" : hertz + " Hz") + ", crête "
        + (Math.abs(peak - 16384) <= 200 ? "à mi-échelle" : String.valueOf(peak));
  }

  /** The next 100 ms, after 200 that may still be of what was before. */
  private static String now(Object r) {
    short[] block = new short[RATE / 10];
    int n = 0;
    for (int i = 0; i < 3; i++) n = (Integer) Reflect.call(r, "read", block, 0, block.length);
    return n < block.length ? "lu " + n : sound(block, n, RATE);
  }

  /** Reads until the sound is (or is no longer) silence, twelve seconds at most; how long it took. */
  private static long until(Object r, boolean silence) {
    long start = android.os.SystemClock.elapsedRealtime();
    while (now(r).equals("silence") != silence) {
      if (android.os.SystemClock.elapsedRealtime() - start > 12000) return -1;
    }
    return android.os.SystemClock.elapsedRealtime() - start;
  }

  private static volatile String told = "rien";

  private static String active(List<?> configurations) {
    if (configurations.isEmpty()) return "aucun";
    Object c = configurations.get(0);
    Object format = Reflect.call(c, "getClientFormat");
    Object device = Reflect.call(c, "getAudioDevice");
    return configurations.size() + ", source " + Reflect.call(c, "getClientAudioSource") + ", " + Reflect.call(format, "getSampleRate")
        + " Hz, micro " + (device == null ? "?" : Reflect.call(device, "getType"))
        + ((Boolean) Reflect.call(c, "isClientSilenced") ? ", rendu muet" : "");
  }

  private static void check(Context context) throws Throwable {
    String pkg = (String) Reflect.call(context, "getPackageName");
    Object audio = Reflect.call(context, "getSystemService", "audio");
    Class<?> record = Reflect.type("android.media.AudioRecord");
    Object inputs = Reflect.call(audio, "getDevices", 1);
    Object device = java.lang.reflect.Array.get(inputs, 0);
    say("appareil : " + java.lang.reflect.Array.getLength(inputs) + " entrée, type " + Reflect.call(device, "getType")
        + ", déclaré " + Reflect.call(Reflect.call(context, "getPackageManager"), "hasSystemFeature", "android.hardware.microphone")
        + ", décrits " + ((List<?>) Reflect.call(audio, "getMicrophones")).size());
    int size = (Integer) Reflect.callStatic(record, "getMinBufferSize", RATE, MONO, PCM16);

    Object refused = recorder(MIC, RATE, MONO, PCM16, size);
    say("sans la permission : état " + Reflect.call(refused, "getState"));
    ProcessLauncher.permissionFromProbe(pkg, "android.permission.RECORD_AUDIO", true);
    Object call = recorder(VOICE_CALL, RATE, MONO, PCM16, size);
    say("un appel téléphonique : état " + Reflect.call(call, "getState"));

    Object callback = new Watcher();
    Object looper = Reflect.newInstance(Reflect.type("android.os.HandlerThread"), "sonde-micro");
    Reflect.call(looper, "start");
    Object handler = Reflect.newInstance(Reflect.type("android.os.Handler"), Reflect.call(looper, "getLooper"));
    Reflect.call(audio, "registerAudioRecordingCallback", callback, handler);

    Object r = recorder(MIC, RATE, MONO, PCM16, size);
    say("avec la permission : état " + Reflect.call(r, "getState") + ", session "
        + ((Integer) Reflect.call(r, "getAudioSessionId") > 0) + ", tampon de "
        + Reflect.call(r, "getBufferSizeInFrames") + " trames pour " + size + " octets");
    short[] block = new short[RATE / 10];
    say("arrêté : lu " + Reflect.call(r, "read", block, 0, block.length) + ", actifs "
        + active((List<?>) Reflect.call(audio, "getActiveRecordingConfigurations")));

    // Positions, told to this process's listener.
    int[] events = new int[2];
    Class<?> listenerType = Reflect.type("android.media.AudioRecord$OnRecordPositionUpdateListener");
    Object listener = Proxy.newProxyInstance(listenerType.getClassLoader(), new Class<?>[] {listenerType}, (p, m, args) -> {
      synchronized (events) {
        events[m.getName().equals("onMarkerReached") ? 0 : 1]++;
      }
      return null;
    });
    Reflect.call(r, "setRecordPositionUpdateListener", listener, handler);
    say("repère " + Reflect.call(r, "setNotificationMarkerPosition", 1600) + ", période "
        + Reflect.call(r, "setPositionNotificationPeriod", 3200));

    Reflect.call(r, "startRecording");
    short[] second = new short[RATE];
    int n = (Integer) Reflect.call(r, "read", second, 0, second.length);
    say("enregistre : état " + Reflect.call(r, "getRecordingState") + ", lu " + n + " : " + sound(second, n, RATE));
    Object routed = Reflect.call(r, "getRoutedDevice");
    say("actifs : " + active((List<?>) Reflect.call(audio, "getActiveRecordingConfigurations")) + " ; relié au type "
        + (routed == null ? "?" : Reflect.call(routed, "getType")));
    Thread.sleep(300);
    synchronized (events) {
      say("positions : repère " + events[0] + " fois, périodes " + (events[1] >= 4 && events[1] <= 9 ? "régulières" : "" + events[1]));
    }
    Object stamp = Reflect.newInstance(Reflect.type("android.media.AudioTimestamp"));
    int status = (Integer) Reflect.call(r, "getTimestamp", stamp, 0);
    long age = System.nanoTime() - (Long) Reflect.get(stamp, "nanoTime");
    say("horodatage : " + status + ", " + ((Long) Reflect.get(stamp, "framePosition") >= RATE) + ", récent "
        + (age >= 0 && age < 500_000_000L) + " ; prévenu : " + told);

    // Muted for every application.
    Reflect.call(audio, "setMicrophoneMute", true);
    String muted = Reflect.call(audio, "isMicrophoneMute") + ", " + now(r);
    Reflect.call(audio, "setMicrophoneMute", false);
    say("coupé : " + muted + " ; rétabli : " + Reflect.call(audio, "isMicrophoneMute") + ", " + now(r));

    // Another application in front.
    ProbeTask.toBack();
    say("en arrière-plan depuis peu : " + now(r));
    long after = until(r, true);
    Thread.sleep(200);
    say("en arrière-plan : " + (after >= 3500 && after < 9000 ? "silence après cinq secondes" : after + " ms") + " ; prévenu : " + told);
    ProbeTask.toFront(context);
    say("revenue : " + (until(r, false) >= 0 ? now(r) : "silence") + " ; prévenu : " + told);

    // With a foreground service of type microphone.
    Object manager = Reflect.call(context, "getSystemService", "notification");
    Reflect.call(manager, "createNotificationChannel",
        Reflect.newInstance(Reflect.type("android.app.NotificationChannel"), "micro", "Micro", 2));
    Object builder = Reflect.newInstance(Reflect.type("android.app.Notification$Builder"), context, "micro");
    Reflect.call(builder, "setSmallIcon", 17301539);  // android.R.drawable.ic_btn_speak_now
    Intent service = new Intent();
    Reflect.call(service, "setClassName", pkg, "com.anyandroid.samples.platform.MicService");
    Reflect.call(service, "putExtra", "notification", Reflect.call(builder, "build"));
    Reflect.call(context, "startForegroundService", service);
    Thread.sleep(1000);
    ProbeTask.toBack();
    long end = android.os.SystemClock.elapsedRealtime() + 7000;
    String heard = "";
    while (android.os.SystemClock.elapsedRealtime() < end && !heard.equals("silence")) heard = now(r);
    say("service au premier plan, sept secondes après : " + heard);
    ProbeTask.toFront(context);

    Reflect.call(r, "stop");
    Thread.sleep(200);
    say("arrêté : état " + Reflect.call(r, "getRecordingState") + ", actifs "
        + active((List<?>) Reflect.call(audio, "getActiveRecordingConfigurations")) + " ; prévenu : " + told);
    Reflect.call(r, "release");

    // Other formats: two channels of floats at 48000 Hz, 24 bits in a direct buffer.
    Object f = recorder(MIC, 48000, STEREO, FLOAT, 48000);
    Reflect.call(f, "startRecording");
    float[] floats = new float[19200];
    n = (Integer) Reflect.call(f, "read", floats, 0, floats.length, 0);  // READ_BLOCKING
    short[] left = new short[n / 2];
    boolean same = true;
    for (int i = 0; i < left.length; i++) {
      left[i] = (short) Math.round(floats[2 * i] * 32768);
      same &= floats[2 * i] == floats[2 * i + 1];
    }
    say("flottants, 48000 Hz, deux voies : lu " + n + " : " + sound(left, left.length, 48000) + ", voies égales " + same);
    Reflect.call(f, "release");
    Object p = recorder(MIC, 44100, MONO, PCM24, 44100);
    Reflect.call(p, "startRecording");
    java.nio.ByteBuffer direct = java.nio.ByteBuffer.allocateDirect(3 * 8820);
    n = (Integer) Reflect.call(p, "read", direct, direct.capacity());
    left = new short[n / 3];
    for (int i = 0; i < left.length; i++) left[i] = (short) (direct.get(3 * i + 1) & 0xff | direct.get(3 * i + 2) << 8);
    // The sound may begin after an instant of silence, which its resampler answers by going over the top: past it.
    say("24 bits, 44100 Hz, tampon direct : lu " + n + " : "
        + sound(java.util.Arrays.copyOfRange(left, left.length / 2, left.length), left.length - left.length / 2, 44100));
    Reflect.call(p, "release");
    Reflect.call(audio, "unregisterAudioRecordingCallback", callback);

    // The permission taken back.
    ProcessLauncher.permissionFromProbe(pkg, "android.permission.RECORD_AUDIO", false);
    say("permission retirée : état " + Reflect.call(recorder(MIC, RATE, MONO, PCM16, size), "getState"));
  }

  /** What AudioManager tells of the recordings. */
  public static final class Watcher extends android.media.AudioManager.AudioRecordingCallback {
    @Override
    public void onRecordingConfigChanged(List configurations) {
      told = active(configurations);
    }
  }
}
