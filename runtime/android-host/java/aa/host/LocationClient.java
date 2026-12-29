package aa.host;

import android.content.Context;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationRequest;
import android.os.SystemClock;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** What the probes of the location share: LocationManager of the real framework, and a listener that waits. */
final class LocationClient implements LocationListener {
  static final String FINE = "android.permission.ACCESS_FINE_LOCATION", COARSE = "android.permission.ACCESS_COARSE_LOCATION",
      BACKGROUND = "android.permission.ACCESS_BACKGROUND_LOCATION";
  /** The Eiffel Tower: what AA_HOST_LOCATION says in the tests. */
  static final double LATITUDE = 48.8584, LONGITUDE = 2.2945;

  final List<Location> got = new ArrayList<>();
  final List<String> told = new ArrayList<>();
  long lastAt;

  static void start(Runnable probe) {
    new Thread(() -> {
      try {
        probe.run();
      } catch (Throwable t) {
        System.out.println("position : échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
  }

  static void say(String line) {
    System.out.println("position : " + line);
  }

  static Object manager(Context context) {
    return Reflect.call(context, "getSystemService", "location");
  }

  @Override
  public synchronized void onLocationChanged(Location location) {
    got.add(location);
    lastAt = SystemClock.elapsedRealtime();
    notifyAll();
  }

  @Override
  public synchronized void onProviderEnabled(String provider) {
    told.add(provider + " allumé");
    notifyAll();
  }

  @Override
  public synchronized void onProviderDisabled(String provider) {
    told.add(provider + " éteint");
    notifyAll();
  }

  @Override
  public synchronized void onFlushComplete(int requestCode) {
    told.add("vidé " + requestCode);
    notifyAll();
  }

  interface Condition {
    boolean met();
  }

  /** Whether it is met within `ms`. */
  synchronized boolean await(long ms, Condition c) {
    long end = SystemClock.elapsedRealtime() + ms;
    while (!c.met()) {
      long left = end - SystemClock.elapsedRealtime();
      if (left <= 0) return false;
      try {
        wait(Math.min(left, 100));
      } catch (InterruptedException e) {
        return false;
      }
    }
    return true;
  }

  synchronized void clear() {
    got.clear();
    told.clear();
  }

  /** `n` more locations within `ms`. */
  boolean more(int n, long ms) {
    int from;
    synchronized (this) {
      from = got.size();
    }
    return await(ms, () -> got.size() >= from + n);
  }

  synchronized List<String> told() {
    return new ArrayList<>(told);
  }

  /** Whether nothing has come for `quiet` ms, within `ms`. */
  boolean silent(long quiet, long ms) {
    synchronized (this) {
      lastAt = SystemClock.elapsedRealtime();
    }
    return await(ms, () -> SystemClock.elapsedRealtime() - lastAt >= quiet);
  }

  void register(Object manager, String provider, LocationRequest request) {
    java.util.concurrent.Executor direct = Runnable::run;
    Reflect.call(manager, "requestLocationUpdates", provider, request, direct, this);
  }

  void remove(Object manager) {
    Reflect.call(manager, "removeUpdates", this);
  }

  /** getCurrentLocation, twenty seconds at most; "rien" when it says null. */
  static Object current(Object manager, String provider) {
    Object[] out = {"pas de réponse"};
    CountDownLatch done = new CountDownLatch(1);
    java.util.concurrent.Executor direct = Runnable::run;
    java.util.function.Consumer<Object> consumer = l -> {
      out[0] = l == null ? "rien" : l;
      done.countDown();
    };
    Reflect.call(manager, "getCurrentLocation", provider, new LocationRequest.Builder(0).setDurationMillis(20000).build(), null,
        direct, consumer);
    try {
      done.await(25, TimeUnit.SECONDS);
    } catch (InterruptedException e) {
      return "interrompu";
    }
    return out[0];
  }

  /** What a location is, against the place of the tests; an approximate one is random: only what it must be. */
  static String describe(Object of) {
    if (!(of instanceof Location)) return String.valueOf(of);
    Location l = (Location) of;
    Location place = new Location("");
    place.setLatitude(LATITUDE);
    place.setLongitude(LONGITUDE);
    float metres = l.distanceTo(place);
    long age = l.getElapsedRealtimeAgeMillis();
    boolean altitude = (Boolean) Reflect.call(l, "hasAltitude");
    return l.getProvider() + ", " + (metres < 1 ? "à la tour Eiffel" : metres < 6000 ? "à moins de six kilomètres" : "loin")
        + " à " + Math.round(l.getAccuracy()) + " m près" + (altitude ? ", altitude " + Reflect.call(l, "getAltitude") : "")
        + (l.isMock() ? ", simulée" : "") + (age >= 0 && age < 30000 ? "" : ", âgée de " + age + " ms");
  }

  static String attempt(java.util.concurrent.Callable<?> c) {
    try {
      return describe(c.call());
    } catch (Exception e) {
      Throwable t = e;
      while (t.getCause() != null) t = t.getCause();
      return t.getClass().getSimpleName() + " (" + t.getMessage() + ")";
    }
  }
}
