package android.media.session;

public final class PlaybackState {
  public int getState() {
    throw new RuntimeException("stub");
  }

  public long getPosition() {
    throw new RuntimeException("stub");
  }

  public float getPlaybackSpeed() {
    throw new RuntimeException("stub");
  }

  public long getLastPositionUpdateTime() {
    throw new RuntimeException("stub");
  }

  public boolean isActive() {
    throw new RuntimeException("stub");
  }

  public static final class Builder {
    public Builder(PlaybackState from) {}

    public Builder setState(int state, long position, float playbackSpeed, long updateTime) {
      throw new RuntimeException("stub");
    }

    public PlaybackState build() {
      throw new RuntimeException("stub");
    }
  }
}
