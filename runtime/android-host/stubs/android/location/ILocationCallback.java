package android.location;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ILocationCallback extends android.os.IInterface {
  void onLocation(Location location) throws android.os.RemoteException;
}
