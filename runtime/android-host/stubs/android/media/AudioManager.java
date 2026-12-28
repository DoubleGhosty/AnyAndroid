package android.media;

public class AudioManager {
  public abstract static class AudioPlaybackCallback {
    public AudioPlaybackCallback() {}

    public void onPlaybackConfigChanged(java.util.List<AudioPlaybackConfiguration> configs) {}
  }

  public abstract static class AudioRecordingCallback {
    public AudioRecordingCallback() {}

    public void onRecordingConfigChanged(java.util.List<AudioRecordingConfiguration> configs) {}
  }
}
