package android.media;

public interface ILoudnessCodecUpdatesDispatcher extends android.os.IInterface {
  void dispatchLoudnessCodecParameterChange(int sessionId, android.os.PersistableBundle params);
}
