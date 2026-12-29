package aa.host;

import android.app.Activity;
import android.content.Context;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaPlayer;
import android.media.MediaRecorder;
import android.os.Handler;
import android.os.Looper;
import android.system.Os;
import android.view.Surface;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.VideoView;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.List;
import java.util.function.BooleanSupplier;

/**
 * MediaRecorder of the real framework (e2e process-media-recorder), in the process of platform-demo once its activity is
 * in the foreground (ProcessLauncher --probe). The device's microphone is a sine of 1000 Hz at half scale
 * (AA_HOST_MICROPHONE). What is refused without the permission and in the wrong order; a voice note with a pause; the
 * limits of duration and size, with the file that follows; a film of drawn pictures with that sound; all read back by
 * MediaExtractor and MediaCodec. {@link Window} (e2e process-media-recorder-window) records a film and plays it in the
 * activity's window. Without the encoders, says so on a line beginning with "[SKIP]".
 */
public final class MediaRecorderProbe {
  private MediaRecorderProbe() {}

  /** MediaRecorder's AudioSource, VideoSource, OutputFormat, AudioEncoder, VideoEncoder. */
  static final int MIC = 1, CAMERA = 1, SURFACE = 2, THREE_GPP = 1, MPEG_4 = 2, ADTS = 6, WEBM = 9, AMR_NB = 1, AMR_WB = 2, AAC = 3, H264 = 2;
  static final int MAX_DURATION = 800, MAX_FILESIZE = 801, APPROACHING = 802, NEXT_FILE = 803;
  private static final long PATIENCE_MS = 60000;

  static Context context;

