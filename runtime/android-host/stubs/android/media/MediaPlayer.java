package android.media;

import android.view.Surface;
import java.io.IOException;

public class MediaPlayer {
  public MediaPlayer() {}

  public void setDataSource(String path) throws IOException {
    throw new RuntimeException("stub");
  }

  public void setSurface(Surface surface) {
    throw new RuntimeException("stub");
  }

  public void prepare() throws IOException {
    throw new RuntimeException("stub");
  }

  public void prepareAsync() {
    throw new RuntimeException("stub");
  }

  public native int getDuration();

  public native int getVideoWidth();

  public native int getVideoHeight();

  public TrackInfo[] getTrackInfo() {
    throw new RuntimeException("stub");
  }

  public int getSelectedTrack(int trackType) {
    throw new RuntimeException("stub");
  }

  public void start() {
    throw new RuntimeException("stub");
  }

  public void pause() {
    throw new RuntimeException("stub");
  }

  public void seekTo(long msec, int mode) {
    throw new RuntimeException("stub");
  }

  public native void setLooping(boolean looping);

  public native boolean isPlaying();

  public native int getCurrentPosition();

  public void stop() {
    throw new RuntimeException("stub");
  }

  public void reset() {
    throw new RuntimeException("stub");
  }

  public void release() {
    throw new RuntimeException("stub");
  }

  public void setOnPreparedListener(OnPreparedListener listener) {
    throw new RuntimeException("stub");
  }

  public void setOnCompletionListener(OnCompletionListener listener) {
    throw new RuntimeException("stub");
  }

  public void setOnSeekCompleteListener(OnSeekCompleteListener listener) {
    throw new RuntimeException("stub");
  }

  public void setOnVideoSizeChangedListener(OnVideoSizeChangedListener listener) {
    throw new RuntimeException("stub");
  }

  public void setOnErrorListener(OnErrorListener listener) {
    throw new RuntimeException("stub");
  }

  public void setOnInfoListener(OnInfoListener listener) {
    throw new RuntimeException("stub");
  }

  public interface OnPreparedListener {
    void onPrepared(MediaPlayer mp);
  }

  public interface OnCompletionListener {
    void onCompletion(MediaPlayer mp);
  }

  public interface OnSeekCompleteListener {
    void onSeekComplete(MediaPlayer mp);
  }

  public interface OnVideoSizeChangedListener {
    void onVideoSizeChanged(MediaPlayer mp, int width, int height);
  }

  public interface OnErrorListener {
    boolean onError(MediaPlayer mp, int what, int extra);
  }

  public interface OnInfoListener {
    boolean onInfo(MediaPlayer mp, int what, int extra);
  }

  public static class TrackInfo {
    TrackInfo() {}

    public int getTrackType() {
      throw new RuntimeException("stub");
    }

    public String getLanguage() {
      throw new RuntimeException("stub");
    }
  }
}
