package android.os;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IRemoteCallback extends android.os.IInterface {
  void sendResult(Bundle data) throws RemoteException;
}
