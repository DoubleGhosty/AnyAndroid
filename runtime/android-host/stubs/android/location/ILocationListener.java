package android.location;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ILocationListener extends android.os.IInterface {
  void onLocationChanged(java.util.List<Location> locations, android.os.IRemoteCallback onCompleteCallback) throws android.os.RemoteException;

  void onProviderEnabledChanged(String provider, boolean enabled) throws android.os.RemoteException;

  void onFlushComplete(int requestCode) throws android.os.RemoteException;
}
