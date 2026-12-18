package android.app.appfunctions;

public interface IIsAppFunctionEnabledCallback {
  void onSuccess(boolean enabled) throws android.os.RemoteException;

  void onError(android.os.ParcelableException exception) throws android.os.RemoteException;
}
