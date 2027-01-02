package android.content.pm;

import android.content.Intent;
import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

public interface IPackageDeleteObserver2 extends IInterface {
  void onUserActionRequired(Intent intent) throws RemoteException;

  void onPackageDeleted(String packageName, int returnCode, String msg) throws RemoteException;

  abstract class Stub extends Binder implements IPackageDeleteObserver2 {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
