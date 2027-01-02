package android.speech;

import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IModelDownloadListener extends IInterface {
  void onProgress(int completedPercent) throws RemoteException;

  void onSuccess() throws RemoteException;

  void onScheduled() throws RemoteException;

  void onError(int error) throws RemoteException;

  abstract class Stub extends Binder implements IModelDownloadListener {
    public Stub() {}

    public static IModelDownloadListener asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
