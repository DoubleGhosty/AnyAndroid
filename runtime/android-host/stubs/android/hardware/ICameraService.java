package android.hardware;

import android.content.AttributionSourceState;
import android.content.res.CameraCompatibilityInfo;
import android.hardware.camera2.ICameraDeviceCallbacks;
import android.hardware.camera2.ICameraDeviceUser;
import android.hardware.camera2.impl.CameraMetadataNative;
import android.hardware.camera2.params.SessionConfiguration;
import android.hardware.camera2.utils.ConcurrentCameraIdCombination;
import android.os.IBinder;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ICameraService extends android.os.IInterface {
  abstract class Stub extends android.os.Binder implements ICameraService {
    public Stub() {}

    public static ICameraService asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }

    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  int getNumberOfCameras(int type, AttributionSourceState attribution, int devicePolicy) throws RemoteException;

  CameraInfo getCameraInfo(int cameraId, CameraCompatibilityInfo compatInfo, AttributionSourceState attribution, int devicePolicy) throws RemoteException;

  ICameraDeviceUser connectDevice(ICameraDeviceCallbacks callbacks, String cameraId, int oomScoreOffset, int targetSdkVersion,
      CameraCompatibilityInfo compatInfo, AttributionSourceState attribution, int devicePolicy, boolean sharedMode) throws RemoteException;

  CameraStatus[] addListener(ICameraServiceListener listener) throws RemoteException;

  ConcurrentCameraIdCombination[] getConcurrentCameraIds() throws RemoteException;

  void removeListener(ICameraServiceListener listener) throws RemoteException;

  CameraMetadataNative getCameraCharacteristics(String cameraId, int targetSdkVersion, CameraCompatibilityInfo compatInfo,
      AttributionSourceState attribution, int devicePolicy) throws RemoteException;

  String getLegacyParameters(int cameraId) throws RemoteException;

  void setTorchMode(String cameraId, boolean enabled, IBinder clientBinder, AttributionSourceState attribution, int devicePolicy) throws RemoteException;

  void turnOnTorchWithStrengthLevel(String cameraId, int strengthLevel, IBinder clientBinder, AttributionSourceState attribution, int devicePolicy) throws RemoteException;

  int getTorchStrengthLevel(String cameraId, AttributionSourceState attribution, int devicePolicy) throws RemoteException;

  CameraMetadataNative createDefaultRequest(String cameraId, int templateId, AttributionSourceState attribution, int devicePolicy) throws RemoteException;

  boolean isSessionConfigurationWithParametersSupported(String cameraId, int targetSdkVersion,
      SessionConfiguration sessionConfiguration, AttributionSourceState attribution, int devicePolicy) throws RemoteException;

  boolean isHiddenPhysicalCamera(String cameraId) throws RemoteException;
}
