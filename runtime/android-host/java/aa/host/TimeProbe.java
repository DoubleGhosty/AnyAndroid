package aa.host;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Proxy;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Executor;
import java.util.concurrent.TimeUnit;

/**
 * The device's clock and time zone as a setup assistant or the date screen of Settings asks for them
 * (android.app.time.TimeManager): refused to an application (e2e process-time), answered to
 * Settings, of uid 1000 (process-time-system).
 */
public final class TimeProbe {
  private TimeProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        probe(Reflect.call(app, "getSystemService", Reflect.type("android.app.time.TimeManager")));
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  private static void say(String what, DeviceAnswersProbe.Work work) {
    System.out.println(what + " : " + DeviceAnswersProbe.attempt(work));
  }

  private static Object time(long offset) {
    return Reflect.newInstance(Reflect.type("android.app.time.UnixEpochTime"), android.os.SystemClock.elapsedRealtime(),
        System.currentTimeMillis() + offset);
  }

  private static void probe(Object times) throws Exception {
    say("fuseau", () -> Reflect.call(times, "getTimeZoneState"));
    say("réglages du fuseau", () -> Reflect.call(times, "getTimeZoneCapabilitiesAndConfig"));
    say("domicile", () -> Reflect.call(times, "getHomeTimeZone"));
    say("confirmé", () -> Reflect.call(times, "confirmTimeZone", "Europe/Paris") + ", un autre "
        + Reflect.call(times, "confirmTimeZone", "Asia/Tokyo"));
    say("choisi", () -> Reflect.call(times, "setManualTimeZone", "Europe/Paris") + ", un autre "
        + Reflect.call(times, "setManualTimeZone", "Asia/Tokyo"));

    say("heure", () -> {
      Object state = Reflect.call(times, "getTimeState");
      long now = (Long) Reflect.call(Reflect.call(state, "getUnixEpochTime"), "getUnixEpochTimeMillis");
      return "celle de l'horloge " + (Math.abs(now - System.currentTimeMillis()) < 5000) + ", à confirmer "
          + Reflect.call(state, "getUserShouldConfirmTime");
    });
    say("réglages de l'heure", () -> Reflect.call(times, "getTimeCapabilitiesAndConfig"));
    say("heure confirmée", () -> Reflect.call(times, "confirmTime", time(0)) + ", une heure plus tard "
        + Reflect.call(times, "confirmTime", time(3_600_000)));
    say("heure choisie", () -> Reflect.call(times, "setManualTime", time(3_600_000)));

    CountDownLatch told = new CountDownLatch(1);
    Class<?> type = Reflect.type("android.app.time.TimeManager$TimeZoneDetectorListener");
    InvocationHandler handler = (proxy, method, args) -> {
      if (method.getName().equals("onChange")) told.countDown();
      return method.getName().equals("hashCode") ? (Object) 1 : method.getName().equals("equals") ? (Object) (proxy == args[0]) : null;
    };
    Object listener = Proxy.newProxyInstance(TimeProbe.class.getClassLoader(), new Class<?>[] {type}, handler);
    say("réglage changé", () -> {
      Reflect.call(times, "addTimeZoneDetectorListener", (Executor) Runnable::run, listener);
      return "automatique refusé " + !(Boolean) Reflect.call(times, "updateTimeZoneConfiguration", zone("setAutoDetectionEnabled"))
          + ", avis de changement d'heure " + Reflect.call(times, "updateTimeZoneConfiguration",
              zone("setTimeZoneOffsetChangeNotificationsEnabled"))
          + ", prévenu " + told.await(2, TimeUnit.SECONDS);
    });
    say("réglages ensuite", () -> Reflect.call(Reflect.call(times, "getTimeZoneCapabilitiesAndConfig"), "getConfiguration"));
  }

  /** A configuration that turns this off. */
  private static Object zone(String setting) {
    Object builder = Reflect.newInstance(Reflect.type("android.app.time.TimeZoneConfiguration$Builder"));
    Reflect.call(builder, setting, false);
    return Reflect.call(builder, "build");
  }
}
