package com.android.internal.widget;

public interface ILockSettings {
  abstract class Stub extends android.os.Binder implements ILockSettings {
    public Stub() {}
  }

  VerifyCredentialResponse checkCredential(LockscreenCredential credential, int userId,
      ICheckCredentialProgressCallback progressCallback);

  VerifyCredentialResponse verifyCredential(LockscreenCredential credential, int userId, int flags);

  VerifyCredentialResponse verifyTiedProfileChallenge(LockscreenCredential credential, int userId, int flags);

  VerifyCredentialResponse verifyGatekeeperPasswordHandle(long gatekeeperPasswordHandle, long challenge, int userId);

  boolean setLockCredential(LockscreenCredential credential, LockscreenCredential savedCredential, int userId);

  int[] getRecoverySecretTypes();

  void setRecoverySecretTypes(int[] secretTypes);

  void initRecoveryServiceWithSigFile(String rootCertificateAlias, byte[] recoveryServiceCertFile,
      byte[] recoveryServiceSigFile);

  android.security.keystore.recovery.KeyChainSnapshot getKeyChainSnapshot();

  void setSnapshotCreatedPendingIntent(android.app.PendingIntent intent);

  void setServerParams(byte[] serverParams);

  void setRecoveryStatus(String alias, int status);

  java.util.Map getRecoveryStatus();
}
