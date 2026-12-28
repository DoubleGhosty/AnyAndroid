package aa.host;

import android.graphics.SurfaceTexture;
import android.media.MediaPlayer;
import android.os.Handler;
import android.os.Looper;
import android.view.Surface;
import java.util.concurrent.Semaphore;
import java.util.concurrent.TimeUnit;

/**
 * MediaPlayer with pictures (e2e process-media-player-video, in platform-demo's process), its Surface a
 * SurfaceTexture this probe reads: the size, duration and tracks of quadrants-sine440.mp4, each way to
 * seek, pause, the end, starting again, looping, no surface, stop and prepare, reset. The clip changes
 * its colours every 500 ms (black; grey, yellow, cyan, magenta; red, green, blue, white; white, blue,
 * green, red) and has sync pictures at 0 and 1000 ms only, so the colours tell which picture is
 * shown. Skipped without an OpenGL driver or an H.264 decoder.
 */
public final class MediaPlayerProbe implements Runnable, SurfaceTexture.OnFrameAvailableListener {
  static final int SEEK_PREVIOUS_SYNC = 0, SEEK_NEXT_SYNC = 1, SEEK_CLOSEST_SYNC = 2, SEEK_CLOSEST = 3;

  private final Semaphore prepared = new Semaphore(0), sought = new Semaphore(0), completed = new Semaphore(0), frames = new Semaphore(0);
  private final StringBuffer events = new StringBuffer();
  private MediaPlayer player;
  private SurfaceTexture texture;
  private OffscreenGl gl;
  private int program;

  private MediaPlayerProbe() {}

  /** ProcessLauncher --probe: false leaves the application running; the probe ends the run. */
  public static Object run(Object application) {
    new Thread(new MediaPlayerProbe(), "lecteur").start();
    return Boolean.FALSE;
  }

  @Override
  public void onFrameAvailable(SurfaceTexture surfaceTexture) {
    frames.release();
  }

  private static void await(Semaphore what, String name) throws InterruptedException {
    if (!what.tryAcquire(10, TimeUnit.SECONDS)) throw new IllegalStateException("jamais arrivé : " + name);
  }

  /** The picture shown last, once none has come for 100 ms: not for a clip that plays. */
  private String picture() throws InterruptedException {
    return picture(100);
  }

  private String picture(long quiet) throws InterruptedException {
    do {
      texture.updateTexImage();
    } while (frames.tryAcquire(quiet, TimeUnit.MILLISECONDS));
    float[] transform = new float[16];
    texture.getTransformMatrix(transform);
    return when(gl.draw(program, transform));
  }

  /** The time from which the clip has these colours; decoded primaries are a step or two off. */
  private static String when(String colors) {
    StringBuilder out = new StringBuilder();
    for (String c : colors.split(" ")) {
      int r = Integer.parseInt(c.substring(0, 2), 16), g = Integer.parseInt(c.substring(2, 4), 16), b = Integer.parseInt(c.substring(4, 6), 16);
      String name = "";
      for (int v : new int[] {r, g, b}) name += v < 4 ? "0" : v > 251 ? "1" : v > 124 && v < 132 ? "m" : "?";
      out.append(' ').append(name);
    }
    switch (out.toString()) {
      case " 000 000 000 000": return "de 0 ms";
      case " mmm 110 011 101": return "de 500 ms";
      case " 100 010 001 111": return "de 1000 ms";
      case " 111 001 010 100": return "de 1500 ms";
      default: return "inconnue (" + colors + ")";
    }
  }

  private void seek(long msec, int mode, String name) throws InterruptedException {
    player.seekTo(msec, mode);
    int asked = player.getCurrentPosition();
    await(sought, "onSeekComplete");
    System.out.println("  " + msec + " ms, " + name + " : image " + picture() + ", position " + asked + " puis " + player.getCurrentPosition()
        + ", en lecture " + player.isPlaying());
  }

  private void untilPosition(int least) throws InterruptedException {
    for (int i = 0; i < 1000 && player.getCurrentPosition() < least; ++i) Thread.sleep(5);
  }

  private static String around(long value, long least, long most) {
    return value >= least && value <= most ? "entre " + least + " et " + most : "" + value;
  }

  @Override
  public void run() {
    try {
      gl = OffscreenGl.create(4);
      if (gl == null || !VideoClip.decoderAvailable()) {
        System.out.println("[SKIP] pas de pilote OpenGL ou pas de décodeur H.264");
        return;
      }
      program = OffscreenGl.program(false);
      texture = new SurfaceTexture(OffscreenGl.texture());
      texture.setOnFrameAvailableListener(this, new Handler(Looper.getMainLooper()));
      play();
    } catch (Throwable t) {
      t.printStackTrace(System.out);
    } finally {
      ProcessLauncher.endFromProbe();
    }
  }

