package android.location.provider;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IProviderRequestListener extends android.os.IInterface {
  void onProviderRequestChanged(String provider, ProviderRequest request) throws android.os.RemoteException;
}
