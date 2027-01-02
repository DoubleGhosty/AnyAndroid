package android.speech;

import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IRecognitionListener extends IInterface {
  void onReadyForSpeech(Bundle params) throws RemoteException;

  void onBeginningOfSpeech() throws RemoteException;

  void onRmsChanged(float rmsdB) throws RemoteException;

  void onBufferReceived(byte[] buffer) throws RemoteException;

  void onEndOfSpeech() throws RemoteException;

  void onError(int error) throws RemoteException;

  void onResults(Bundle results) throws RemoteException;

  void onPartialResults(Bundle results) throws RemoteException;

  void onSegmentResults(Bundle results) throws RemoteException;

  void onEndOfSegmentedSession() throws RemoteException;

  void onLanguageDetection(Bundle results) throws RemoteException;

  void onEvent(int eventType, Bundle params) throws RemoteException;

  abstract class Stub extends Binder implements IRecognitionListener {
    public Stub() {}

    public static IRecognitionListener asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
