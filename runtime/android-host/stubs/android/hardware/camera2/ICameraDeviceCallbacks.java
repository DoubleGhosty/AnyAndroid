package android.hardware.camera2;

import android.hardware.camera2.impl.CaptureResultExtras;
import android.hardware.camera2.impl.PhysicalCaptureResultInfo;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ICameraDeviceCallbacks extends android.os.IInterface {
  abstract class Stub extends android.os.Binder implements ICameraDeviceCallbacks {
    public Stub() {}

    public static ICameraDeviceCallbacks asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }

    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void onDeviceError(int errorCode, CaptureResultExtras resultExtras) throws RemoteException;

  void onDeviceIdle() throws RemoteException;

  void onCaptureStarted(CaptureResultExtras resultExtras, long timestamp) throws RemoteException;

  void onResultReceived(CameraMetadataInfo result, CaptureResultExtras resultExtras, PhysicalCaptureResultInfo[] physicalResults) throws RemoteException;

  void onPrepared(int streamId) throws RemoteException;

  void onRepeatingRequestError(long lastFrameNumber, int repeatingRequestId) throws RemoteException;

  void onRequestQueueEmpty() throws RemoteException;

  void onClientSharedAccessPriorityChanged(boolean primaryClient) throws RemoteException;
}
