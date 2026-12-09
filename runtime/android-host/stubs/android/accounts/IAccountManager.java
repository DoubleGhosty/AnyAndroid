package android.accounts;

import android.os.Binder;
import android.os.Bundle;
import java.util.Map;

public interface IAccountManager {
  String getPassword(Account account);

  String getUserData(Account account, String key);

  AuthenticatorDescription[] getAuthenticatorTypes(int userId);

  Account[] getAccountsForPackage(String packageName, int uid, String opPackageName);

  Account[] getAccountsByTypeForPackage(String type, String packageName, String opPackageName);

  Account[] getAccountsAsUser(String accountType, int userId, String opPackageName);

  void hasFeatures(IAccountManagerResponse response, Account account, String[] features, int userId,
      String opPackageName);

  void getAccountByTypeAndFeatures(IAccountManagerResponse response, String accountType, String[] features,
      String opPackageName);

  void getAccountsByFeatures(IAccountManagerResponse response, String accountType, String[] features,
      String opPackageName);

  boolean addAccountExplicitly(Account account, String password, Bundle extras, String opPackageName);

  void removeAccountAsUser(IAccountManagerResponse response, Account account, boolean expectActivityLaunch,
      int userId);

  boolean removeAccountExplicitly(Account account);

  void invalidateAuthToken(String accountType, String authToken);

  String peekAuthToken(Account account, String authTokenType);

  void setAuthToken(Account account, String authTokenType, String authToken);

  void setPassword(Account account, String password);

  void clearPassword(Account account);

  void setUserData(Account account, String key, String value);

  void getAuthToken(IAccountManagerResponse response, Account account, String authTokenType,
      boolean notifyOnAuthFailure, boolean expectActivityLaunch, Bundle options);

  void addAccount(IAccountManagerResponse response, String accountType, String authTokenType,
      String[] requiredFeatures, boolean expectActivityLaunch, Bundle options);

  void addAccountAsUser(IAccountManagerResponse response, String accountType, String authTokenType,
      String[] requiredFeatures, boolean expectActivityLaunch, Bundle options, int userId);

  void updateCredentials(IAccountManagerResponse response, Account account, String authTokenType,
      boolean expectActivityLaunch, Bundle options);

  void editProperties(IAccountManagerResponse response, String accountType, boolean expectActivityLaunch);

  void confirmCredentialsAsUser(IAccountManagerResponse response, Account account, Bundle options,
      boolean expectActivityLaunch, int userId);

  boolean accountAuthenticated(Account account);

  void getAuthTokenLabel(IAccountManagerResponse response, String accountType, String authTokenType);

  String getPreviousName(Account account);

  void startAddAccountSession(IAccountManagerResponse response, String accountType, String authTokenType,
      String[] requiredFeatures, boolean expectActivityLaunch, Bundle options);

  void startUpdateCredentialsSession(IAccountManagerResponse response, Account account, String authTokenType,
      boolean expectActivityLaunch, Bundle options);

  void isCredentialsUpdateSuggested(IAccountManagerResponse response, Account account, String statusToken);

  Map getPackagesAndVisibilityForAccount(Account account);

  boolean addAccountExplicitlyWithVisibility(Account account, String password, Bundle extras,
      Map visibility, String opPackageName);

  boolean setAccountVisibility(Account a, String packageName, int newVisibility);

  int getAccountVisibility(Account a, String packageName);

  Map getAccountsAndVisibilityForPackage(String packageName, String accountType);

  void registerAccountListener(String[] accountTypes, String opPackageName);

  void unregisterAccountListener(String[] accountTypes, String opPackageName);

  boolean someUserHasAccount(Account account);

  abstract class Stub extends Binder implements IAccountManager {
    public Stub() {}
  }
}
