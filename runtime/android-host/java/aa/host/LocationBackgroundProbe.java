package aa.host;

import android.content.Context;
import android.content.Intent;
import android.location.LocationRequest;
import android.os.SystemClock;

/**
 * The location behind another screen (e2e process-location-background), as LocationProbe: nothing five seconds after the
 * application has left it; everything with a foreground service of type location; at most every thirty minutes with the
 * permission of the background, or as the setting says.
 */
public final class LocationBackgroundProbe {
  private LocationBackgroundProbe() {}

  public static Object run(Object app) {
    LocationClient.start(() -> {
      try {
        check((Context) app);
      } catch (Exception e) {
        throw new IllegalStateException(e);
      }
    });
    return Boolean.FALSE;
  }

  private static String state(String wanted, long ms) throws InterruptedException {
    long end = SystemClock.elapsedRealtime() + ms;
    String now = ProcessLauncher.locationFromProbe();
    while (!now.equals(wanted) && SystemClock.elapsedRealtime() < end) {
      Thread.sleep(50);
      now = ProcessLauncher.locationFromProbe();
    }
    return now;
  }

  private static void check(Context context) throws Exception {
    String pkg = (String) Reflect.call(context, "getPackageName");
    Object lm = LocationClient.manager(context);
    Object resolver = Reflect.call(context, "getContentResolver");
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.COARSE, true);
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, true);
    LocationClient client = new LocationClient();
    client.register(lm, "gps", new LocationRequest.Builder(1000).setQuality(100).build());
    LocationClient.say("devant : " + client.more(2, 15000) + ", " + ProcessLauncher.locationFromProbe());

    long left = SystemClock.elapsedRealtime();
    ProbeTask.toBack();
    String slow = state("gps : 1 client, 1 actif, toutes les 1800000 ms", 4000);
    String none = state("gps : 1 client, 0 actif, rien", 15000);
    long after = SystemClock.elapsedRealtime() - left;
    client.clear();
    LocationClient.say("derrière : " + slow + " puis " + none + (after >= 4500 && after < 10000 ? " après cinq secondes" : " après " + after + " ms")
        + ", dernière " + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")) + ", maintenant "
        + LocationClient.attempt(() -> LocationClient.current(lm, "gps")) + ", silence " + client.silent(2000, 2500));
    ProbeTask.toFront(context);
    LocationClient.say("revenue : " + client.more(1, 15000) + ", " + state("gps : 1 client, 1 actif, toutes les 1000 ms", 10000));

    // A foreground service of type location.
    Object manager = Reflect.call(context, "getSystemService", "notification");
    Reflect.call(manager, "createNotificationChannel",
        Reflect.newInstance(Reflect.type("android.app.NotificationChannel"), "trajet", "Trajet", 2));
    Object builder = Reflect.newInstance(Reflect.type("android.app.Notification$Builder"), context, "trajet");
    Reflect.call(builder, "setSmallIcon", 17301567);  // android.R.drawable.ic_menu_mylocation
    Intent service = new Intent();
    Reflect.call(service, "setClassName", pkg, "com.anyandroid.samples.platform.TrackService");
    Reflect.call(service, "putExtra", "notification", Reflect.call(builder, "build"));
    Reflect.call(context, "startForegroundService", service);
    Object[] shown = {null};
    client.await(10000, () -> {
      shown[0] = Reflect.call(manager, "getActiveNotifications");
      return java.lang.reflect.Array.getLength(shown[0]) > 0;
    });
    ProbeTask.toBack();
    Thread.sleep(7000);
    LocationClient.say("service au premier plan, sept secondes après : " + client.more(2, 5000) + ", "
        + ProcessLauncher.locationFromProbe());
    Reflect.call(context, "stopService", service);
    LocationClient.say("service arrêté : " + state("gps : 1 client, 0 actif, rien", 15000));

    // The permission of the background.
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.BACKGROUND, true);
    // Asked again when the last one is thirty minutes old: nothing for now.
    LocationClient.say("permission d'arrière-plan : " + state("gps : 1 client, 1 actif, rien", 10000) + ", dernière "
        + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")));
    client.remove(lm);
    Reflect.callStatic(Reflect.type("android.provider.Settings$Global"), "putInt", resolver,
        "location_background_throttle_interval_ms", 500);
    client.clear();
    client.register(lm, "gps", new LocationRequest.Builder(1000).setQuality(100).build());
    LocationClient.say("délai d'arrière-plan réduit : " + client.more(2, 15000) + ", " + ProcessLauncher.locationFromProbe());
    client.remove(lm);
  }
}
