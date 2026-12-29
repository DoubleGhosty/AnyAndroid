package aa.host.services;

import android.location.Location;
import android.os.SystemClock;
import java.security.SecureRandom;
import java.util.Random;
import java.util.function.LongSupplier;

/**
 * What an application that only has the approximate location is given: com.android.server.location.fudger.LocationFudger
 * (android-17.0.0_r1). The position moved by a random offset, which drifts every hour so that it cannot be averaged out,
 * then put on a grid of the accuracy's size; without altitude, speed, bearing nor extras.
 *
 * <p>Not done: the S2 cells sized by the density of the population (LocationFudgerCache), for which the image has no
 * provider; AOSP then uses the grid too.
 */
final class LocationFudger {
  private static final float MIN_ACCURACY_M = 200.0f;
  static final long OFFSET_UPDATE_INTERVAL_MS = 60 * 60 * 1000;
  private static final double NEW_WEIGHT = 0.03;
  private static final double OLD_WEIGHT = Math.sqrt(1 - NEW_WEIGHT * NEW_WEIGHT);
  private static final int METERS_PER_DEGREE_AT_EQUATOR = 111_000;
  private static final double MAX_LATITUDE = 90.0 - (1.0 / METERS_PER_DEGREE_AT_EQUATOR);

  private final float accuracy;
  private final LongSupplier clock;
  private final Random random;
  private double latitudeOffset, longitudeOffset;  // metres
  private long nextUpdate;
  private Location cachedFine, cachedCoarse;

  LocationFudger(float accuracy) {
    this(accuracy, SystemClock::elapsedRealtime, new SecureRandom());
  }

  LocationFudger(float accuracy, LongSupplier clock, Random random) {
    this.accuracy = Math.max(accuracy, MIN_ACCURACY_M);
    this.clock = clock;
    this.random = random;
    resetOffsets();
  }

  synchronized void resetOffsets() {
    latitudeOffset = nextRandomOffset();
    longitudeOffset = nextRandomOffset();
    nextUpdate = clock.getAsLong() + OFFSET_UPDATE_INTERVAL_MS;
  }

  synchronized Location createCoarse(Location fine) {
    if (fine == cachedFine || fine == cachedCoarse) return cachedCoarse;
    updateOffsets();
    Location coarse = new Location(fine);
    coarse.removeBearing();
    coarse.removeSpeed();
    coarse.removeAltitude();
    coarse.setExtras(null);

    double latitude = wrapLatitude(coarse.getLatitude());
    double longitude = wrapLongitude(coarse.getLongitude());
    longitude += wrapLongitude(degreesLongitude(longitudeOffset, latitude));
    latitude += wrapLatitude(degreesLatitude(latitudeOffset));

    double latGranularity = degreesLatitude(accuracy);
    double lonGranularity = degreesLongitude(accuracy, latitude);
    coarse.setLatitude(wrapLatitude(Math.round(latitude / latGranularity) * latGranularity));
    coarse.setLongitude(wrapLongitude(Math.round(longitude / lonGranularity) * lonGranularity));
    coarse.setAccuracy(Math.max(accuracy, coarse.getAccuracy()));
    cachedFine = fine;
    cachedCoarse = coarse;
    return coarse;
  }

  private void updateOffsets() {
    long now = clock.getAsLong();
    if (now < nextUpdate) return;
    latitudeOffset = OLD_WEIGHT * latitudeOffset + NEW_WEIGHT * nextRandomOffset();
    longitudeOffset = OLD_WEIGHT * longitudeOffset + NEW_WEIGHT * nextRandomOffset();
    nextUpdate = now + OFFSET_UPDATE_INTERVAL_MS;
  }

  private double nextRandomOffset() {
    return random.nextGaussian() * (accuracy / 4.0);
  }

  private static double wrapLatitude(double lat) {
    return Math.max(-MAX_LATITUDE, Math.min(MAX_LATITUDE, lat));
  }

  private static double wrapLongitude(double lon) {
    lon %= 360.0;
    if (lon >= 180.0) lon -= 360.0;
    if (lon < -180.0) lon += 360.0;
    return lon;
  }

  private static double degreesLatitude(double metres) {
    return metres / METERS_PER_DEGREE_AT_EQUATOR;
  }

  private static double degreesLongitude(double metres, double latitude) {
    double cos = Math.cos(Math.toRadians(latitude));
    return cos == 0.0 ? 0.0001 : metres / METERS_PER_DEGREE_AT_EQUATOR / cos;
  }
}
