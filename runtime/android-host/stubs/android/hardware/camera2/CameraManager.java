package android.hardware.camera2;

import android.os.Handler;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class CameraManager {
  public abstract static class AvailabilityCallback {
    public AvailabilityCallback() {}

    public void onCameraAvailable(String cameraId) {}

    public void onCameraUnavailable(String cameraId) {}
  }

  public abstract static class TorchCallback {
    public TorchCallback() {}

    public void onTorchModeUnavailable(String cameraId) {}

    public void onTorchModeChanged(String cameraId, boolean enabled) {}
  }

  public String[] getCameraIdList() throws CameraAccessException {
    throw new RuntimeException("stub");
  }

  public CameraCharacteristics getCameraCharacteristics(String cameraId) throws CameraAccessException {
    throw new RuntimeException("stub");
  }

  public void openCamera(String cameraId, CameraDevice.StateCallback callback, Handler handler) throws CameraAccessException {
    throw new RuntimeException("stub");
  }

  public void setTorchMode(String cameraId, boolean enabled) throws CameraAccessException {
    throw new RuntimeException("stub");
  }

  public void registerAvailabilityCallback(AvailabilityCallback callback, Handler handler) {
    throw new RuntimeException("stub");
  }

  public void unregisterAvailabilityCallback(AvailabilityCallback callback) {
    throw new RuntimeException("stub");
  }

  public void registerTorchCallback(TorchCallback callback, Handler handler) {
    throw new RuntimeException("stub");
  }

  public void unregisterTorchCallback(TorchCallback callback) {
    throw new RuntimeException("stub");
  }
}
