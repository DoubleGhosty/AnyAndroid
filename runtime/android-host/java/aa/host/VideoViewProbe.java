package aa.host;

import android.app.Activity;
import android.content.Context;
import android.media.MediaPlayer;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.VideoView;

/**
 * The framework's own video player, VideoView, as the content of an activity (e2e process-video-view, in
 * platform-demo's process): MediaPlayer plays the clip that was pushed (two seconds of 96x64 pictures
 * and a tone) to its end, and the last picture stays in the view, at the video's shape. H.264
 * (quadrants-sine440.mp4) is skipped where Windows has no decoder; VP8, VP9, AV1 and HEVC never are.
 */
public final class VideoViewProbe implements MediaPlayer.OnPreparedListener, MediaPlayer.OnInfoListener, MediaPlayer.OnCompletionListener {
  static final String DIRECTORY = "/data/local/tmp/";
  static final String AVC = "quadrants-sine440.mp4";

  private VideoView view;
  private LinearLayout around;  // purple once the end was announced
  private String prepared = "jamais préparée";
  private long rendering;

  private VideoViewProbe() {}

  /** ProcessLauncher --probe: false leaves the application running. */
  public static Object run(Object application) throws Exception {
    String clip = AVC;
    for (String other : VideoCodecsProbe.QUADRANTS) if (new java.io.File(DIRECTORY + other).exists()) clip = other;
    if (clip.equals(AVC) && !VideoClip.decoderAvailable()) {
      System.out.println("[SKIP] pas de décodeur H.264 (Media Foundation)");
      return Boolean.TRUE;
    }
    VideoViewProbe probe = new VideoViewProbe();
    Activity activity = VideoProbe.activity();
    probe.view = new VideoView((Context) activity);
    probe.view.setOnPreparedListener(probe);
    probe.view.setOnInfoListener(probe);
    probe.view.setOnCompletionListener(probe);
    probe.view.setVideoPath(DIRECTORY + clip);
    probe.view.start();
    probe.around = new LinearLayout((Context) activity);
    probe.around.addView(probe.view, new LinearLayout.LayoutParams(0, -1 /* MATCH_PARENT */, 1));
    Activity.class.getMethod("setContentView", View.class).invoke(activity, probe.around);
    return Boolean.FALSE;
  }

  @Override
  public void onPrepared(MediaPlayer mp) {
    prepared = mp.getVideoWidth() + "x" + mp.getVideoHeight() + ", " + view.getDuration() + " ms, pistes";
    for (MediaPlayer.TrackInfo track : mp.getTrackInfo()) prepared += " " + track.getTrackType();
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
    around.setBackgroundColor(0xFF800080);
  }
}
