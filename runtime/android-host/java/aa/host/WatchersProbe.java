package aa.host;

import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Executor;
import java.util.concurrent.TimeUnit;

/**
 * Accessibility services, role holders and Advanced Protection, as their managers ask for them: in
 * platform-demo (e2e process-watchers), which declares an accessibility service and may read the
 * Advanced Protection mode; in Settings, of uid 1000 (process-watchers-system), which may also
 * watch the roles.
 */
public final class WatchersProbe {
  private WatchersProbe() {}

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

  private static final String LISTENER = "android.app.role.OnRoleHoldersChangedListener";

  private static void probe(Object app) throws Exception {
    Object am = Reflect.call(app, "getSystemService", "accessibility");
    for (Object info : (List<?>) Reflect.call(am, "getInstalledAccessibilityServiceList")) {
      Object service = Reflect.get(Reflect.call(info, "getResolveInfo"), "serviceInfo");
      if (!Reflect.call(app, "getPackageName").equals(Reflect.get(service, "packageName"))) continue;
      System.out.println("service d'accessibilité installé : " + Reflect.call(info, "getId"));
    }
    System.out.println("activés : " + attempt(() -> Reflect.call(am, "getEnabledAccessibilityServiceList", -1)));
    Object service = Reflect.get(am, "mService");
    System.out.println("installés pour l'utilisateur 10 : " + attempt(() -> size(
        Reflect.call(Reflect.call(service, "getInstalledAccessibilityServiceList", 10), "getList"))));
    System.out.println("activés pour l'utilisateur 10 : "
        + attempt(() -> size(Reflect.call(service, "getEnabledAccessibilityServiceList", -1, 10))));

    Object roles = Reflect.call(app, "getSystemService", "role");
    System.out.println("navigateur : " + attempt(() -> Reflect.call(roles, "getBrowserRoleHolder", 0))
        + ", de l'utilisateur 10 : " + attempt(() -> Reflect.call(roles, "getBrowserRoleHolder", 10)));
    Object listener = proxy(LISTENER, (method, args) -> System.out.println("rôle changé"));
    Object user = Reflect.callStatic(Reflect.type("android.os.UserHandle"), "of", 0);
    Executor direct = Runnable::run;
    System.out.println("suivre les rôles : " + attempt(() ->
        Reflect.call(roles, "addOnRoleHoldersChangedListenerAsUser", direct, listener, user)));
    System.out.println("ne plus les suivre : " + attempt(() ->
        Reflect.call(roles, "removeOnRoleHoldersChangedListenerAsUser", listener, user)));

    Object protection = Reflect.call(app, "getSystemService", "advanced_protection");
    CountDownLatch told = new CountDownLatch(1);
    StringBuilder mode = new StringBuilder();
    Object callback = proxy("android.security.advancedprotection.AdvancedProtectionManager$Callback", (method, args) -> {
      mode.append(method).append(' ').append(args[0]);
      told.countDown();
    });
    System.out.println("suivre la protection avancée : "
        + attempt(() -> Reflect.call(protection, "registerAdvancedProtectionCallback", direct, callback)));
    boolean called = told.await(5, TimeUnit.SECONDS);
    System.out.println("prévenu : " + (called ? mode : "non"));
    System.out.println("ne plus la suivre : "
        + attempt(() -> Reflect.call(protection, "unregisterAdvancedProtectionCallback", callback)));
  }

  private static int size(Object list) {
    return ((List<?>) list).size();
  }

  private interface Called {
    void with(String method, Object[] args);
  }

  private static Object proxy(String type, Called called) {
    Class<?> c = Reflect.type(type);
    return java.lang.reflect.Proxy.newProxyInstance(WatchersProbe.class.getClassLoader(), new Class<?>[] {c}, (p, m, args) -> {
      if (m.getDeclaringClass() == Object.class) {
        return m.getName().equals("hashCode") ? (Object) System.identityHashCode(p)
            : m.getName().equals("equals") ? (Object) (p == args[0]) : c.getSimpleName();
      }
      called.with(m.getName(), args);
      return null;
    });
  }
}
