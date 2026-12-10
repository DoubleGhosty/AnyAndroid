package android.hardware.display;

public interface IDisplayManagerCallback {
  void onDisplayEvent(int displayId, int event) throws android.os.RemoteException;
}
