package android.permission;

import android.os.IInterface;
import android.os.RemoteException;

public interface IOnPermissionsChangeListener extends IInterface {
  void onPermissionsChanged(int uid, String persistentDeviceId) throws RemoteException;
}
