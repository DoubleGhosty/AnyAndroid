package android.app.appsearch.aidl;

public interface IAppSearchBatchResultCallback {
  void onResult(AppSearchBatchResultParcel result) throws android.os.RemoteException;
  void onSystemError(AppSearchResultParcel result) throws android.os.RemoteException;

  abstract class Stub extends android.os.Binder implements IAppSearchBatchResultCallback {
    public Stub() {}
  }
}
