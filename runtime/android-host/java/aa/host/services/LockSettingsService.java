package aa.host.services;

import android.os.Binder;
import java.util.HashMap;
import java.util.Map;

/**
 * The "lock_settings" service (LockSettingsService) of a device whose user has set no screen
 * lock: no credential (CREDENTIAL_TYPE_NONE), no PIN length. Its
 * key-value database (LockSettingsStorage) starts empty and lives with the process. Reads and
 * the credential's type need ACCESS_KEYGUARD_SECURE_STORAGE, with LockSettingsService's
 * messages.
 */
public final class LockSettingsService extends com.android.internal.widget.ILockSettings.Stub {
  private static final String SECURE_STORAGE = "android.permission.ACCESS_KEYGUARD_SECURE_STORAGE";
  /** LockPatternUtils.CREDENTIAL_TYPE_NONE and PIN_LENGTH_UNAVAILABLE. */
  private static final int CREDENTIAL_TYPE_NONE = -1;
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
    return CREDENTIAL_TYPE_NONE;
  }

  public int getPinLength(int userId) {
    checkHavePermission();
    return PIN_LENGTH_UNAVAILABLE;
  }

  /** No credential: the user's storage is unlocked from boot (isUserKeyUnlocked). */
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
