package android.media;

public interface IRecordingConfigDispatcher extends android.os.IInterface {
  void dispatchRecordingConfigChange(java.util.List<AudioRecordingConfiguration> configs) throws android.os.RemoteException;
}
