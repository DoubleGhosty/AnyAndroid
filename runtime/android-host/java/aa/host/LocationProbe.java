package aa.host;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.location.Location;
import android.location.LocationRequest;
import java.util.ArrayList;
import java.util.List;

/**
 * The location (e2e process-location), run in the process of platform-demo once its activity is in the foreground
 * (ProcessLauncher --probe): LocationManager of the real framework, on a device at the Eiffel Tower (AA_HOST_LOCATION).
 * Without a permission; with the approximate one, then the precise one; the updates and their limits; a pending intent and
 * its cancellation; a client whose process dies; the user's switch; the permission taken back.
 */
public final class LocationProbe {
  private LocationProbe() {}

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

  private static void say(String line) {
    LocationClient.say(line);
  }

  private static String state() {
    return ProcessLauncher.locationFromProbe();
  }

  /** Waits for the state of the service, ten seconds at most. */
  private static String state(String wanted) throws InterruptedException {
    String now = state();
    for (int i = 0; i < 100 && !now.equals(wanted); i++) {
      Thread.sleep(100);
      now = state();
    }
    return now;
  }

  private static LocationRequest.Builder every(long ms) {
    return new LocationRequest.Builder(ms).setQuality(100);
  }

  private static void check(Context context) throws Exception {
    String pkg = (String) Reflect.call(context, "getPackageName");
    Object lm = LocationClient.manager(context);
    Object pm = Reflect.call(context, "getPackageManager");
    say("appareil : " + Reflect.call(lm, "getAllProviders") + ", déclaré "
        + Reflect.call(pm, "hasSystemFeature", "android.hardware.location.gps") + ", allumée "
        + Reflect.call(lm, "isLocationEnabled") + ", géocodeur "
        + Reflect.callStatic(Reflect.type("android.location.Geocoder"), "isPresent"));
    for (Object name : (List<?>) Reflect.call(lm, "getAllProviders")) {
      say(name + " : actif " + Reflect.call(lm, "isProviderEnabled", name) + ", "
          + Reflect.call(lm, "getProviderProperties", name));
    }

    // Without a permission.
    say("sans permission : visibles " + Reflect.call(lm, "getProviders", true) + ", dernière "
        + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")));
    LocationClient client = new LocationClient();
    say("sans permission : écouter "
        + LocationClient.attempt(() -> { client.register(lm, "gps", every(1000).build()); return "accepté"; }));
    say("sans permission : " + state());

    // The approximate one.
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.COARSE, true);
    say("approchée : visibles " + Reflect.call(lm, "getProviders", true) + ", dernière "
        + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")));
    say("approchée : maintenant " + LocationClient.attempt(() -> LocationClient.current(lm, "gps")));
    say("approchée : dernière " + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")));
    client.register(lm, "gps", every(1000).build());
    say("approchée : écouter chaque seconde : " + client.more(1, 10000) + " "
        + LocationClient.describe(client.got.isEmpty() ? null : client.got.get(0)) + " ; " + state());
    client.remove(lm);
    client.clear();

    // The precise one.
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, true);
    for (String provider : new String[] {"gps", "network", "fused"}) {
      say("précise : " + LocationClient.attempt(() -> LocationClient.current(lm, provider)));
    }
    say("sans client : " + state());
    say("inconnu : " + LocationClient.attempt(() -> { client.register(lm, "lune", every(1000).build()); return "accepté"; }));

    // The limits of the updates.
    client.register(lm, "gps", ((LocationRequest.Builder) Reflect.call(every(200), "setMaxUpdates", 3)).build());
    boolean three = client.more(3, 15000);
    say("trois au plus : " + three + ", " + state("aucun client") + ", reçues " + client.got.size());
    client.clear();
    client.register(lm, "gps", ((LocationRequest.Builder) Reflect.call(every(200), "setMinUpdateDistanceMeters", 10f)).build());
    client.more(1, 10000);
    say("dix mètres au moins : encore une sans bouger " + client.more(1, 3000) + ", " + state());
    Reflect.call(lm, "requestFlush", "gps", client, 5);
    client.await(5000, () -> !client.told.isEmpty());
    say("vidage : " + client.told());
    client.remove(lm);
    client.clear();
    client.register(lm, "gps", every(200).setDurationMillis(1500).build());
    say("une seconde et demie : " + client.more(1, 10000) + ", " + state("aucun client"));
    client.clear();

    // The passive provider hears the others.
    LocationClient passive = new LocationClient();
    passive.register(lm, "passive", new LocationRequest.Builder(Long.MAX_VALUE).setMinUpdateIntervalMillis(0).build());
    say("passif seul : " + state());
    client.register(lm, "fused", every(1000).build());
    java.util.function.Supplier<Location> last = () -> passive.got.isEmpty() ? null : passive.got.get(passive.got.size() - 1);
    boolean heard = passive.await(10000, () -> last.get() != null && last.get().getProvider().equals("fused"));
    say("passif : " + heard + " " + LocationClient.describe(last.get()));
    passive.remove(lm);
    client.remove(lm);
    client.clear();

    pending(context, pkg, lm);

    // A client in a process of its own, which ends without a word.
    Intent other = new Intent();
    Reflect.call(other, "setClassName", pkg, "com.anyandroid.samples.platform.OtherClientService");
    Reflect.call(context, "startService", other);
    say("autre processus : " + state("gps : 1 client, 1 actif, toutes les 5000 ms"));
    other.putExtra("fin", true);
    Reflect.call(context, "startService", other);
    say("autre processus mort : " + state("aucun client"));

    // The user's switch.
    List<String> heardOf = new ArrayList<>();
    BroadcastReceiver receiver = new BroadcastReceiver() {
      @Override
      public void onReceive(Context c, Intent intent) {
        boolean mode = intent.getAction().equals("android.location.MODE_CHANGED");
        String extra = mode ? "android.location.extra.LOCATION_ENABLED" : "android.location.extra.PROVIDER_ENABLED";
        Object provider = Reflect.call(intent, "getStringExtra", "android.location.extra.PROVIDER_NAME");
        synchronized (heardOf) {
          heardOf.add((mode ? "position" : provider) + " " + Reflect.call(intent, "getBooleanExtra", extra, false));
        }
      }
    };
    Object filter = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), "android.location.MODE_CHANGED");
    Reflect.call(filter, "addAction", "android.location.PROVIDERS_CHANGED");
    Reflect.call(context, "registerReceiver", receiver, filter, 2);  // RECEIVER_EXPORTED
    client.register(lm, "gps", every(1000).build());
    client.more(1, 10000);
    Object resolver = Reflect.call(context, "getContentResolver");
    Class<?> secure = Reflect.type("android.provider.Settings$Secure");
    Reflect.callStatic(secure, "putInt", resolver, "location_mode", 0);
    client.await(10000, () -> !client.told.isEmpty());
    say("éteinte : " + client.told() + ", allumée " + Reflect.call(lm, "isLocationEnabled") + ", visibles "
        + Reflect.call(lm, "getProviders", true) + ", dernière "
        + LocationClient.attempt(() -> Reflect.call(lm, "getLastKnownLocation", "gps")) + ", maintenant "
        + LocationClient.attempt(() -> LocationClient.current(lm, "gps")) + " ; " + state());
    client.clear();
    Reflect.callStatic(secure, "putInt", resolver, "location_mode", 3);
    boolean back = client.await(10000, () -> !client.told.isEmpty() && !client.got.isEmpty());
    say("rallumée : " + back + " " + client.told() + ", allumée " + Reflect.call(lm, "isLocationEnabled"));
    client.await(10000, () -> heardOf.size() >= 8);
    synchronized (heardOf) {
      say("diffusé : " + heardOf);
    }
    Reflect.call(context, "unregisterReceiver", receiver);