  private void play() throws Exception {
    player = new MediaPlayer();
    player.setOnPreparedListener(mp -> prepared.release());
    player.setOnSeekCompleteListener(mp -> sought.release());
    player.setOnCompletionListener(mp -> completed.release());
    player.setOnVideoSizeChangedListener((mp, w, h) -> events.append(" taille ").append(w).append('x').append(h));
    player.setOnInfoListener((mp, what, extra) -> events.append(" info ").append(what) != null);
    player.setOnErrorListener((mp, what, extra) -> events.append(" erreur ").append(what).append(' ').append(extra) != null);
    Surface surface = new Surface(texture);
    player.setSurface(surface);  // before the source: it is given again at prepare
    player.setDataSource(VideoViewProbe.DIRECTORY + VideoViewProbe.AVC);
    player.prepareAsync();
    await(prepared, "onPrepared");
    StringBuilder tracks = new StringBuilder();
    for (MediaPlayer.TrackInfo t : player.getTrackInfo()) tracks.append(' ').append(t.getTrackType()).append(' ').append(t.getLanguage()).append(',');
    System.out.println("préparé : " + player.getVideoWidth() + "x" + player.getVideoHeight() + ", " + player.getDuration() + " ms, pistes"
        + tracks + " vidéo " + player.getSelectedTrack(1) + ", son " + player.getSelectedTrack(2) + ", sous-titres " + player.getSelectedTrack(4));

    System.out.println("aller à, sans avoir démarré :");
    seek(1700, SEEK_PREVIOUS_SYNC, "image clé d'avant");
    seek(1700, SEEK_CLOSEST, "au plus près");
    seek(300, SEEK_CLOSEST_SYNC, "image clé la plus proche");
    seek(300, SEEK_NEXT_SYNC, "image clé d'après");
    seek(700, SEEK_CLOSEST, "au plus près");
    System.out.println("événements :" + events);
    events.setLength(0);

    long begun = System.nanoTime();
    player.start();
    untilPosition(1100);
    player.pause();
    int held = player.getCurrentPosition();
    long moved = (System.nanoTime() - begun) / 1_000_000;
    String image = picture();
    Thread.sleep(200);
    System.out.println("pause : après " + around(moved, 350, 900) + " ms de lecture depuis 700, position " + around(held, 1090, 1250)
        + ", image " + image + ", immobile " + (player.getCurrentPosition() == held) + ", en lecture " + player.isPlaying());

    player.start();
    await(completed, "onCompletion");
    System.out.println("fin : position " + around(player.getCurrentPosition(), 1900, 2000) + ", image " + picture() + ", en lecture "
        + player.isPlaying() + ", événements" + events);
    events.setLength(0);

    begun = System.nanoTime();
    player.start();  // after the end: from the start
    Thread.sleep(100);
    int again = player.getCurrentPosition();
    await(completed, "onCompletion");
    System.out.println("rejoué depuis " + around(again, 0, 200) + " en " + around((System.nanoTime() - begun) / 1_000_000, 1800, 2800) + " ms");

    player.setLooping(true);
    player.seekTo(1500, SEEK_CLOSEST);
    await(sought, "onSeekComplete");
    player.start();
    untilPosition(1600);
    for (int i = 0; i < 1000 && player.getCurrentPosition() >= 1000; ++i) Thread.sleep(5);
    untilPosition(600);
    System.out.println("en boucle : revenu au début " + (player.getCurrentPosition() < 1000) + ", image " + firstOf(picture(0)) + ", en lecture "
        + player.isPlaying() + ", onCompletion " + completed.availablePermits());
    player.seekTo(200, SEEK_CLOSEST);
    await(sought, "onSeekComplete en lecture");
    System.out.println("aller à en lecture : 200 ms, position " + around(player.getCurrentPosition(), 200, 700) + ", en lecture " + player.isPlaying());
    player.setLooping(false);

    player.setSurface(null);  // the sound goes on alone, to its end
    await(completed, "onCompletion sans surface");
    player.stop();
    player.setSurface(surface);
    player.prepare();
    System.out.println("sans surface : lu jusqu'au bout ; arrêté puis préparé : position " + player.getCurrentPosition() + ", image " + picture());

    player.reset();
    System.out.println("remis à zéro : " + player.getVideoWidth() + "x" + player.getVideoHeight() + ", en lecture " + player.isPlaying());
    player.release();
    try {
      player.isPlaying();
    } catch (IllegalStateException e) {
      System.out.println("libéré : " + e.getClass().getName() + ", événements" + events);
    }
  }

  /** In a loop the picture depends on the moment: any known one after the first is fine. */
  private static String firstOf(String image) {
    return image.equals("de 500 ms") || image.equals("de 1000 ms") ? "attendue" : image;
  }
}
