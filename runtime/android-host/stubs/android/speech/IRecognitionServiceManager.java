package android.speech;

import android.content.ComponentName;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IRecognitionServiceManager extends IInterface {
  void createSession(ComponentName componentName, IBinder clientToken, boolean onDevice,
      IRecognitionServiceManagerCallback callback) throws RemoteException;

  void setTemporaryComponent(ComponentName componentName) throws RemoteException;

  abstract class Stub extends Binder implements IRecognitionServiceManager {
    public Stub() {}

    public static IRecognitionServiceManager asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
