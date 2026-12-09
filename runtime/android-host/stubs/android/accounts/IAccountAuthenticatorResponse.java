package android.accounts;

import android.os.Bundle;

public interface IAccountAuthenticatorResponse extends android.os.IInterface {
  void onResult(Bundle value);

  void onRequestContinued();

  void onError(int errorCode, String errorMessage);

  abstract class Stub extends android.os.Binder implements IAccountAuthenticatorResponse {
    public Stub() {}

    @Override
    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
