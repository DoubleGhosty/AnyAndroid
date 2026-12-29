package android.hardware;

import android.graphics.SurfaceTexture;
import android.view.SurfaceHolder;
import java.io.IOException;
import java.util.List;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class Camera {
  Camera() {
    throw new RuntimeException("stub");
  }

  public static int getNumberOfCameras() {
    throw new RuntimeException("stub");
  }

  public static void getCameraInfo(int cameraId, CameraInfo cameraInfo) {
    throw new RuntimeException("stub");
  }

  public static Camera open(int cameraId) {
    throw new RuntimeException("stub");
  }

  public final void release() {
    throw new RuntimeException("stub");
  }

  public final native void unlock();

  public final native void lock();

  public final void setPreviewDisplay(SurfaceHolder holder) throws IOException {
    throw new RuntimeException("stub");
  }

  public final native void setPreviewTexture(SurfaceTexture surfaceTexture) throws IOException;

  public final native void startPreview();

  public final void stopPreview() {
    throw new RuntimeException("stub");
  }

  public final void setPreviewCallback(PreviewCallback cb) {
    throw new RuntimeException("stub");
  }

  public final void setOneShotPreviewCallback(PreviewCallback cb) {
    throw new RuntimeException("stub");
  }

  public final void setPreviewCallbackWithBuffer(PreviewCallback cb) {
    throw new RuntimeException("stub");
  }

  public final void addCallbackBuffer(byte[] callbackBuffer) {
    throw new RuntimeException("stub");
  }

  public final void autoFocus(AutoFocusCallback cb) {
    throw new RuntimeException("stub");
  }

  public final void takePicture(ShutterCallback shutter, PictureCallback raw, PictureCallback postview, PictureCallback jpeg) {
    throw new RuntimeException("stub");
  }

  public final native void setDisplayOrientation(int degrees);

  public final void setErrorCallback(ErrorCallback cb) {
    throw new RuntimeException("stub");
  }

  public void setParameters(Parameters params) {
    throw new RuntimeException("stub");
  }

  public Parameters getParameters() {
    throw new RuntimeException("stub");
  }

  public static class CameraInfo {
    public int facing;
    public int orientation;
    public boolean canDisableShutterSound;
  }

  public class Size {
    public int width;
    public int height;

    public Size(int w, int h) {
      throw new RuntimeException("stub");
    }
  }

  public interface PreviewCallback {
    void onPreviewFrame(byte[] data, Camera camera);
  }

  public interface AutoFocusCallback {
    void onAutoFocus(boolean success, Camera camera);
  }

  public interface ShutterCallback {
    void onShutter();
  }

  public interface PictureCallback {
    void onPictureTaken(byte[] data, Camera camera);
  }

  public interface ErrorCallback {
    void onError(int error, Camera camera);
  }

  public class Parameters {
    Parameters() {
      throw new RuntimeException("stub");
    }

    public void set(String key, String value) {
      throw new RuntimeException("stub");
    }

    public String get(String key) {
      throw new RuntimeException("stub");
    }

    public void setPreviewSize(int width, int height) {
      throw new RuntimeException("stub");
    }

    public Size getPreviewSize() {
      throw new RuntimeException("stub");
    }

    public List<Size> getSupportedPreviewSizes() {
      throw new RuntimeException("stub");
    }

    public void setPreviewFormat(int pixel_format) {
      throw new RuntimeException("stub");
    }

    public void setPictureSize(int width, int height) {
      throw new RuntimeException("stub");
    }

    public Size getPictureSize() {
      throw new RuntimeException("stub");
    }

    public void setRotation(int rotation) {
      throw new RuntimeException("stub");
    }

    public void setGpsLatitude(double latitude) {
      throw new RuntimeException("stub");
    }

    public void setGpsLongitude(double longitude) {
      throw new RuntimeException("stub");
    }

    public void setGpsAltitude(double altitude) {
      throw new RuntimeException("stub");
    }

    public void setGpsTimestamp(long timestamp) {
      throw new RuntimeException("stub");
    }

    public void setGpsProcessingMethod(String processing_method) {
      throw new RuntimeException("stub");
    }

    public int getMaxZoom() {
      throw new RuntimeException("stub");
    }

    public void setZoom(int value) {
      throw new RuntimeException("stub");
    }

    public List<String> getSupportedFocusModes() {
      throw new RuntimeException("stub");
    }

    public List<String> getSupportedFlashModes() {
      throw new RuntimeException("stub");
    }

    public List<int[]> getSupportedPreviewFpsRange() {
      throw new RuntimeException("stub");
    }
  }
}
