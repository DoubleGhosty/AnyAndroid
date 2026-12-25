package aa.host;

import android.app.Activity;
import android.content.Context;
import android.graphics.SurfaceTexture;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.os.Handler;
import android.os.Looper;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import java.nio.ByteBuffer;
import java.util.List;

/**
 * A video shown as a player shows it (e2e process-video), in platform-demo's process: an
 * asynchronous MediaCodec, configured with a placeholder Surface before the view's exists, then
 * given the SurfaceView's by setOutputSurface; each picture released with the time to show it, and
 * onFrameRendered. The clip is turned by KEY_ROTATION: 90 degrees clockwise. Its last picture stays
 * on the screen, stretched over the view. Skipped where Windows has no H.264 decoder.
 */
public final class VideoProbe extends MediaCodec.Callback implements SurfaceHolder.Callback, MediaCodec.OnFrameRenderedListener {
  private final List<byte[]> units = VideoClip.accessUnits();
  private final StringBuilder shown = new StringBuilder();
  private MediaCodec codec;
  private Surface placeholder;
  private int fed;
  private long first, last;
  private boolean ordered = true, onTime = true;
  private String format = "aucun", size = "";

  private VideoProbe() {}

  /** The activity in the foreground. */
  static Activity activity() {
    Object records = Reflect.get(android.app.ActivityThread.currentActivityThread(), "mActivities");
    return (Activity) Reflect.get(((java.util.Map<?, ?>) records).values().iterator().next(), "activity");
  }

  /** A SurfaceView as the whole content of the activity. */
  static void show(SurfaceHolder.Callback callback) throws Exception {
    Activity activity = activity();
    SurfaceView view = new SurfaceView((Context) activity);
    view.getHolder().addCallback(callback);
    Activity.class.getMethod("setContentView", View.class).invoke(activity, view);
  }

  /** ProcessLauncher --probe: false leaves the application running. */
  public static Object run(Object application) throws Exception {
    if (!VideoClip.decoderAvailable()) {
      System.out.println("[SKIP] pas de décodeur H.264 (Media Foundation)");
      return Boolean.TRUE;
    }
    VideoProbe probe = new VideoProbe();
    Handler main = new Handler(Looper.getMainLooper());
    probe.placeholder = new Surface(new SurfaceTexture(false));
    probe.codec = MediaCodec.createDecoderByType("video/avc");
    probe.codec.setCallback(probe, main);
    MediaFormat format = VideoClip.format();
    format.setInteger("rotation-degrees", 90);
    probe.codec.configure(format, probe.placeholder, null, 0);
    probe.codec.setOnFrameRenderedListener(probe, main);
    show(probe);
    return Boolean.FALSE;
  }

  @Override
  public void surfaceCreated(SurfaceHolder holder) {
    codec.setOutputSurface(holder.getSurface());
    placeholder.release();
    codec.start();
  }

  @Override
  public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
    size = width + "x" + height;
  }

  @Override
  public void surfaceDestroyed(SurfaceHolder holder) {}

  @Override
  public void onInputBufferAvailable(MediaCodec codec, int index) {
    if (fed > units.size()) return;
    byte[] unit = fed < units.size() ? units.get(fed) : new byte[0];
    codec.getInputBuffer(index).put(unit);
    codec.queueInputBuffer(index, 0, unit.length, fed * 100_000L, fed < units.size() ? 0 : 4 /* BUFFER_FLAG_END_OF_STREAM */);
    ++fed;
  }

  @Override
  public void onOutputBufferAvailable(MediaCodec codec, int index, MediaCodec.BufferInfo info) {
    if (info.size == 0) {
      codec.releaseOutputBuffer(index, false);
      return;
    }
    // A picture on a Surface has no bytes: its buffer cannot be read.
    if (info.presentationTimeUs == 0) {
      ByteBuffer bytes = codec.getOutputBuffer(index);
      first = System.nanoTime() + 200_000_000L;
      format += ", tampon " + (bytes == null ? "aucun" : bytes.remaining() + " octets lisibles") + ", taille annoncée " + info.size;
    }
    codec.releaseOutputBuffer(index, first + info.presentationTimeUs * 3000);  // slowed down
  }

  @Override
  public void onOutputFormatChanged(MediaCodec codec, MediaFormat f) {
    format = VideoClip.describe(f) + ", rotation " + f.getInteger("rotation-degrees");
  }

  @Override
  public void onError(MediaCodec codec, MediaCodec.CodecException e) {
    System.out.println("vidéo : erreur " + e);
  }

  @Override
  public void onFrameRendered(MediaCodec codec, long presentationTimeUs, long nanoTime) {
    long due = first + presentationTimeUs * 3000;
    ordered &= nanoTime > last && nanoTime <= System.nanoTime();
    onTime &= nanoTime >= due;
    last = nanoTime;
    shown.append(' ').append(presentationTimeUs / 1000);
    if (presentationTimeUs < (units.size() - 1) * 100_000L) return;
    System.out.println("vidéo : " + format + " ; fenêtre " + size + " ; images montrées" + shown + " ms, dans l'ordre " + ordered
        + ", jamais en avance " + onTime);
  }
}
