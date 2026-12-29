package android.hardware.camera2;

import android.os.Handler;
import android.view.Surface;
import java.util.List;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public abstract class CameraDevice implements AutoCloseable {
  public abstract static class StateCallback {
    public StateCallback() {}

    public abstract void onOpened(CameraDevice camera);

    public void onClosed(CameraDevice camera) {}

    public abstract void onDisconnected(CameraDevice camera);

    public abstract void onError(CameraDevice camera, int error);
  }

  public abstract String getId();

  public abstract void createCaptureSession(List<Surface> outputs, CameraCaptureSession.StateCallback callback, Handler handler)
      throws CameraAccessException;

  public abstract CaptureRequest.Builder createCaptureRequest(int templateType) throws CameraAccessException;

  @Override
  public abstract void close();
}
