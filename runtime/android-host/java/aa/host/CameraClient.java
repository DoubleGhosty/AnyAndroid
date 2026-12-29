package aa.host;

import android.content.AttributionSourceState;
import android.content.res.CameraCompatibilityInfo;
import android.hardware.CameraInfo;
import android.hardware.CameraStatus;
import android.hardware.ICameraService;
import android.hardware.ICameraServiceListener;
import android.hardware.camera2.ICameraDeviceCallbacks;
import android.hardware.camera2.ICameraDeviceUser;
import android.hardware.camera2.impl.CameraMetadataNative;
import android.hardware.camera2.params.SessionConfiguration;
import android.hardware.camera2.utils.ConcurrentCameraIdCombination;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceSpecificException;
import java.util.Map;

/**
 * "media.camera" as an application's process finds it: the system's service (aa.host.services.CameraService), but for the
 * cameras it opens, whose pictures are made in this process, where the queues of its surfaces are ({@link CameraDevice}).
 */
public final class CameraClient extends ICameraService.Stub {
  private static final String NAME = "media.camera";
  private static final CameraClient INSTANCE = new CameraClient();

  private ICameraService remote;

  private CameraClient() {}

  /** Before the application's code: what ServiceManager.getService answers from now on, without asking for the real one. */
  @SuppressWarnings("unchecked")
  static void install() {
    Map<String, IBinder> cache = (Map<String, IBinder>) Reflect.getStatic(Reflect.type("android.os.ServiceManager"), "sCache");
    synchronized (cache) {
      cache.put(NAME, INSTANCE);
    }
  }

  static CameraClient get() {
    return INSTANCE;
  }

  private synchronized ICameraService service() {
    if (remote == null) {
      IBinder binder = (IBinder) Reflect.callStatic(Reflect.type("android.os.ServiceManager"), "rawGetService", NAME);
      if (binder == null) throw new ServiceSpecificException(4 /* ERROR_DISCONNECTED */, "Camera service is currently unavailable");
      remote = ICameraService.Stub.asInterface(binder);
    }
    return remote;
  }

  @Override
  public ICameraDeviceUser connectDevice(ICameraDeviceCallbacks callbacks, String cameraId, int oomScoreOffset,
      int targetSdkVersion, CameraCompatibilityInfo compatInfo, AttributionSourceState attribution, int devicePolicy,
      boolean sharedMode) throws RemoteException {
    CameraDevice device = new CameraDevice(callbacks);
    device.start(service().connectDevice(device.new LeaseCallbacks(), cameraId, oomScoreOffset, targetSdkVersion, compatInfo,
        attribution, devicePolicy, sharedMode));
    return device;
  }

  @Override
  public boolean isSessionConfigurationWithParametersSupported(String cameraId, int targetSdkVersion,
      SessionConfiguration sessionConfiguration, AttributionSourceState attribution, int devicePolicy) throws RemoteException {
    getCameraCharacteristics(cameraId, targetSdkVersion, null, attribution, devicePolicy);  // is there such a camera
    return new CameraDevice(null).isSessionConfigurationSupported(sessionConfiguration);
  }

  @Override
  public int getNumberOfCameras(int type, AttributionSourceState attribution, int devicePolicy) throws RemoteException {
    return service().getNumberOfCameras(type, attribution, devicePolicy);
  }

  @Override
  public CameraInfo getCameraInfo(int cameraId, CameraCompatibilityInfo compatInfo, AttributionSourceState attribution,
      int devicePolicy) throws RemoteException {
    return service().getCameraInfo(cameraId, compatInfo, attribution, devicePolicy);
  }

  @Override
  public CameraStatus[] addListener(ICameraServiceListener listener) throws RemoteException {
    return service().addListener(listener);
  }

  @Override
  public void removeListener(ICameraServiceListener listener) throws RemoteException {
    service().removeListener(listener);
  }

  @Override
  public ConcurrentCameraIdCombination[] getConcurrentCameraIds() throws RemoteException {
    return service().getConcurrentCameraIds();
  }

  @Override
  public CameraMetadataNative getCameraCharacteristics(String cameraId, int targetSdkVersion, CameraCompatibilityInfo compatInfo,
      AttributionSourceState attribution, int devicePolicy) throws RemoteException {
    return service().getCameraCharacteristics(cameraId, targetSdkVersion, compatInfo, attribution, devicePolicy);
  }

  @Override
  public CameraMetadataNative createDefaultRequest(String cameraId, int templateId, AttributionSourceState attribution,
      int devicePolicy) throws RemoteException {
    return service().createDefaultRequest(cameraId, templateId, attribution, devicePolicy);
  }

  @Override
  public String getLegacyParameters(int cameraId) throws RemoteException {
    return service().getLegacyParameters(cameraId);
  }

  @Override
  public boolean isHiddenPhysicalCamera(String cameraId) throws RemoteException {
    return service().isHiddenPhysicalCamera(cameraId);
  }

  @Override
  public void setTorchMode(String cameraId, boolean enabled, IBinder clientBinder, AttributionSourceState attribution,
      int devicePolicy) throws RemoteException {
    service().setTorchMode(cameraId, enabled, clientBinder, attribution, devicePolicy);
  }

  @Override
  public void turnOnTorchWithStrengthLevel(String cameraId, int strengthLevel, IBinder clientBinder,
      AttributionSourceState attribution, int devicePolicy) throws RemoteException {
    service().turnOnTorchWithStrengthLevel(cameraId, strengthLevel, clientBinder, attribution, devicePolicy);
  }

  @Override
  public int getTorchStrengthLevel(String cameraId, AttributionSourceState attribution, int devicePolicy) throws RemoteException {
    return service().getTorchStrengthLevel(cameraId, attribution, devicePolicy);
  }
}
