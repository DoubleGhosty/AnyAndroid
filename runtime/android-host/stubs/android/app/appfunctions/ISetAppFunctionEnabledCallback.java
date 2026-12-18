package android.app.appfunctions;

public interface ISetAppFunctionEnabledCallback {
  void onSuccess() throws android.os.RemoteException;

  void onError(android.os.ParcelableException exception) throws android.os.RemoteException;
}
