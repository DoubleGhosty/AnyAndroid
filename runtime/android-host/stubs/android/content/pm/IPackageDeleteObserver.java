package android.content.pm;

import android.os.IInterface;
import android.os.RemoteException;

public interface IPackageDeleteObserver extends IInterface {
  void packageDeleted(String packageName, int returnCode) throws RemoteException;
}
