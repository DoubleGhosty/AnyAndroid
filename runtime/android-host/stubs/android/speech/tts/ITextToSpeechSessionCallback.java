package android.speech.tts;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

public interface ITextToSpeechSessionCallback extends IInterface {
  void onConnected(ITextToSpeechSession session, IBinder serviceBinder) throws RemoteException;

  void onDisconnected() throws RemoteException;

  void onError(String errorInfo) throws RemoteException;

  abstract class Stub extends Binder implements ITextToSpeechSessionCallback {
    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
