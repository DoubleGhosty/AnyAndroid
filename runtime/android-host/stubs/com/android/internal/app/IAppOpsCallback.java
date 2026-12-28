package com.android.internal.app;

public interface IAppOpsCallback extends android.os.IInterface {
  abstract class Stub extends android.os.Binder implements IAppOpsCallback {
    public Stub() {}

    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void opChanged(int op, int uid, String packageName, String persistentDeviceId) throws android.os.RemoteException;
}
