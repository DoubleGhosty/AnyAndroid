package android.accounts;

import android.os.Bundle;
import android.os.RemoteException;

public interface IAccountManagerResponse extends android.os.IInterface {
  void onResult(Bundle value) throws RemoteException;

  void onError(int errorCode, String errorMessage) throws RemoteException;
}
