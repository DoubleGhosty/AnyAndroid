package android.hardware.camera2;

import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ICameraOfflineSession extends android.os.IInterface {
  abstract class Stub extends android.os.Binder implements ICameraOfflineSession {
    public Stub() {}

    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void disconnect() throws RemoteException;
}
