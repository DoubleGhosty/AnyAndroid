package aa.host;

import android.net.Uri;
import java.io.File;

/**
 * Self-test (--probe) of an application on a device with Google Play services: what the client library's DynamiteModule
 * does to load a module the service shares (e2e process-gms-modules). Its provider gives the module's version and the
 * path of the loader, in the service's directory; the loader's code and the module's run in the application.
 */
public final class GmsModulesProbe {
  private GmsModulesProbe() {}

  private static final String DIRECTORY = "/data/user_de/0/com.google.android.gms";

  private static Class<?> load(File apk, String name) throws Exception {
    ClassLoader loader = (ClassLoader) Reflect.newInstance(Class.forName("dalvik.system.DelegateLastClassLoader"),
        apk.getPath(), ClassLoader.getSystemClassLoader());
    return loader.loadClass(name);
  }

  private static void probe(Object application) throws Exception {
    Uri uri = Uri.parse("content://com.google.android.gms.chimera/api/com.google.android.gms.cronet_dynamite");
    Object resolver = Reflect.call(application, "getContentResolver");
    // The modules are laid out by the service's first start: none before that.
    File loader = null;
    for (int i = 0; i < 120 && loader == null; i++) {
      Object cursor = Class.forName("android.content.ContentResolver").getMethod("query", Uri.class, String[].class,
          String.class, String[].class, String.class).invoke(resolver, uri, null, null, null, null);
      if (cursor != null) {
        if ((Boolean) Reflect.call(cursor, "moveToFirst") && (Integer) Reflect.call(cursor, "getInt", 0) > 0) {
          loader = new File((String) Reflect.call(cursor, "getString", 2));
          System.out.println("module cronet_dynamite : version " + Reflect.call(cursor, "getInt", 0) + ", chargeur "
              + loader.getName());
        }
        Reflect.call(cursor, "close");
      }
      if (loader == null) Thread.sleep(500);
    }
    if (loader == null) throw new IllegalStateException("module absent");
    System.out.println("chargeur : " + load(loader, "com.google.android.gms.dynamiteloader.DynamiteLoaderV2").getName());
    for (File directory : loader.getParentFile().getParentFile().listFiles()) {
      File cronet = new File(directory, "CronetDynamite.apk");
      if (cronet.exists()) {
        System.out.println("Cronet : " + load(cronet, "com.google.android.gms.chimera.DynamiteModuleInitializer").getName());
      }
    }
    boolean refused;
    try {
      refused = !new File(loader.getParentFile(), "autre").createNewFile();
    } catch (java.io.IOException e) {
      refused = true;
    }
    System.out.println("écriture refusée " + refused + ", données privées visibles "
        + (new File(DIRECTORY, "databases").exists() || new File(DIRECTORY, "shared_prefs").exists()
            || new File("/data/user/0/com.google.android.gms").exists()));
  }

  public static Object run(Object application) {
    new Thread(() -> {
      try {
        probe(application);
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "modules").start();
    return Boolean.FALSE;
  }
}
