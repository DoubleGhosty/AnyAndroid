package android.speech;

import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IRecognitionServiceManagerCallback extends IInterface {
  void onSuccess(IRecognitionService service) throws RemoteException;

  void onError(int errorCode) throws RemoteException;

  abstract class Stub extends Binder implements IRecognitionServiceManagerCallback {
    public Stub() {}

    public static IRecognitionServiceManagerCallback asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
