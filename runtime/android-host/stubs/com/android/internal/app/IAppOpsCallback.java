package com.android.internal.app;

public interface IAppOpsCallback extends android.os.IInterface {
  void opChanged(int op, int uid, String packageName, String persistentDeviceId) throws android.os.RemoteException;
}
