package android.app.appsearch.aidl;

public interface IAppSearchResultCallback {
  void onResult(AppSearchResultParcel result) throws android.os.RemoteException;

  abstract class Stub extends android.os.Binder implements IAppSearchResultCallback {
    public Stub() {}
  }
}
