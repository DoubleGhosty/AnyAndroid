package android.speech;

import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IRecognitionSupportCallback extends IInterface {
  void onSupportResult(RecognitionSupport support) throws RemoteException;

  void onError(int errorCode) throws RemoteException;

  abstract class Stub extends Binder implements IRecognitionSupportCallback {
    public Stub() {}

    public static IRecognitionSupportCallback asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
