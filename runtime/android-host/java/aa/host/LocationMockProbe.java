package aa.host;

import android.content.Context;
import android.location.Location;
import android.location.LocationRequest;
import android.location.provider.ProviderProperties;
import android.os.SystemClock;

/**
 * The test providers (e2e process-location-mock), as LocationProbe, on a device without a source of location: refused to an
 * application the user has not chosen (MOCK_LOCATION), then a "gps" of its own and one more, their locations marked as such.
 */
public final class LocationMockProbe {
  /** AppOpsManager.OP_MOCK_LOCATION. */
  private static final int MOCK_LOCATION = 58;

  private LocationMockProbe() {}

  public static Object run(Object app) {
    LocationClient.start(() -> check((Context) app));
    return Boolean.FALSE;
  }

  private static void add(Object lm, String name) {
    Reflect.call(lm, "addTestProvider", name,
        new ProviderProperties.Builder().setHasAltitudeSupport(true).setPowerUsage(1).setAccuracy(1).build());
  }

  private static Location here(String provider) {
    Location l = new Location(provider);
    l.setLatitude(LocationClient.LATITUDE);
    l.setLongitude(LocationClient.LONGITUDE);
    l.setAccuracy(3);
    l.setTime(System.currentTimeMillis());
    l.setElapsedRealtimeNanos(SystemClock.elapsedRealtimeNanos());
    return l;
  }

  private static void check(Context context) {
    String pkg = (String) Reflect.call(context, "getPackageName");
    Object lm = LocationClient.manager(context);
    LocationClient.say("sans source : " + Reflect.call(lm, "getAllProviders") + ", déclaré "
        + Reflect.call(Reflect.call(context, "getPackageManager"), "hasSystemFeature", "android.hardware.location"));
    LocationClient.say("non choisie : " + LocationClient.attempt(() -> { add(lm, "gps"); return "accepté"; }));
    ProcessLauncher.appOpFromProbe(pkg, MOCK_LOCATION, 0);
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.COARSE, true);
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, true);
    LocationClient.say("passif : " + LocationClient.attempt(() -> { add(lm, "passive"); return "accepté"; }));
    add(lm, "gps");
    LocationClient client = new LocationClient();
    client.register(lm, "gps", new LocationRequest.Builder(1000).build());
    client.await(10000, () -> !client.told.isEmpty());
    LocationClient.say("ajouté : " + Reflect.call(lm, "getAllProviders") + ", actif " + Reflect.call(lm, "isProviderEnabled", "gps")
        + ", " + client.told());
    Reflect.call(lm, "setTestProviderEnabled", "gps", true);
    client.await(10000, () -> client.told.size() > 1);
    Reflect.call(lm, "setTestProviderLocation", "gps", here("gps"));
    boolean got = client.await(10000, () -> !client.got.isEmpty());
    LocationClient.say("allumé : " + client.told() + ", " + got + " " + LocationClient.describe(client.got.isEmpty() ? null : client.got.get(0))
        + ", dernière " + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")) + ", passif "
        + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "passive")));
    LocationClient.say("incomplète : "
        + LocationClient.attempt(() -> { Reflect.call(lm, "setTestProviderLocation", "gps", new Location("gps")); return "acceptée"; }));
    add(lm, "essai");
    Reflect.call(lm, "removeTestProvider", "gps");
    LocationClient.say("retiré : " + client.told() + ", " + Reflect.call(lm, "getAllProviders") + ", dernière "
        + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")) + " ; " + ProcessLauncher.locationFromProbe());
    LocationClient.say("position d'un absent : "
        + LocationClient.attempt(() -> { Reflect.call(lm, "setTestProviderLocation", "gps", here("gps")); return "acceptée"; }));
    Reflect.call(lm, "removeTestProvider", "essai");
    LocationClient.say("fin : " + Reflect.call(lm, "getAllProviders"));
  }
}
