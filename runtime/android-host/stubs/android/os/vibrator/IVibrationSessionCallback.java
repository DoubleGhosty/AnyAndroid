package android.os.vibrator;

import android.os.IInterface;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IVibrationSessionCallback extends IInterface {
  void onFinished(int status) throws RemoteException;
}
