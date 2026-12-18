package aa.host;

import java.security.MessageDigest;

/**
 * What an application sees of its own signatures (ProcessLauncher --probe): the packages of its
 * uid, then PackageInfo.signatures (GET_SIGNATURES) and PackageInfo.signingInfo
 * (GET_SIGNING_CERTIFICATES: current signers, certificate history, rotation), each certificate as
 * its SHA-256. Google's GmsCore checks itself so (GoogleSignatureVerifier).
 */
public final class SignaturesProbe {
  private SignaturesProbe() {}

  public static void run(Object app) throws Exception {
    Object pm = app.getClass().getMethod("getPackageManager").invoke(app);
    String pkg = (String) app.getClass().getMethod("getPackageName").invoke(app);
    int uid = android.os.Process.myUid();
    String[] names = (String[]) pm.getClass().getMethod("getPackagesForUid", int.class).invoke(pm, uid);
    System.out.println("signatures : uid " + uid + ", paquets " + java.util.Arrays.toString(names));
    java.lang.reflect.Method info = pm.getClass().getMethod("getPackageInfo", String.class, int.class);
    Object a = info.invoke(pm, pkg, 0x40);
    Object[] sigs = (Object[]) a.getClass().getField("signatures").get(a);
    System.out.println("signatures : GET_SIGNATURES " + describe(sigs));
    Object b = info.invoke(pm, pkg, 0x08000000);
    Object si = b.getClass().getField("signingInfo").get(b);
    if (si == null) {
      System.out.println("signatures : GET_SIGNING_CERTIFICATES signingInfo null");
      return;
    }
    Object[] current = (Object[]) si.getClass().getMethod("getApkContentsSigners").invoke(si);
    Object[] history = (Object[]) si.getClass().getMethod("getSigningCertificateHistory").invoke(si);
    boolean multiple = (Boolean) si.getClass().getMethod("hasMultipleSigners").invoke(si);
    boolean past = (Boolean) si.getClass().getMethod("hasPastSigningCertificates").invoke(si);
    System.out.println("signatures : GET_SIGNING_CERTIFICATES signataires " + describe(current) + ", historique "
        + describe(history) + ", plusieurs " + multiple + ", rotation " + past);
  }

  private static String describe(Object[] sigs) throws Exception {
    if (sigs == null) return "null";
    StringBuilder out = new StringBuilder(sigs.length + " [");
    for (Object s : sigs) {
      byte[] der = (byte[]) s.getClass().getMethod("toByteArray").invoke(s);
      byte[] h = MessageDigest.getInstance("SHA-256").digest(der);
      StringBuilder hex = new StringBuilder();
      for (int i = 0; i < 6; i++) hex.append(String.format("%02x", h[i]));
      out.append(" ").append(hex).append("…");
    }
    return out.append(" ]").toString();
  }
}