    // The permission taken back while it listens: the approximate one that is left does not do.
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, false);
    String without = state("gps : 1 client, 0 actif, rien");
    client.clear();
    say("retirée : " + without + ", silence " + client.silent(2500, 3000));
    ProcessLauncher.permissionFromProbe(pkg, LocationClient.FINE, true);
    say("rendue : " + client.more(1, 10000) + ", " + state());
    client.remove(lm);
    say("fin : " + state());
  }

  private static void pending(Context context, String pkg, Object lm) throws Exception {
    LocationClient got = new LocationClient();
    BroadcastReceiver receiver = new BroadcastReceiver() {
      @Override
      public void onReceive(Context c, Intent intent) {
        got.onLocationChanged((Location) Reflect.call(intent, "getParcelableExtra", "location"));
      }
    };
    Reflect.call(context, "registerReceiver", receiver,
        Reflect.newInstance(Reflect.type("android.content.IntentFilter"), "sonde.POSITION"), 4);  // RECEIVER_NOT_EXPORTED
    Intent intent = new Intent("sonde.POSITION").setPackage(pkg);
    Object pi = Reflect.callStatic(Reflect.type("android.app.PendingIntent"), "getBroadcast", context, 1, intent, 1 << 25);
    Reflect.call(lm, "requestLocationUpdates", "gps", every(1000).build(), pi);
    say("intention : " + got.more(1, 10000) + " " + LocationClient.describe(got.got.isEmpty() ? null : got.got.get(0)) + " ; "
        + state());
    Reflect.call(pi, "cancel");
    say("intention annulée : " + state("aucun client"));
    say("intention annulée, de nouveau : " + LocationClient.attempt(() -> {
      Reflect.call(lm, "requestLocationUpdates", "gps", every(1000).build(), pi);
      return "sans effet, " + state();
    }));
    Reflect.call(context, "unregisterReceiver", receiver);
  }
}
