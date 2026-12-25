package android.widget;

import android.content.Context;
import android.media.MediaPlayer;
import android.view.SurfaceView;

public class VideoView extends SurfaceView {
  public VideoView(Context context) {
    super(context);
  }

  public void setVideoPath(String path) {
    throw new RuntimeException("stub");
  }

  public void start() {
    throw new RuntimeException("stub");
  }

  public int getDuration() {
    throw new RuntimeException("stub");
  }

  public int getCurrentPosition() {
    throw new RuntimeException("stub");
  }

  public void setOnPreparedListener(MediaPlayer.OnPreparedListener l) {
    throw new RuntimeException("stub");
  }

  public void setOnCompletionListener(MediaPlayer.OnCompletionListener l) {
    throw new RuntimeException("stub");
  }

  public void setOnInfoListener(MediaPlayer.OnInfoListener l) {
    throw new RuntimeException("stub");
  }
}
