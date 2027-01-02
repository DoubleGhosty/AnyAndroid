package android.speech;

import android.content.AttributionSource;
import android.content.Intent;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IRecognitionService extends IInterface {
  void startListening(Intent recognizerIntent, IRecognitionListener listener, AttributionSource attributionSource) throws RemoteException;

  void stopListening(IRecognitionListener listener) throws RemoteException;

  void cancel(IRecognitionListener listener, boolean isShutdown) throws RemoteException;

  void checkRecognitionSupport(Intent recognizerIntent, AttributionSource attributionSource,
      IRecognitionSupportCallback listener) throws RemoteException;

  void triggerModelDownload(Intent recognizerIntent, AttributionSource attributionSource,
      IModelDownloadListener listener) throws RemoteException;

  abstract class Stub extends Binder implements IRecognitionService {
    public Stub() {}

    public static IRecognitionService asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