  public static Object run(Object app) {
    context = (Context) app;
    new Thread(() -> {
      try {
        check();
      } catch (Throwable t) {
        System.out.println("enregistreur : échec " + t);
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  static void say(String line) {
    System.out.println("enregistreur : " + line);
  }

  interface Action {
    void run() throws Exception;
  }

  /** The exception of a call, as an application sees it. */
  static String attempt(Action a) {
    try {
      a.run();
      return "accepté";
    } catch (Exception e) {
      return e.getClass().getSimpleName() + (e.getMessage() == null || e.getMessage().isEmpty() ? "" : " (" + e.getMessage() + ")");
    }
  }

  static void await(String what, BooleanSupplier condition) throws Exception {
    long until = System.nanoTime() + PATIENCE_MS * 1000000;
    while (!condition.getAsBoolean()) {
      if (System.nanoTime() > until) throw new IllegalStateException("n'arrive pas : " + what);
      Thread.sleep(10);
    }
  }

  static boolean encoders() {
    try {
      for (String type : new String[] {MediaEncoderProbe.AAC, MediaEncoderProbe.AVC}) MediaCodec.createEncoderByType(type).release();
      return true;
    } catch (Exception e) {
      System.out.println("[SKIP] pas d'encodeur AAC ou H.264 (Media Foundation) : " + e.getMessage());
      return false;
    }
  }

  static String path(String name) {
    return new File((File) Reflect.call(context, "getCacheDir"), name).getPath();
  }

  /** The infos told, on the main thread. */
  static final class Infos implements MediaRecorder.OnInfoListener, MediaRecorder.OnErrorListener {
    final List<Integer> told = new ArrayList<>();
    boolean elsewhere;

    @Override
    public synchronized void onInfo(MediaRecorder r, int what, int extra) {
      elsewhere |= Looper.myLooper() != Looper.getMainLooper();
      told.add(what);
    }

    @Override
    public synchronized void onError(MediaRecorder r, int what, int extra) {
      told.add(-what);
    }

    synchronized boolean has(int what) {
      return told.contains(what);
    }

    synchronized String all() {
      return told + (elsewhere ? " ailleurs que sur le fil principal" : "");
    }
  }

  /** A recorder whose listeners are called on the main thread. */
  static MediaRecorder recorder(Infos infos) throws Exception {
    MediaRecorder[] made = {null};
    new Handler(Looper.getMainLooper()).post(() -> {
      MediaRecorder r = new MediaRecorder(context);
      r.setOnInfoListener(infos);
      r.setOnErrorListener(infos);
      synchronized (made) {
        made[0] = r;
      }
    });
    await("l'enregistreur", () -> {
      synchronized (made) {
        return made[0] != null;
      }
    });
    return made[0];
  }

  static void sound(MediaRecorder r) {
    r.setAudioEncoder(AAC);
    r.setAudioSamplingRate(44100);
    r.setAudioEncodingBitRate(128000);
  }

  /** The sound of a file's track: its frequency and level after the first half second, its length. */
  static String heard(String file, int track, long[] lastUs) throws Exception {
    return heard(file, track, lastUs, 400);
  }

  /** The same, for a codec that keeps the level less exactly. */
  static String heard(String file, int track, long[] lastUs, int tolerance) throws Exception {
    int[] rate = {0}, channels = {0}, seen = {0}, counted = {0}, crossings = {0}, previous = {0};
    double[] energy = {0};
    MediaEncoderProbe.decode(file, track, (c, index, info) -> {
      MediaFormat f = c.getOutputFormat();
      rate[0] = f.getInteger("sample-rate");
      channels[0] = f.getInteger("channel-count");
      ByteBuffer b = c.getOutputBuffer(index).order(ByteOrder.LITTLE_ENDIAN);
      for (int at = info.offset; at < info.offset + info.size; at += 2 * channels[0], seen[0]++) {
        int v = b.getShort(at);
        if (seen[0] >= rate[0] / 2 && counted[0] < rate[0] / 4) {
          energy[0] += (double) v * v;
          if (previous[0] < 0 && v >= 0) crossings[0]++;
          counted[0]++;
        }
        previous[0] = v;
      }
      lastUs[0] = Math.max(lastUs[0], info.presentationTimeUs);
    });
    if (counted[0] == 0) return "rien d'entendu";
    double hertz = crossings[0] * (double) rate[0] / counted[0], level = Math.sqrt(energy[0] / counted[0]);
    return rate[0] + " Hz, " + channels[0] + " voie, son " + (Math.abs(hertz - 1000) < 10 ? "de 1000 Hz" : "de " + hertz + " Hz") + " "
        + (Math.abs(level - 16384 / Math.sqrt(2)) < tolerance ? "à mi-échelle" : "de niveau " + level);
  }

  static String tracks(String file) throws Exception {
    MediaExtractor x = MediaExtractorProbe.open(file);
    StringBuilder b = new StringBuilder();
    for (int i = 0; i < x.getTrackCount(); i++) {
      MediaFormat f = x.getTrackFormat(i);
      b.append(i > 0 ? " + " : "").append(f.getString("mime"));
      if (f.containsKey("width")) b.append(" ").append(f.getInteger("width")).append("x").append(f.getInteger("height"));
      if (f.containsKey("rotation-degrees")) b.append(" tourné de ").append(f.getInteger("rotation-degrees"));
    }
    x.release();
    return b.toString();
  }

  private static String place(String file) {
    Object retriever = Reflect.newInstance(Reflect.type("android.media.MediaMetadataRetriever"));
    Reflect.call(retriever, "setDataSource", file);
    Object place = Reflect.call(retriever, "extractMetadata", 23 /* METADATA_KEY_LOCATION */);
    Reflect.call(retriever, "release");
    return String.valueOf(place);
  }

  private static int recordings() {
    Object audio = Reflect.call(context, "getSystemService", "audio");
    return ((List<?>) Reflect.call(audio, "getActiveRecordingConfigurations")).size();
  }

  private static boolean operation() {
    Object ops = Reflect.call(context, "getSystemService", "appops");
    return (Boolean) Reflect.call(ops, "isOpActive", "android:record_audio", android.os.Process.myUid(),
        Reflect.call(context, "getPackageName"));
  }

  private static void check() throws Exception {
    Infos none = new Infos();
    MediaRecorder r = recorder(none);
    say("sans la permission : setAudioSource " + attempt(() -> r.setAudioSource(MIC)) + ", ensuite setOutputFormat "
        + attempt(() -> r.setOutputFormat(MPEG_4)) + ", caméra " + attempt(() -> {
          r.reset();
          r.setVideoSource(CAMERA);
        }) + ", micros écoutés " + recordings());
    r.release();
    if (!encoders()) return;
    String pkg = (String) Reflect.call(context, "getPackageName");
    ProcessLauncher.permissionFromProbe(pkg, "android.permission.RECORD_AUDIO", true);
    order();
    refusals(pkg);
    voiceNote();
    streamed();
    limits();
    film();
  }

  /** The states of MediaRecorder's documentation, out of order. */
  private static void order() throws Exception {
    MediaRecorder r = recorder(new Infos());
    say("au repos : start " + attempt(r::start) + ", stop " + attempt(r::stop) + ", pause " + attempt(r::pause) + ", resume " + attempt(r::resume)
        + ", prepare " + attempt(r::prepare) + ", setOutputFormat " + attempt(() -> r.setOutputFormat(MPEG_4)) + ", setAudioEncoder "
        + attempt(() -> r.setAudioEncoder(AAC)) + ", getSurface " + attempt(r::getSurface) + ", getMaxAmplitude " + r.getMaxAmplitude());
    say("arguments : source " + attempt(() -> r.setAudioSource(99)) + ", image " + attempt(() -> r.setVideoSource(7)) + ", format "
        + attempt(() -> r.setOutputFormat(99)) + ", encodeurs " + attempt(() -> r.setAudioEncoder(99)) + " et "
        + attempt(() -> r.setVideoEncoder(99)) + ", durée " + attempt(() -> r.setMaxDuration(50)) + ", taille " + attempt(() -> r.setMaxFileSize(1000))
        + ", orientation " + attempt(() -> r.setOrientationHint(45)) + ", lieu " + attempt(() -> r.setLocation(91, 0)));
    r.setAudioSource(MIC);
    say("source donnée : encore " + attempt(() -> r.setAudioSource(MIC)) + ", confidentiel " + r.isPrivacySensitive() + ", encodeur avant le format "
        + attempt(() -> r.setAudioEncoder(AAC)));
    r.setOutputFormat(MPEG_4);
    say("format donné : encore " + attempt(() -> r.setOutputFormat(MPEG_4)) + ", taille d'image sans image " + attempt(() -> r.setVideoSize(64, 64))
        + ", prepare sans fichier " + attempt(r::prepare));
    r.setOutputFile(path("ordre.m4a"));
    say("prepare sans encodeur " + attempt(r::prepare) + ", encore " + attempt(r::prepare));  // the file is given already
    r.reset();
    r.setAudioSource(MIC);
    r.setOutputFormat(MPEG_4);
    sound(r);
    r.setOutputFile(path("ordre.m4a"));
    r.prepare();
    say("prêt : stop " + attempt(r::stop) + ", setMaxDuration " + attempt(() -> r.setMaxDuration(1000)) + ", getMaxAmplitude " + r.getMaxAmplitude());
    r.release();
    say("rendu : start " + attempt(r::start) + ", getMaxAmplitude " + attempt(r::getMaxAmplitude));
  }

  private static void refusals(String pkg) throws Exception {
    MediaRecorder r = recorder(new Infos());
    r.setAudioSource(MIC);
    r.setOutputFormat(THREE_GPP);
    r.setAudioEncoder(AMR_WB);
    r.setOutputFile(path("voix.3gp"));
    r.prepare();
    String amr = attempt(r::start) + ", ensuite getMaxAmplitude " + attempt(r::getMaxAmplitude);
    r.reset();
    r.setAudioSource(MIC);
    r.setOutputFormat(WEBM);
    r.setAudioEncoder(7);
    r.setOutputFile(path("voix.webm"));
    r.prepare();
    say("AMR WB (pas d'encodeur) : start " + amr + " ; Opus en WebM : start " + attempt(r::start));
    r.reset();
    ProcessLauncher.permissionFromProbe(pkg, "android.permission.CAMERA", true);
    r.setVideoSource(CAMERA);
    r.setOutputFormat(MPEG_4);
    r.setVideoEncoder(H264);
    r.setOutputFile(path("camera.mp4"));
    r.prepare();
    say("caméra (aucune), avec la permission : start " + attempt(r::start) + ", micros écoutés " + recordings());
    r.release();
  }

  private static void voiceNote() throws Exception {
    Infos infos = new Infos();
    MediaRecorder r = recorder(infos);
    r.setAudioSource(MIC);
    r.setOutputFormat(MPEG_4);
    sound(r);
    r.setLocation(48.8584f, 2.2945f);
    String file = path("note.m4a");
    r.setOutputFile(file);
    r.prepare();
    long start = System.nanoTime();
    r.start();
    int first = r.getMaxAmplitude();
    int[] loudest = {0};
    await("le son à mi-échelle", () -> (loudest[0] = r.getMaxAmplitude()) > 16000);
    say("en cours : première amplitude " + first + ", puis " + (loudest[0] < 16800 ? "à mi-échelle" : "" + loudest[0]) + ", micros écoutés "
        + recordings() + ", opération " + operation() + ", micro " + Reflect.call(Reflect.call(r, "getRoutedDevice"), "getType") + ", start "
        + attempt(r::start));
    Thread.sleep(700);
    r.pause();
    r.pause();
    long paused = System.nanoTime();
    Thread.sleep(1500);
    r.resume();
    long resumed = System.nanoTime();
    Thread.sleep(700);
    r.stop();
    long wanted = (System.nanoTime() - start - (resumed - paused)) / 1000000;
    long[] last = {0};
    String heard = heard(file, 0, last);
    // Shorter than with the pause; the recording begins once the microphone is open.
    boolean kept = Math.abs(last[0] / 1000 - wanted) < 700;
    say("note vocale : " + tracks(file) + ", " + heard + ", durée sans la pause " + (kept ? "tenue" : last[0] / 1000 + " ms pour " + wanted)
        + ", lieu " + place(file) + " ; après : micros écoutés " + recordings() + ", opération " + operation() + ", stop " + attempt(r::stop));
    await("l'info de la piste finie", () -> infos.has(1 << 28 | 1000));
    say("infos : " + infos.all());
    r.release();
  }

  /** ADTS sent into a pipe as it is recorded, while the application opens and closes files. */
  private static void streamed() throws Exception {
    FileDescriptor[] pipe = Os.pipe2(0);
    String file = path("flux.aac"), other = path("autre");
    Thread copy = new Thread(() -> {
      byte[] bytes = new byte[4096];
      try (FileInputStream in = new FileInputStream(pipe[0]); FileOutputStream out = new FileOutputStream(file)) {
        for (int n; (n = in.read(bytes)) > 0; ) out.write(bytes, 0, n);
      } catch (Exception e) {
        System.out.println("enregistreur : lecture du tube : " + e);
      }
    }, "tube");
    copy.start();
    Infos infos = new Infos();
    MediaRecorder r = recorder(infos);
    r.setAudioSource(MIC);
    r.setOutputFormat(ADTS);
    sound(r);
    r.setMaxDuration(1500);
    Reflect.call(r, "setOutputFile", pipe[1]);
    r.prepare();
    r.start();
    for (int i = 0; !infos.has(MAX_DURATION); i++) {
      try (FileOutputStream out = new FileOutputStream(other)) {
        out.write(i);
      }
    }
    r.stop();
    r.release();
    Os.close(pipe[1]);
    copy.join();
    long[] last = {0};
    say("ADTS dans un tube : " + tracks(file) + ", " + heard(file, 0, last) + ", durée "
        + (last[0] >= 1300000 && last[0] < 1700000 ? "tenue" : last[0] + " µs"));
  }

  private static void limits() throws Exception {
    Infos infos = new Infos();
    MediaRecorder r = recorder(infos);
    r.setAudioSource(MIC);
    r.setOutputFormat(MPEG_4);
    sound(r);
    r.setMaxDuration(1000);
    String file = path("courte.m4a");
    r.setOutputFile(file);
    r.prepare();
    r.start();
    await("la durée maximale", () -> infos.has(MAX_DURATION));
    r.stop();
    long[] last = {0};
    String heard = heard(file, 0, last);
    say("durée maximale d'une seconde : " + heard + ", " + (last[0] >= 900000 && last[0] < 1100000 ? "tenue" : last[0] + " µs"));

    r.reset();
    r.setAudioSource(MIC);
    r.setOutputFormat(MPEG_4);
    sound(r);
    r.setMaxFileSize(24000);
    String one = path("un.m4a"), two = path("deux.m4a");
    r.setOutputFile(one);
    r.prepare();
    r.start();
    r.setNextOutputFile(new File(two));
    String again = attempt(() -> r.setNextOutputFile(new File(path("trois.m4a"))));
    await("la taille maximale", () -> infos.has(MAX_FILESIZE));
    r.stop();
    say("taille maximale : suivant donné deux fois " + again + ", approche " + infos.has(APPROACHING) + ", fichier suivant " + infos.has(NEXT_FILE)
        + ", tailles " + (new File(one).length() <= 24000 && new File(two).length() <= 24000 && new File(two).length() > 12000));
    say("un : " + heard(one, 0, last) + " ; deux : " + heard(two, 0, last));
    r.release();
  }

  /** Films the four colours, then four others, about fifteen pictures a second. */
  static void shoot(MediaRecorder r, Surface surface, int count) throws Exception {
    r.start();
    // The first pictures are 100 ms after the start.
    Thread.sleep(150);
    for (int i = 0; i < count; i++) {
      MediaEncoderProbe.draw(surface, i < count / 2 ? MediaEncoderProbe.COLORS : MediaEncoderProbe.OTHERS);
      Thread.sleep(66);
    }
  }

  static void images(MediaRecorder r) {
    r.setVideoEncoder(H264);
    r.setVideoSize(MediaEncoderProbe.WIDTH, MediaEncoderProbe.HEIGHT);
    r.setVideoFrameRate(15);
    r.setVideoEncodingBitRate(1000000);
  }

  private static void film() throws Exception {
    MediaRecorder r = recorder(new Infos());
    r.setAudioSource(MIC);
    r.setVideoSource(SURFACE);
    say("film : format de son seul " + attempt(() -> r.setOutputFormat(6)));
    r.setOutputFormat(MPEG_4);
    sound(r);
    images(r);
    r.setOrientationHint(90);
    String file = path("film.mp4");
    r.setOutputFile(file);
    String early = attempt(r::getSurface);
    r.prepare();
    Surface surface = r.getSurface();
    shoot(r, surface, 20);
    r.stop();
    surface.release();
    long[] last = {0};
    say("film : getSurface avant prepare " + early + " ; " + tracks(file) + " ; "
        + MediaEncoderProbe.pictures(file, 10).replaceAll(" \\(ms [^)]*\\)", "") + " ; " + heard(file, 1, last));

    // Without sound, on a surface that outlives the recorder.
    Surface persistent = MediaCodec.createPersistentInputSurface();
    StringBuilder b = new StringBuilder();
    for (int turn = 0; turn < 2; turn++) {
      r.reset();  // stop alone keeps the microphone and the orientation, as on Android
      r.setVideoSource(SURFACE);
      r.setOutputFormat(THREE_GPP);
      images(r);
      r.setInputSurface(persistent);
      String silent = path("muet" + turn + ".3gp");
      r.setOutputFile(silent);
      r.prepare();
      shoot(r, persistent, 8);
      r.stop();
      b.append(" ; ").append(tracks(silent)).append(", ").append(MediaEncoderProbe.pictures(silent, 4).replaceAll(" \\(ms [^)]*\\)", ""));
    }
    persistent.release();
    say("surface persistante, sans son" + b);

    r.reset();
    r.setVideoSource(SURFACE);
    r.setOutputFormat(MPEG_4);
    images(r);
    r.setOutputFile(path("vide.mp4"));
    r.prepare();
    r.start();
    say("sans image : stop " + attempt(r::stop) + ", ensuite start " + attempt(r::start));
    r.release();
  }

  /** Records a film, then plays it in the activity's window. */
  public static final class Window implements MediaPlayer.OnCompletionListener {
    private LinearLayout around;

    public static Object run(Object app) {
      context = (Context) app;
      if (!encoders()) return Boolean.TRUE;
      ProcessLauncher.permissionFromProbe((String) Reflect.call(context, "getPackageName"), "android.permission.RECORD_AUDIO", true);
      Window window = new Window();
      new Thread(() -> {
        try {
          window.film();
        } catch (Throwable t) {
          System.out.println("enregistreur : échec " + t);
          t.printStackTrace(System.out);
          ProcessLauncher.endFromProbe();
        }
      }, "sonde").start();
      return Boolean.FALSE;
    }

    private void film() throws Exception {
      MediaRecorder r = recorder(new Infos());
      r.setAudioSource(MIC);
      r.setVideoSource(SURFACE);
      r.setOutputFormat(MPEG_4);
      sound(r);
      images(r);
      String file = path("fenetre.mp4");
      r.setOutputFile(file);
      r.prepare();
      shoot(r, r.getSurface(), 24);
      r.stop();
      r.release();
      say("fenêtre : " + tracks(file));
      new Handler(Looper.getMainLooper()).post(() -> show(file));
    }

    private void show(String file) {
      try {
        Activity activity = VideoProbe.activity();
        VideoView view = new VideoView((Context) activity);
        view.setOnCompletionListener(this);
        view.setVideoPath(file);
        view.start();
        around = new LinearLayout((Context) activity);
        around.addView(view, new LinearLayout.LayoutParams(0, -1 /* MATCH_PARENT */, 1));
        Activity.class.getMethod("setContentView", View.class).invoke(activity, around);
      } catch (Exception e) {
        System.out.println("enregistreur : échec " + e);
      }
    }

    @Override
    public void onCompletion(MediaPlayer mp) {
      say("fenêtre : film rejoué, " + mp.getVideoWidth() + "x" + mp.getVideoHeight());
      around.setBackgroundColor(0xFF800080);
    }
  }
}
