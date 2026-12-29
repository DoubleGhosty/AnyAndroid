package android.location.provider;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IGeocodeCallback extends android.os.IInterface {
  void onError(String error) throws android.os.RemoteException;
}
