package android.media;

public interface IPlaybackConfigDispatcher extends android.os.IInterface {
  void dispatchPlaybackConfigChange(java.util.List<AudioPlaybackConfiguration> configs, boolean flush);
}
