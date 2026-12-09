package android.accounts;

import android.os.Bundle;

public interface IAccountAuthenticator extends android.os.IInterface {
  void addAccount(IAccountAuthenticatorResponse response, String accountType, String authTokenType,
      String[] requiredFeatures, Bundle options) throws android.os.RemoteException;

  void confirmCredentials(IAccountAuthenticatorResponse response, Account account, Bundle options)
      throws android.os.RemoteException;

  void getAuthToken(IAccountAuthenticatorResponse response, Account account, String authTokenType, Bundle options)
      throws android.os.RemoteException;

  void getAuthTokenLabel(IAccountAuthenticatorResponse response, String authTokenType)
      throws android.os.RemoteException;

  void updateCredentials(IAccountAuthenticatorResponse response, Account account, String authTokenType,
      Bundle options) throws android.os.RemoteException;

  void editProperties(IAccountAuthenticatorResponse response, String accountType) throws android.os.RemoteException;

  void hasFeatures(IAccountAuthenticatorResponse response, Account account, String[] features)
      throws android.os.RemoteException;

  void getAccountRemovalAllowed(IAccountAuthenticatorResponse response, Account account)
      throws android.os.RemoteException;

  void isCredentialsUpdateSuggested(IAccountAuthenticatorResponse response, Account account, String statusToken)
      throws android.os.RemoteException;

  abstract class Stub extends android.os.Binder implements IAccountAuthenticator {
    public Stub() {}

    public static IAccountAuthenticator asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }
  }
}
