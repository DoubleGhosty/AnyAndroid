package aa.host;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Notification delegates, in bind-demo (e2e process-notification-delegate): the application lets
 * DeskClock, in its own process, post for it (NotificationManager.setNotificationDelegate, then
 * notifyAsPackage there), and takes it back; before and after, DeskClock is refused. Then the
 * channel groups, live updates and the do-not-disturb access.
 */
public final class NotificationDelegateProbe {
  private NotificationDelegateProbe() {}

  private static final String APP = "com.anyandroid.samples.bind", CLOCK = "com.android.deskclock";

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

  private static Object manager(Object context) {
    return Reflect.call(context, "getSystemService", "notification");
  }

  private static void probe(Object app) throws Exception {
    Object nm = manager(app);
    Object channel = Reflect.newInstance(Reflect.type("android.app.NotificationChannel"), "livraisons", "Livraisons", 3);
    for (String id : new String[] {"pro", "perso"}) {
      Reflect.call(nm, "createNotificationChannelGroup",
          Reflect.newInstance(Reflect.type("android.app.NotificationChannelGroup"), id, "Groupe " + id));
    }
    Reflect.call(channel, "setGroup", "pro");
    Reflect.call(nm, "createNotificationChannel", channel);
    for (Object g : (List<?>) Reflect.call(nm, "getNotificationChannelGroups")) {
      System.out.println("groupe " + Reflect.call(g, "getId") + " : " + ((List<?>) Reflect.call(g, "getChannels")).size() + " canal");
    }
    Object service = Reflect.callStatic(Reflect.type("android.app.NotificationManager"), "getService");
    System.out.println("groupes sans canaux : " + attempt(() -> {
      StringBuilder out = new StringBuilder();
      Object slice = Reflect.call(service, "getNotificationChannelGroupsWithoutChannels", APP);
      for (Object g : (List<?>) Reflect.call(slice, "getList")) {
        out.append(Reflect.call(g, "getId")).append(' ').append(((List<?>) Reflect.call(g, "getChannels")).size()).append(' ');
      }
      return out.toString().trim();
    }));
    System.out.println("groupes d'autrui : "
        + attempt(() -> Reflect.call(service, "getNotificationChannelGroupsWithoutChannels", CLOCK)));

    // DeskClock started for its receiver by the activity in front (PingOtherPackage).
    for (int i = 0; i < 300 && Reflect.callStatic(android.os.ServiceManager.class, "checkService", "aa.debug:" + CLOCK) == null; i++) Thread.sleep(100);
    System.out.println("délégué : " + Reflect.call(nm, "getNotificationDelegate"));
    ProcessDebug.runProbe(CLOCK, Delegate.class.getName());
    System.out.println("sans délégation : " + posted(nm));
    Reflect.call(nm, "setNotificationDelegate", "paquet.absent");
    System.out.println("paquet absent : " + Reflect.call(nm, "getNotificationDelegate"));
    Reflect.call(nm, "setNotificationDelegate", CLOCK);
    System.out.println("délégué : " + Reflect.call(nm, "getNotificationDelegate"));
    Object own = notification(app, "de l'application");
    Reflect.call(nm, "notify", 8, own);
    ProcessDebug.runProbe(CLOCK, Delegate.class.getName());
    System.out.println("avec délégation : " + posted(nm));
    ProcessDebug.runProbe(CLOCK, Canceller.class.getName());
    System.out.println("annulée par le délégué : " + posted(nm));
    Reflect.call(nm, "setNotificationDelegate", (Object) null);
    System.out.println("délégué : " + Reflect.call(nm, "getNotificationDelegate"));
    ProcessDebug.runProbe(CLOCK, Delegate.class.getName());
    System.out.println("délégation reprise : " + posted(nm));

    System.out.println("poser au nom d'autrui : "
        + attempt(() -> Reflect.call(nm, "notifyAsPackage", CLOCK, null, 1, notification(app, "x"))));
    System.out.println("délégué d'autrui : " + attempt(() -> Reflect.call(service, "setNotificationDelegate", CLOCK, APP)));
    System.out.println("lire le délégué d'autrui : " + attempt(() -> Reflect.call(service, "getNotificationDelegate", CLOCK)));
    System.out.println("mises à jour en direct : " + attempt(() -> Reflect.call(nm, "canPostPromotedNotifications")));
    System.out.println("d'autrui : " + attempt(() -> Reflect.call(service, "canBePromoted", CLOCK)));
    System.out.println("accès à Ne pas déranger : " + attempt(() -> Reflect.call(nm, "isNotificationPolicyAccessGranted")));
    System.out.println("d'autrui : " + attempt(() -> Reflect.call(nm, "isNotificationPolicyAccessGrantedForPackage", CLOCK)));
    System.out.println("lier un fournisseur : " + attempt(() -> Reflect.call(service, "requestBindProvider",
        Reflect.newInstance(Reflect.type("android.content.ComponentName"), APP, APP + ".Conditions"))));
    System.out.println("lier celui d'autrui : " + attempt(() -> Reflect.call(service, "requestBindProvider",
        Reflect.newInstance(Reflect.type("android.content.ComponentName"), CLOCK, CLOCK + ".Conditions"))));
  }

  private static Object notification(Object context, String title) {
    Object builder = Reflect.newInstance(Reflect.type("android.app.Notification$Builder"), context, "livraisons");
    Reflect.call(builder, "setSmallIcon", 0x01080093);  // android.R.drawable.stat_notify_sync_noanim
    Reflect.call(builder, "setContentTitle", title);
    return Reflect.call(builder, "build");
  }

  /** What the application sees posted for it, and by whom; the titles say what the delegate was told. */
  private static List<String> posted(Object nm) {
    List<String> out = new ArrayList<>();
    for (Object n : (Object[]) Reflect.call(nm, "getActiveNotifications")) {
      Object extras = Reflect.get(Reflect.call(n, "getNotification"), "extras");
      out.add(Reflect.call(n, "getId") + " « " + Reflect.call(extras, "getCharSequence", "android.title") + " » par "
          + Reflect.call(n, "getOpPkg") + " pour " + Reflect.call(n, "getPackageName") + ", uid de l'application "
          + Reflect.call(n, "getUid").equals(android.os.Process.myUid()));
    }
    return out;
  }

  /** In DeskClock's process: posts for the application, and prints what it was answered. */
  public static final class Delegate {
    private Delegate() {}

    public static Object run(Object app) {
      Object nm = manager(app);
      String can = attempt(() -> Reflect.call(nm, "canNotifyAsPackage", APP));
      System.out.println("  DeskClock, permis : " + can + ", pose : "
          + attempt(() -> Reflect.call(nm, "notifyAsPackage", APP, "colis", 7, notification(app, "permis " + can))));
      System.out.flush();
      return Boolean.FALSE;
    }
  }

  /** In DeskClock's process: cancels the application's own notification, refused, then the one it posted. */
  public static final class Canceller {
    private Canceller() {}

    public static Object run(Object app) {
      Object nm = manager(app);
      System.out.println("  DeskClock, annuler celle de l'application : "
          + attempt(() -> Reflect.call(nm, "cancelAsPackage", APP, null, 8)));
      System.out.println("  DeskClock, annuler la sienne : " + attempt(() -> Reflect.call(nm, "cancelAsPackage", APP, "colis", 7)));
      System.out.flush();
      return Boolean.FALSE;
    }
  }
}
