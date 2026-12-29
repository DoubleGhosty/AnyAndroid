package android.hardware;

import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ICameraServiceListener extends android.os.IInterface {
  abstract class Stub extends android.os.Binder implements ICameraServiceListener {
    public Stub() {}

    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void onStatusChanged(int status, String cameraId, int deviceId) throws RemoteException;

  void onCameraOpened(String cameraId, String clientPackageId, int deviceId) throws RemoteException;

  void onCameraClosed(String cameraId, int deviceId) throws RemoteException;

  void onCameraAccessPrioritiesChanged() throws RemoteException;
}
