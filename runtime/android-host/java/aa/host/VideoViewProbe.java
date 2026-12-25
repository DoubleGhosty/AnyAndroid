package aa.host;

import android.app.Activity;
import android.content.Context;
import android.media.MediaPlayer;
import android.view.View;
import android.widget.VideoView;

/**
 * The framework's own video player, VideoView, as the content of an activity (e2e process-video-view, in
 * platform-demo's process): MediaPlayer plays quadrants-sine440.mp4 (two seconds of 96x64 pictures
 * and a tone) to its end, and the last picture stays in the view, at the video's shape. Skipped where
 * Windows has no H.264 decoder.
 */
public final class VideoViewProbe implements MediaPlayer.OnPreparedListener, MediaPlayer.OnInfoListener, MediaPlayer.OnCompletionListener {
  static final String CLIP = "/data/local/tmp/quadrants-sine440.mp4";

  private VideoView view;
  private String prepared = "jamais préparée";
  private long rendering;

  private VideoViewProbe() {}

  /** ProcessLauncher --probe: false leaves the application running. */
  public static Object run(Object application) throws Exception {
    if (!VideoClip.decoderAvailable()) {
      System.out.println("[SKIP] pas de décodeur H.264 (Media Foundation)");
      return Boolean.TRUE;
    }
    VideoViewProbe probe = new VideoViewProbe();
    Activity activity = VideoProbe.activity();
    probe.view = new VideoView((Context) activity);
    probe.view.setOnPreparedListener(probe);
    probe.view.setOnInfoListener(probe);
    probe.view.setOnCompletionListener(probe);
    probe.view.setVideoPath(CLIP);
    probe.view.start();
    Activity.class.getMethod("setContentView", View.class).invoke(activity, probe.view);
    return Boolean.FALSE;
  }

  @Override
  public void onPrepared(MediaPlayer mp) {
    prepared = mp.getVideoWidth() + "x" + mp.getVideoHeight() + ", " + view.getDuration() + " ms";
  }

  @Override
  public boolean onInfo(MediaPlayer mp, int what, int extra) {
    if (what == 3 /* MEDIA_INFO_VIDEO_RENDERING_START */) rendering = System.nanoTime();
    return true;
  }

  @Override
  public void onCompletion(MediaPlayer mp) {
    long lasted = (System.nanoTime() - rendering) / 1_000_000;
    System.out.println("VideoView : " + prepared + " ; lue en " + (lasted >= 1800 && lasted < 3000 ? "2 s environ" : lasted + " ms")
        + ", position à la fin " + (view.getCurrentPosition() >= 1900 ? "finale" : view.getCurrentPosition() + " ms"));
  }
}
