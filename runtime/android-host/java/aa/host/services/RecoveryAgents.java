package aa.host.services;

import aa.host.Reflect;
import android.app.PendingIntent;
import android.os.Binder;
import android.os.ServiceSpecificException;
import java.security.cert.CertPath;
import java.security.cert.X509Certificate;
import java.util.Date;
import java.util.HashMap;
import java.util.Map;

/**
 * The recovery agents of the lock settings service (RecoverableKeyStoreManager,
 * android-17.0.0_r1), which back up the keys of a device under its screen lock: what each uid
 * registered (RecoverableKeyStoreDb), kept with the process. The host never learns the secret of the
 * screen lock (Windows Hello keeps it), so no snapshot of the keys is ever made (it takes
 * lockScreenSecretAvailable): the intent that would announce one is kept and never sent. Not done: the recoverable keys (generateKey, importKey) and
 * the recovery sessions.
 */
final class RecoveryAgents {
  private static final String RECOVER_KEYSTORE = "android.permission.RECOVER_KEYSTORE";
  /** RecoveryController's codes. */
  private static final int ERROR_NO_SNAPSHOT_PENDING = 21, ERROR_BAD_CERTIFICATE_FORMAT = 25,
      ERROR_INVALID_CERTIFICATE = 28, ERROR_DOWNGRADE_CERTIFICATE = 29;
  private static final String TRUSTED_ROOTS = "android.security.keystore.recovery.TrustedRootCertificates";
  private static final String DEFAULT_ALIAS = "GoogleCloudKeyVaultServiceV1";
  private static final String TEST_ALIAS = "TEST_ONLY_INSECURE_CERTIFICATE_ALIAS";

  private static final class Agent {
    PendingIntent snapshotListener;
    byte[] serverParams;
    int[] secretTypes = new int[0];
    String rootAlias;
    final Map<String, Long> serials = new HashMap<>();
    final Map<String, CertPath> paths = new HashMap<>();
  }

  private final PackageService packages;
  private final Map<Integer, Agent> agents = new HashMap<>();

  RecoveryAgents(PackageService packages) {
    this.packages = packages;
  }

  /** checkRecoverKeyStorePermission, then the caller's record. Called with this object's lock. */
  private Agent caller() {
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != 1000 && packages.checkUidPermission(RECOVER_KEYSTORE, uid) != 0) {
      throw new SecurityException("Caller " + uid + " doesn't have RecoverKeyStore permission.: Neither user " + uid
          + " nor current process has " + RECOVER_KEYSTORE + ".");
    }
    Agent agent = agents.get(uid);
    if (agent == null) agents.put(uid, agent = new Agent());
    return agent;
  }

  synchronized void setSnapshotListener(PendingIntent intent) {
    caller().snapshotListener = intent;
  }

  /** getKeyChainSnapshot: none is ever pending. */
  synchronized void requireSnapshot() {
    caller();
    throw new ServiceSpecificException(ERROR_NO_SNAPSHOT_PENDING, null);
  }

  synchronized void setServerParams(byte[] params) {
    caller().serverParams = params == null ? null : params.clone();
  }

  synchronized void setSecretTypes(int[] types) {
    Agent agent = caller();
    agent.secretTypes = java.util.Objects.requireNonNull(types, "secretTypes is null").clone();
  }

  synchronized int[] secretTypes() {
    return caller().secretTypes.clone();
  }

  /** The state of each recoverable key of the caller: it cannot have made any. */
  synchronized Map<String, Integer> statuses() {
    caller();
    return new HashMap<>();
  }

  /** setRecoveryStatus: the update of a key that does not exist changes nothing, without an error. */
  synchronized void setStatus(String alias) {
    caller();
    java.util.Objects.requireNonNull(alias, "alias is null");
  }

  /** initRecoveryServiceWithSigFile, then initRecoveryService. */
  synchronized void initialise(String alias, byte[] certFile, byte[] sigFile) {
    Agent agent = caller();
    // TestOnlyInsecureCertificateHelper: Google's service without a name.
    if (alias == null || alias.isEmpty()) alias = DEFAULT_ALIAS;
    java.util.Objects.requireNonNull(certFile, "recoveryServiceCertFile is null");
    java.util.Objects.requireNonNull(sigFile, "recoveryServiceSigFile is null");
    try {
      boolean test = TEST_ALIAS.equals(alias);
      // Null for an unknown name, refused once the signature file is read (getRootCertificate).
      X509Certificate root = (X509Certificate) (test
          ? Reflect.callStatic(Reflect.type(TRUSTED_ROOTS), "getTestOnlyInsecureCertificate")
          : Reflect.callStatic(Reflect.type(TRUSTED_ROOTS), "getRootCertificate", alias));
      @SuppressWarnings("deprecation")
      Date date = test ? new Date(2019 - 1900, 1, 30) : null;  // the test certificates are expired
      RecoveryCertificates.verifySignature(sigFile, certFile, root, date);
      agent.rootAlias = alias;
      RecoveryCertificates file = RecoveryCertificates.parse(certFile);
      Long old = agent.serials.get(alias);
      if (old != null && old >= file.serial && !test) {
        if (old == file.serial) return;
        throw new ServiceSpecificException(ERROR_DOWNGRADE_CERTIFICATE,
            "The cert file serial number is older than the one in database.");
      }
      agent.paths.put(alias, file.randomEndpoint(root, date));
      agent.serials.put(alias, file.serial);
    } catch (RecoveryCertificates.ParsingException e) {
      throw new ServiceSpecificException(ERROR_BAD_CERTIFICATE_FORMAT, e.getMessage());
    } catch (RecoveryCertificates.ValidationException e) {
      throw new ServiceSpecificException(ERROR_INVALID_CERTIFICATE, e.getMessage());
    }
  }
}
