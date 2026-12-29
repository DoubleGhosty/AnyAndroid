package aa.host;

import android.content.Context;
import android.location.Location;
import android.location.LocationRequest;

/**
 * What Windows says of the position (e2e process-location-access, -denied), as LocationProbe. On a journey that Windows
 * ends by a refusal: the distance between two updates, the speed, then the providers off and the listener told. Or refused
 * from the start.
 */
public final class LocationAccessProbe {
  private LocationAccessProbe() {}

  public static Object run(Object app) {
    LocationClient.start(() -> check((Context) app));
    return Boolean.FALSE;
  }

  private static void check(Context context) {
    String pkg = (String) Reflect.call(context, "getPackageName");
    Object lm = LocationClient.manager(context);
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.COARSE, true);
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, true);
    LocationClient client = new LocationClient();
    boolean allowed = (Boolean) Reflect.call(lm, "isProviderEnabled", "gps");
    LocationClient.say("au départ : allumée " + Reflect.call(lm, "isLocationEnabled") + ", fournisseurs "
        + Reflect.call(lm, "getAllProviders") + ", actifs " + Reflect.call(lm, "getProviders", true));
    LocationRequest.Builder every = new LocationRequest.Builder(200).setQuality(100);
    Reflect.call(every, "setMinUpdateDistanceMeters", 300f);
    client.register(lm, "gps", every.build());
    if (allowed) {
      boolean four = client.more(4, 30000);
      boolean apart = true, moving = true;
      synchronized (client) {
        for (int i = 1; i < client.got.size(); i++) {
          Location l = client.got.get(i);
          apart &= l.distanceTo(client.got.get(i - 1)) > 300;
          moving &= Math.abs((Float) Reflect.call(l, "getSpeed") - 157) < 10
              && Math.abs((Float) Reflect.call(l, "getBearing") - 85) < 3;
        }
      }
      LocationClient.say("trajet : " + four + ", plus de 300 m entre deux " + apart + ", vitesse et cap justes " + moving);
    }
    client.await(30000, () -> !client.told.isEmpty());
    LocationClient.say("refusée par Windows : " + client.told() + ", actifs " + Reflect.call(lm, "getProviders", true)
        + ", dernière " + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")) + ", maintenant "
        + LocationClient.attempt(() -> LocationClient.current(lm, "gps")) + " ; " + ProcessLauncher.locationFromProbe());
    client.remove(lm);
  }
}
