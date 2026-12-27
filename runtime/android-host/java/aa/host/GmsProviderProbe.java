package aa.host;

import android.content.Context;
import java.security.Provider;
import java.security.Security;
import javax.net.ssl.SSLContext;

/**
 * Self-test (--probe) of an application on a device with Google Play services: what the client
 * library's ProviderInstaller.installIfNeeded does when there is no Dynamite module, as Gmail
 * calls it before its first HTTPS connection. The code of GmsCore runs in the application's
 * process, from a context of its package, and loads its own Conscrypt library.
 */
public final class GmsProviderProbe {
  private GmsProviderProbe() {}

  public static void run(Object application) throws Exception {
    Context remote = (Context) Reflect.call(application, "createPackageContext", "com.google.android.gms", 3);
    ClassLoader loader = (ClassLoader) Reflect.call(remote, "getClassLoader");
    Class<?> installer = loader.loadClass("com.google.android.gms.common.security.ProviderInstallerImpl");
    for (int i = 0; i < 2; i++) {
      try {
        installer.getMethod("insertProvider", Context.class).invoke(null, remote);
        System.out.println("fournisseur installé");
      } catch (java.lang.reflect.InvocationTargetException e) {
        e.getCause().printStackTrace(System.out);
      }
    }
    Provider first = Security.getProviders()[0];
    System.out.println("premier fournisseur : " + first.getName());
    SSLContext tls = SSLContext.getInstance("TLS");
    tls.init(null, null, null);
    System.out.println("TLS : " + tls.getProvider().getName() + ", " + tls.getSocketFactory().getClass().getName());
  }
}
