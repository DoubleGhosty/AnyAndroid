package android.media;

public class AudioManager {
  public abstract static class AudioPlaybackCallback {
    public AudioPlaybackCallback() {}

    public void onPlaybackConfigChanged(java.util.List<AudioPlaybackConfiguration> configs) {}
  }
}
