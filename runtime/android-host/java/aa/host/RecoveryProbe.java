package aa.host;

import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Arrays;

/**
 * The recovery of the keys (RecoveryController), refused to platform-demo (e2e
 * process-recovery-refused) and answered to Settings, of uid 1000 (process-recovery): the
 * registration of a recovery agent, without a snapshot as the device has no screen lock, and the
 * files of the recovery service's certificates (samples/recovery-certificates).
 */
public final class RecoveryProbe {
  private RecoveryProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        probe(app);
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  private interface Work {
    Object run() throws Exception;
  }

  /** The result of the work, or its exception with the uids of this run left out. */
  static String attempt(Work work) {
    try {
      return String.valueOf(work.run());
    } catch (Throwable t) {
      while ((t instanceof java.lang.reflect.InvocationTargetException || t.getClass() == IllegalStateException.class)
          && t.getCause() != null) {
        t = t.getCause();
      }
      return t.getClass().getSimpleName() + " : "
          + String.valueOf(t.getMessage()).replaceAll("(?i)(uid |user |:|Caller )1\\d{4}\\b", "$1N");
    }
  }

  private static final String NAME = "GoogleCloudKeyVaultServiceV1";

  private static void probe(Object app) throws Exception {
    Object recovery = Reflect.callStatic(Reflect.type("android.security.keystore.recovery.RecoveryController"), "getInstance", app);
    Object service = Reflect.get(recovery, "mBinder");
    System.out.println("instantané : " + attempt(() -> Reflect.call(recovery, "getKeyChainSnapshot")) + ", du service : "
        + attempt(() -> Reflect.call(service, "getKeyChainSnapshot")));
    System.out.println("secrets : " + attempt(() -> Arrays.toString((int[]) Reflect.call(recovery, "getRecoverySecretTypes"))));
    System.out.println("écran verrouillé seul : " + attempt(() -> {
      Reflect.call(recovery, "setRecoverySecretTypes", new int[] {100});  // TYPE_LOCKSCREEN
      return Arrays.toString((int[]) Reflect.call(recovery, "getRecoverySecretTypes"));
    }));
    System.out.println("sans secrets : " + attempt(() -> Reflect.call(service, "setRecoverySecretTypes", (Object) null)));
    System.out.println("serveur : " + attempt(() -> Reflect.call(recovery, "setServerParams", new byte[] {1, 2})));
    Object intent = Reflect.newInstance(Reflect.type("android.content.Intent"), "aa.INSTANTANE");
    Reflect.call(intent, "setPackage", Reflect.call(app, "getPackageName"));
    Object pending = Reflect.callStatic(Reflect.type("android.app.PendingIntent"), "getBroadcast", app, 0, intent, 1 << 26);
    System.out.println("prévenir d'un instantané : " + attempt(() -> Reflect.call(recovery, "setSnapshotCreatedPendingIntent", pending))
        + ", ne plus prévenir : " + attempt(() -> Reflect.call(service, "setSnapshotCreatedPendingIntent", (Object) null)));
    System.out.println("clés : " + attempt(() -> Reflect.call(recovery, "getAliases")) + ", "
        + attempt(() -> Reflect.call(service, "getRecoveryStatus")));

    byte[] cert = file("cert.xml"), sig = file("sig.xml");
    System.out.println("certificats sans signature : " + init(service, NAME, cert, null));
    System.out.println("signature illisible : " + init(service, NAME, cert, "rien".getBytes("UTF-8")));
    System.out.println("racine inconnue : " + init(service, "inconnue", cert, sig));
    System.out.println("garantis par une autre racine : " + init(service, NAME, cert, sig));
    if (android.os.Process.myUid() == 1000) trusted(cert, sig);
  }

  /**
   * The same service, made in this process of uid 1000, whose TrustedRootCertificates also knows the
   * root of the test: the system's own only trusts Google's, whose service signs no file for tests.
   */
  private static void trusted(byte[] cert, byte[] sig) throws Exception {
    Object root = java.security.cert.CertificateFactory.getInstance("X.509")
        .generateCertificate(new java.io.ByteArrayInputStream(file("root.der")));
    Object roots = Reflect.getStatic(Reflect.type("android.security.keystore.recovery.TrustedRootCertificates"),
        "ALL_ROOT_CERTIFICATES");
    Reflect.call(roots, "put", "essai", root);
    Object service = Reflect.newInstance(Reflect.type("aa.host.services.LockSettingsService"), (Object) null);
    byte[] altered = cert.clone();
    altered[altered.length - 1] = ' ';
    System.out.println("racine de confiance, fichier modifié : " + init(service, "essai", altered, sig));
    System.out.println("racine de confiance : " + init(service, "essai", cert, sig));
    System.out.println("la même série : " + init(service, "essai", cert, sig));
    System.out.println("une série plus ancienne : " + init(service, "essai", file("cert-old.xml"), file("sig-old.xml")));
  }

  private static byte[] file(String name) throws java.io.IOException {
    return Files.readAllBytes(Paths.get("/data/local/tmp/recovery-" + name));
  }

  /** The error code of a ServiceSpecificException, without the details of the certificate libraries. */
  private static String init(Object service, String root, byte[] cert, byte[] sig) {
    try {
      Reflect.call(service, "initRecoveryServiceWithSigFile", root, cert, sig);
      return "accepté";
    } catch (Throwable t) {
      Throwable cause = t;
      while (cause.getCause() != null) cause = cause.getCause();
      if (!cause.getClass().getSimpleName().equals("ServiceSpecificException")) {
        return cause.getClass().getSimpleName() + " : " + String.valueOf(cause.getMessage()).replaceAll("1\\d{4}\\b", "N");
      }
      return "erreur " + Reflect.get(cause, "errorCode") + ", " + String.valueOf(cause.getMessage()).replaceAll("@[0-9a-f]+", "@N").trim();
    }
  }
}
