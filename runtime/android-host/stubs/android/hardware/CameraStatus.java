package android.hardware;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class CameraStatus {
  public String cameraId;
  public String clientPackage;
  public int deviceId;
  public int status;
  public String[] unavailablePhysicalCameras;
}
