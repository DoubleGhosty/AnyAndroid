package android.media;

import java.io.IOException;

public class MediaPlayer {
  public MediaPlayer() {}

  public void setDataSource(String path) throws IOException {
    throw new RuntimeException("stub");
  }

  public void prepare() throws IOException {
    throw new RuntimeException("stub");
  }

  public native int getDuration();

  public void start() {
    throw new RuntimeException("stub");
  }

  public native boolean isPlaying();

  public native int getCurrentPosition();

  public void stop() {
    throw new RuntimeException("stub");
  }

  public void release() {
    throw new RuntimeException("stub");
  }
}
