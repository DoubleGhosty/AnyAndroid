package aa.host.services;

import android.location.Location;
import android.location.LocationRequest;
import java.util.Random;

/**
 * The arithmetic of LocationProviderManager and LocationFudger (e2e host-location), with a clock and a chance of its own,
 * on android.location.Location and LocationRequest of the real framework.
 */
public final class LocationRulesProbe {
  private static long now;

  private LocationRulesProbe() {}

  /** nextGaussian says what it is given. */
  private static final class Chance extends Random {
    double next;

    @Override
    public double nextGaussian() {
      return next;
    }
  }

  private static Location at(double latitude, double longitude, long ms) {
    Location l = new Location("gps");
    l.setLatitude(latitude);
    l.setLongitude(longitude);
    l.setAccuracy(5);
    l.setAltitude(35);
    l.setSpeed(3);
    l.setBearing(90);
    l.setElapsedRealtimeNanos(ms * 1_000_000);
    return l;
  }

  private static String show(Location l) {
    return String.format(java.util.Locale.ROOT, "%.5f, %.5f à %.0f m, altitude %s, vitesse %s, cap %s", l.getLatitude(),
        l.getLongitude(), l.getAccuracy(), aa.host.Reflect.call(l, "hasAltitude"), aa.host.Reflect.call(l, "hasSpeed"),
        aa.host.Reflect.call(l, "hasBearing"));
  }

  private static String served(LocationRequest asked, int level, boolean foreground, boolean exempt) {
    LocationRequest r = LocationProviderManager.served(asked, level, foreground, exempt, 1_800_000);
    return r.getIntervalMillis() + "/" + r.getMinUpdateIntervalMillis() + " qualité " + r.getQuality();
  }

  public static void main(String[] args) {
    Chance chance = new Chance();
    LocationFudger still = new LocationFudger(2000, () -> now, chance);
    Location tower = at(48.8584, 2.2945, 0);
    Location coarse = still.createCoarse(tower);
    System.out.println("brouillée, sans écart : " + show(coarse));
    System.out.println("la même : " + (still.createCoarse(tower) == coarse) + ", déjà brouillée " + (still.createCoarse(coarse) == coarse)
        + ", l'originale intacte " + show(tower));
    // Everything in one cell of the grid gives the same place.
    System.out.println("à 300 m : " + show(still.createCoarse(at(48.8584, 2.2985, 0))));
    chance.next = 4;  // 2000 m to the north and to the east
    still.resetOffsets();
    System.out.println("écart de deux kilomètres : " + show(still.createCoarse(at(48.8584, 2.2945, 1))));
    chance.next = -60;
    now = LocationFudger.OFFSET_UPDATE_INTERVAL_MS - 1;
    System.out.println("avant une heure : " + show(still.createCoarse(at(48.8584, 2.2945, 2))));
    now++;
    System.out.println("après une heure : " + show(still.createCoarse(at(48.8584, 2.2945, 3))));
    chance.next = 0;
    LocationFudger small = new LocationFudger(1, () -> now, chance);
    System.out.println("200 m au moins : " + show(small.createCoarse(tower)));
    System.out.println("au pôle : " + show(still.createCoarse(at(90, 179.9999, 4))));
    Location vague = at(48.8584, 2.2945, 5);
    vague.setAccuracy(9000);
    System.out.println("déjà vague : " + show(still.createCoarse(vague)));

    Location first = at(48.8584, 2.2945, 100_000);
    long[][] steps = {{899, 1000}, {900, 1000}, {539_999, 600_000}, {569_999, 600_000}, {570_000, 600_000}, {0, 0}};
    StringBuilder line = new StringBuilder("intervalle :");
    for (long[] s : steps) {
      line.append(' ').append(s[0]).append('/').append(s[1]).append(' ')
          .append(LocationProviderManager.due(at(48.8584, 2.2945, 100_000 + s[0]), first, s[1], 0));
    }
    System.out.println(line);
    Location far = at(48.8593, 2.2945, 200_000);  // 100 m
    System.out.println("distance : " + Math.round(far.distanceTo(first)) + " m, pour 99 " + LocationProviderManager.due(far, first, 0, 99)
        + ", pour 101 " + LocationProviderManager.due(far, first, 0, 101) + ", la première "
        + LocationProviderManager.due(far, null, 1000, 101));
    System.out.println("insensée : " + LocationProviderManager.due(at(91, 0, 1), null, 0, 0) + " "
        + LocationProviderManager.due(at(0, -181, 1), null, 0, 0) + " "
        + LocationProviderManager.due(at(Double.NaN, 0, 1), null, 0, 0));

    LocationRequest second = new LocationRequest.Builder(1000).setQuality(100).build();
    LocationRequest hour = new LocationRequest.Builder(3_600_000).setQuality(102).build();
    int fine = LocationProviderManager.FINE, rough = LocationProviderManager.COARSE;
    System.out.println("précise devant : " + served(second, fine, true, false) + " ; derrière " + served(second, fine, false, false)
        + " ; exemptée " + served(second, fine, false, true));
    System.out.println("approchée devant : " + served(second, rough, true, false) + " ; derrière " + served(second, rough, false, false)
        + " ; chaque heure " + served(hour, rough, true, false));
  }
}
