package android.hardware.input;

public interface IInputDevicesChangedListener extends android.os.IInterface {
  void onInputDevicesChanged(int[] deviceIdAndGeneration) throws android.os.RemoteException;
}
