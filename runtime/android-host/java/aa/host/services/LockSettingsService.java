package aa.host.services;

import android.os.Binder;
import com.android.internal.widget.ICheckCredentialProgressCallback;
import com.android.internal.widget.LockscreenCredential;
import com.android.internal.widget.VerifyCredentialResponse;
import java.util.HashMap;
import java.util.Map;

/**
 * The "lock_settings" service (LockSettingsService) of a device whose screen lock is Windows
 * Hello's PIN (DeviceCredential) or none. Windows alone verifies it, in its own prompt: a
 * credential typed in an application, even the right one, is refused here. Its
 * key-value database (LockSettingsStorage) starts empty and lives with the process. Reads and
 * the credential's type need ACCESS_KEYGUARD_SECURE_STORAGE, with LockSettingsService's
 * messages.
 */
public final class LockSettingsService extends com.android.internal.widget.ILockSettings.Stub {
  private static final String SECURE_STORAGE = "android.permission.ACCESS_KEYGUARD_SECURE_STORAGE";
  /** LockPatternUtils.CREDENTIAL_TYPE_NONE, _PIN and PIN_LENGTH_UNAVAILABLE. */
  private static final int CREDENTIAL_TYPE_NONE = -1, CREDENTIAL_TYPE_PIN = 3;
  private static final int PIN_LENGTH_UNAVAILABLE = -1;

  private final PackageService packages;
  private final Map<String, String> storage = new HashMap<>();
  private final RecoveryAgents recovery;

  public LockSettingsService(PackageService packages) {
    this.packages = packages;
    recovery = new RecoveryAgents(packages);
  }

  private boolean hasSecureStorage() {
    int uid = Binder.getCallingUid();
    return uid == 0 || uid == 1000 || packages.checkUidPermission(SECURE_STORAGE, uid) == 0;
  }

  /** checkHavePermission: Context.enforceCallingOrSelfPermission(ACCESS_KEYGUARD_SECURE_STORAGE). */
  private void checkHavePermission() {
    if (!hasSecureStorage()) {
      throw new SecurityException("LockSettingsHave: Neither user " + Binder.getCallingUid()
          + " nor current process has " + SECURE_STORAGE + ".");
    }
  }

  private void checkDatabaseReadPermission(String key, int userId) {
    if (!hasSecureStorage()) {
      throw new SecurityException("uid=" + Binder.getCallingUid() + " needs permission " + SECURE_STORAGE
          + " to read " + key + " for user " + userId);
    }
  }

  private void checkWritePermission() {
    checkHavePermission();
  }

  private static String key(String key, int userId) {
    return userId + "/" + key;
  }

  public synchronized boolean getBoolean(String key, boolean defaultValue, int userId) {
    checkDatabaseReadPermission(key, userId);
    String v = storage.get(key(key, userId));
    return v == null ? defaultValue : v.equals("1") || v.equals("true");
  }

  public synchronized long getLong(String key, long defaultValue, int userId) {
    checkDatabaseReadPermission(key, userId);
    String v = storage.get(key(key, userId));
    if (v == null) return defaultValue;
    try {
      return Long.parseLong(v);
    } catch (NumberFormatException e) {
      return defaultValue;
    }
  }

  public synchronized String getString(String key, String defaultValue, int userId) {
    checkDatabaseReadPermission(key, userId);
    String v = storage.get(key(key, userId));
    return v == null ? defaultValue : v;
  }

  public synchronized void setBoolean(String key, boolean value, int userId) {
    checkWritePermission();
    storage.put(key(key, userId), value ? "1" : "0");
  }

  public synchronized void setLong(String key, long value, int userId) {
    checkWritePermission();
    storage.put(key(key, userId), Long.toString(value));
  }

  public synchronized void setString(String key, String value, int userId) {
    checkWritePermission();
    storage.put(key(key, userId), value);
  }

  public int getCredentialType(int userId) {
    checkHavePermission();
    return DeviceCredential.isSet() ? CREDENTIAL_TYPE_PIN : CREDENTIAL_TYPE_NONE;
  }

  @Override
  public VerifyCredentialResponse checkCredential(LockscreenCredential credential, int userId,
      ICheckCredentialProgressCallback progressCallback) {
    checkHavePermission();
    return VerifyCredentialResponse.fromError();
  }

  @Override
  public VerifyCredentialResponse verifyCredential(LockscreenCredential credential, int userId, int flags) {
    checkHavePermission();
    return VerifyCredentialResponse.fromError();
  }

  @Override
  public VerifyCredentialResponse verifyTiedProfileChallenge(LockscreenCredential credential, int userId, int flags) {
    checkHavePermission();
    return VerifyCredentialResponse.fromError();
  }

  @Override
  public VerifyCredentialResponse verifyGatekeeperPasswordHandle(long gatekeeperPasswordHandle, long challenge, int userId) {
    checkHavePermission();
    return VerifyCredentialResponse.fromError();
  }

  /** The credential is changed in the settings of Windows. */
  @Override
  public boolean setLockCredential(LockscreenCredential credential, LockscreenCredential savedCredential, int userId) {
    checkHavePermission();
    return false;
  }

  public int getPinLength(int userId) {
    checkHavePermission();
    return PIN_LENGTH_UNAVAILABLE;
  }

  /** Whether the device can have one. The user's storage is unlocked from boot all the same (isUserKeyUnlocked). */
  public boolean hasSecureLockScreen() {
    return true;
  }

  // --- Key recovery (RecoveryController; RECOVER_KEYSTORE) ---------------------------------------------

  @Override
  public int[] getRecoverySecretTypes() {
    return recovery.secretTypes();
  }

  @Override
  public void setRecoverySecretTypes(int[] secretTypes) {
    recovery.setSecretTypes(secretTypes);
  }

  @Override
  public void initRecoveryServiceWithSigFile(String rootCertificateAlias, byte[] recoveryServiceCertFile,
      byte[] recoveryServiceSigFile) {
    recovery.initialise(rootCertificateAlias, recoveryServiceCertFile, recoveryServiceSigFile);
  }

  @Override
  public android.security.keystore.recovery.KeyChainSnapshot getKeyChainSnapshot() {
    recovery.requireSnapshot();
    return null;
  }

  @Override
  public void setSnapshotCreatedPendingIntent(android.app.PendingIntent intent) {
    recovery.setSnapshotListener(intent);
  }

  @Override
  public void setServerParams(byte[] serverParams) {
    recovery.setServerParams(serverParams);
  }

  @Override
  public void setRecoveryStatus(String alias, int status) {
    recovery.setStatus(alias);
  }

  @Override
  public Map getRecoveryStatus() {
    return recovery.statuses();
  }
}
