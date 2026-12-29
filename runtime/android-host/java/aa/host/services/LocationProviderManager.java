package aa.host.services;

import android.app.PendingIntent;
import android.content.Intent;
import android.location.Location;
import android.location.LocationRequest;
import android.location.LocationResult;
import android.location.provider.IProviderRequestListener;
import android.location.provider.ProviderProperties;
import android.location.provider.ProviderRequest;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.SystemClock;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CopyOnWriteArrayList;

/**
 * One provider of locations and its clients: com.android.server.location.provider.LocationProviderManager, its
 * ListenerMultiplexer, MockableLocationProvider and PassiveLocationProviderManager (android-17.0.0_r1), for one user.
 *
 * <p>A client is active while it is permitted and the provider enabled. The provider is asked for the shortest interval of
 * the active ones; each location then goes through the client's own interval and distance, the fudger if it only has the
 * approximate permission, and its app op, noted at every delivery. A client in the background asks at most every thirty
 * minutes, an approximate one every ten.
 *
 * <p>The state of all the managers is under LOCK. Clients are called without it, on the service's thread, in order; what is
 * queued for one that has gone, or lost its permission, is dropped.
 *
 * <p>Not done: the requests that ignore the settings (emergencies, ADAS), whose allow lists are empty here; the battery
 * saver's modes; the altitude above the sea level; the throttling of a device that does not move; the wake locks.
 */
final class LocationProviderManager {
  static final Object LOCK = new Object();

  static final String PASSIVE = "passive", GPS = "gps", NETWORK = "network", FUSED = "fused";
  /** LocationPermissions.PERMISSION_COARSE, PERMISSION_FINE. */
  static final int COARSE = 1, FINE = 2;
  /** AppOpsManager.OP_COARSE_LOCATION, OP_FINE_LOCATION, OP_MONITOR_LOCATION, OP_MONITOR_HIGH_POWER_LOCATION. */
  static final int OP_COARSE = 0, OP_FINE = 1, OP_MONITOR = 41, OP_MONITOR_HIGH_POWER = 42;

  private static final long MIN_COARSE_INTERVAL_MS = 10 * 60 * 1000;
  private static final long MAX_HIGH_POWER_INTERVAL_MS = 5 * 60 * 1000;
  private static final long MAX_CURRENT_LOCATION_AGE_MS = 30 * 1000;
  private static final long MAX_GET_CURRENT_LOCATION_TIMEOUT_MS = 30 * 1000;
  private static final float FASTEST_INTERVAL_JITTER_PERCENTAGE = .10f;
  private static final int MAX_FASTEST_INTERVAL_JITTER_MS = 30 * 1000;
  private static final long MIN_REQUEST_DELAY_MS = 30 * 1000;
  /** Settings.Secure.LOCATION_COARSE_ACCURACY by default. */
  private static final float COARSE_ACCURACY_M = 2000.0f;
  /** LocationRequest.PASSIVE_INTERVAL and ProviderRequest.INTERVAL_DISABLED; QUALITY_HIGH_ACCURACY, QUALITY_LOW_POWER. */
  private static final long PASSIVE_INTERVAL = Long.MAX_VALUE;
  static final int QUALITY_HIGH_ACCURACY = 100, QUALITY_LOW_POWER = 104;
  /** ProviderProperties.POWER_USAGE_HIGH. */
  private static final int POWER_USAGE_HIGH = 3;
  /** LocationManager.DELIVER_HISTORICAL_LOCATIONS. */
  private static final long DELIVER_HISTORICAL_LOCATIONS = 73144566L;
  /** Intent.FLAG_RECEIVER_REGISTERED_ONLY, FLAG_RECEIVER_FOREGROUND. */
  static final int BROADCAST_FLAGS = 0x40000000 | 0x10000000;

  /** CallerIdentity. */
  static final class Identity {
    final int uid, pid;
    final String packageName, attributionTag;

    Identity(int uid, int pid, String packageName, String attributionTag) {
      this.uid = uid;
      this.pid = pid;
      this.packageName = java.util.Objects.requireNonNull(packageName);
      this.attributionTag = attributionTag;
    }
  }

  /** LocationTransport and ProviderTransport; a RemoteException ends the registration. */
  interface Transport {
    void location(Location location) throws RemoteException;

    void enabled(String provider, boolean enabled) throws RemoteException;

    void flushed(int requestCode) throws RemoteException;

    /** Runs `gone` when the client dies or cancels; false if it already has. */
    boolean watch(Runnable gone);

    void unwatch();
  }

  /** MockLocationProvider. */
  private static final class Mock {
    final ProviderProperties properties;
    final Identity identity;
    boolean allowed;

    Mock(ProviderProperties properties, Identity identity) {
      this.properties = properties;
      this.identity = identity;
    }
  }

  final String name;
  private final LocationService service;
  private final LocationProviderManager passive;  // null for the passive one
  private final LocationFudger fudger = new LocationFudger(COARSE_ACCURACY_M);
  private final Map<Object, Registration> registrations = new LinkedHashMap<>();
  private final List<IProviderRequestListener> requestListeners = new CopyOnWriteArrayList<>();

  private final ProviderProperties real;  // null: no provider but a mock one
  private boolean realAllowed;
  private Mock mock;
  private Boolean enabled;  // null before it is known
  private boolean stopped;
  private Location lastFine, lastCoarse;

  private static final ProviderRequest NOTHING = new ProviderRequest.Builder().build();
  private ProviderRequest merged;  // null: no active client
  private ProviderRequest current = NOTHING;
  private Runnable delayed;
  private long lastFix;  // elapsedRealtime of the last location of the host given to this provider; 0: none for this request

  LocationProviderManager(LocationService service, String name, ProviderProperties real, boolean allowed,
      LocationProviderManager passive) {
    this.service = service;
    this.name = name;
    this.real = real;
    this.realAllowed = allowed;
    this.passive = passive;
    synchronized (LOCK) {
      enabledChanged();
    }
  }

  // --- The provider -----------------------------------------------------------------------------------------------

  boolean hasProvider() {
    return mock != null || real != null;
  }

  ProviderProperties properties() {
    synchronized (LOCK) {
      return mock != null ? mock.properties : real;
    }
  }

  boolean isEnabled() {
    synchronized (LOCK) {
      return enabled;
    }
  }

  /** getProviderIdentity: the host's providers are the system's. */
  String providerPackage() {
    synchronized (LOCK) {
      return mock != null ? mock.identity.packageName : real != null ? "android" : null;
    }
  }

  /** With LOCK. AbstractLocationProvider.setAllowed of the real provider. */
  void setRealAllowed(boolean allowed) {
    if (real == null || realAllowed == allowed) return;
    realAllowed = allowed;
    enabledChanged();
  }

  void setMock(ProviderProperties properties, Identity identity) {
    if (passive == null) throw new IllegalArgumentException("Cannot mock the passive provider");
    synchronized (LOCK) {
      mock = new Mock(properties, identity);
      sourceChanged();
    }
  }

  void removeMock() {
    if (passive == null) return;
    synchronized (LOCK) {
      mock = null;
      sourceChanged();
      if (lastFine != null && lastFine.isMock()) lastFine = null;
      if (lastCoarse != null && lastCoarse.isMock()) lastCoarse = null;
      fudger.resetOffsets();
    }
  }

  private void sourceChanged() {
    lastFix = 0;
    enabledChanged();
    for (Registration r : all()) r.requestChanged();
    service.updateHost();
  }

  void setMockAllowed(boolean allowed) {
    synchronized (LOCK) {
      requireMock();
      mock.allowed = allowed;
      enabledChanged();
    }
  }

  void setMockLocation(Location l) {
    synchronized (LOCK) {
      requireMock();
      Location location = new Location(l);
      location.setMock(true);
      try {
        LocationResult.wrap(java.util.Collections.singletonList(location)).validate();
      } catch (LocationResult.BadLocationException e) {
        throw new IllegalArgumentException(e);
      }
      report(location);
    }
  }

  private void requireMock() {
    if (mock == null) throw new IllegalArgumentException(name + " provider is not a test provider");
  }

  /** stopManager, for one that only had a mock provider. */
  void stop() {
    synchronized (LOCK) {
      stopped = true;
      enabledChanged();
      for (Registration r : all()) end(r, true);
      update();
      requestListeners.clear();
    }
  }

  void addRequestListener(IProviderRequestListener listener) {
    requestListeners.add(listener);
  }

  void removeRequestListener(IProviderRequestListener listener) {
    requestListeners.removeIf(l -> l.asBinder().equals(listener.asBinder()));
  }

  /** With LOCK. What the host is asked for this provider; null: nothing. */
  ProviderRequest hostRequest() {
    return passive == null || real == null || mock != null || !current.isActive() ? null : current;
  }

  /** With LOCK. */
  boolean hasRegistrations() {
    return !registrations.isEmpty();
  }

  /** With LOCK. dump, without a location. */
  void describe(StringBuilder out) {
    if (registrations.isEmpty()) return;
    int active = 0;
    for (Registration r : registrations.values()) if (r.active) active++;
    out.append(out.length() == 0 ? "" : " ; ").append(name).append(" : ").append(registrations.size()).append(" client, ")
        .append(active).append(" actif, ").append(!current.isActive() ? "rien" : "toutes les " + current.getIntervalMillis() + " ms");
  }

  /** With LOCK. A location of the host, at the pace this provider is asked. */
  void hostLocation(Location location) {
    ProviderRequest request = hostRequest();
    if (request == null) return;
    long at = location.getElapsedRealtimeMillis();
    if (lastFix != 0 && at - lastFix < request.getIntervalMillis() - jitter(request.getIntervalMillis())) return;
    lastFix = at;
    report(location);
  }

  // --- Enabled ----------------------------------------------------------------------------------------------------

  /** With LOCK. onEnabledChanged: the provider allows it and the user's location is on. */
  void enabledChanged() {
    boolean allowed = mock != null ? mock.allowed : real != null && realAllowed;
    boolean now = !stopped && allowed && service.locationOn();
    Boolean was = enabled;
    if (was != null && was == now) return;
    enabled = now;
    if (!now) lastFine = lastCoarse = null;
    if (was != null) {
      if (passive != null) {
        service.broadcast(new Intent("android.location.PROVIDERS_CHANGED")
            .putExtra("android.location.extra.PROVIDER_NAME", name)
            .putExtra("android.location.extra.PROVIDER_ENABLED", now).addFlags(BROADCAST_FLAGS));
      }
      for (Registration r : all()) r.tellEnabled(now);
    }
    for (Registration r : all()) refresh(r);
    update();
  }

  // --- The last location --------------------------------------------------------------------------------------------

  /** With LOCK. getLastLocationUnsafe: not yet fudged. */
  private Location last(int level, long maximumAgeMs) {
    Location l = level == FINE ? lastFine : lastCoarse;
    return l == null || l.getElapsedRealtimeAgeMillis() > maximumAgeMs ? null : l;
  }

  private void setLast(Location location) {
    if (!enabled) return;
    if (lastFine == null || location.getElapsedRealtimeNanos() > lastFine.getElapsedRealtimeNanos()) lastFine = location;
    // calculateNextCoarse: an approximate client cannot follow the moves.
    if (lastCoarse == null
        || location.getElapsedRealtimeMillis() - MIN_COARSE_INTERVAL_MS > lastCoarse.getElapsedRealtimeMillis()) {
      lastCoarse = location;
    }
  }

  Location getLastLocation(Identity identity, int level) {
    synchronized (LOCK) {
      if (!enabled) return null;
      Location l = last(level, Long.MAX_VALUE);
      if (l == null || !service.note(op(level), identity)) return null;
      return new Location(level == FINE ? l : fudger.createCoarse(l));
    }
  }

  void injectLast(Location location) {
    synchronized (LOCK) {
      if (enabled && last(FINE, Long.MAX_VALUE) == null) setLast(location);
    }
  }

  // --- The clients --------------------------------------------------------------------------------------------------

  static int op(int level) {
    return level == FINE ? OP_FINE : OP_COARSE;
  }

  private static long jitter(long interval) {
    return Math.min((long) (FASTEST_INTERVAL_JITTER_PERCENTAGE * interval), MAX_FASTEST_INTERVAL_JITTER_MS);
  }

  /** acceptLocationChange: whether a client that last had `previous` (or null) is due this one. */
  static boolean due(Location location, Location previous, long minIntervalMs, float minDistanceM) {
    double latitude = location.getLatitude(), longitude = location.getLongitude();
    if (!(latitude >= -90 && latitude <= 90 && longitude >= -180 && longitude <= 180)) return false;
    if (previous == null) return true;
    long delta = location.getElapsedRealtimeMillis() - previous.getElapsedRealtimeMillis();
    if (delta < minIntervalMs - jitter(minIntervalMs)) return false;
    return !(minDistanceM > 0.0) || location.distanceTo(previous) > minDistanceM;
  }

  /** calculateProviderLocationRequest: what a client is served of what it asked. */
  static LocationRequest served(LocationRequest asked, int level, boolean foreground, boolean exempt,
      long backgroundIntervalMs) {
    LocationRequest.Builder b = new LocationRequest.Builder(asked);
    if (level < FINE) {
      b.setQuality(QUALITY_LOW_POWER);
      if (asked.getIntervalMillis() < MIN_COARSE_INTERVAL_MS) b.setIntervalMillis(MIN_COARSE_INTERVAL_MS);
      if (asked.getMinUpdateIntervalMillis() < MIN_COARSE_INTERVAL_MS) b.setMinUpdateIntervalMillis(MIN_COARSE_INTERVAL_MS);
    }
    if (asked.isLocationSettingsIgnored()) b.setLocationSettingsIgnored(false);
    if (!exempt && !foreground) b.setIntervalMillis(Math.max(asked.getIntervalMillis(), backgroundIntervalMs));
    return b.build();
  }

  final class Registration {
    final Object key;
    final Identity identity;
    final int level;
    private final LocationRequest asked;
    private final Transport transport;
    private final boolean once;  // getCurrentLocation

    // With LOCK.
    private boolean registered, active, permitted, foreground;
    private boolean cut;       // what is queued for it is dropped
    private boolean finished;  // it has had all its locations: the last ones are queued
    private LocationRequest request;
    private Location last;
    private int delivered;
    private long expiration = Long.MAX_VALUE;
    private Runnable expire;
    private boolean monitored, highPower;

    Registration(Object key, Identity identity, int level, LocationRequest asked, Transport transport, boolean once) {
      this.key = key;
      this.identity = identity;
      this.level = level;
      this.asked = asked;
      this.request = asked;
      this.transport = transport;
      this.once = once;
    }

    private void start() {
      registered = true;
      permitted = service.permitted(level, identity);
      foreground = ForegroundUids.important(identity.uid);
      request = compute();
      if (!transport.watch(this::gone)) {
        end(this, true);
        return;
      }
      long now = SystemClock.elapsedRealtime();
      expiration = asked.getExpirationRealtimeMs(now);
      if (expiration <= now) {
        expired();
      } else if (expiration < Long.MAX_VALUE) {
        expire = () -> {
          synchronized (LOCK) {
            expired();
            update();
          }
        };
        service.handler.postDelayed(expire, expiration - now);
      }
      if (registered && !once && !enabled) tellEnabled(false);
    }

    private void expired() {
      if (!registered) return;
      if (once) finish(null);
      else end(this, true);
    }

    /** The client has died, or has canceled. */
    private void gone() {
      synchronized (LOCK) {
        end(this, true);
        update();
      }
    }

    private LocationRequest compute() {
      return served(asked, level, foreground, foreground || service.isThrottlingExempt(identity), service.backgroundIntervalMs());
    }

    private void requestChanged() {
      request = compute();
      highPowerChanged();
    }

    private void permissionChanged() {
      permitted = service.permitted(level, identity);
    }

    private void foregroundChanged() {
      boolean now = ForegroundUids.important(identity.uid);
      if (now == foreground) return;
      foreground = now;
      requestChanged();
    }

    private void onActive() {
      if (!asked.isHiddenFromAppOps()) monitored = service.startOp(OP_MONITOR, identity);
      highPowerChanged();
      if (once) {
        Location l = last(level, MAX_CURRENT_LOCATION_AGE_MS);
        if (l != null) accept(l);
      } else if (service.changeEnabled(DELIVER_HISTORICAL_LOCATIONS, identity.uid)) {
        long age = request.getIntervalMillis();
        if (last != null) age = Math.min(age, last.getElapsedRealtimeAgeMillis() - 1);
        if (age > MIN_REQUEST_DELAY_MS) {
          Location l = last(level, age);
          if (l != null) accept(l);
        }
      }
    }

    private void onInactive() {
      highPowerChanged();
      if (monitored) service.finishOp(OP_MONITOR, identity);
      monitored = false;
      if (once && registered) finish(null);
    }

    private void highPowerChanged() {
      ProviderProperties p = properties();
      boolean now = active && p != null && request.getIntervalMillis() < MAX_HIGH_POWER_INTERVAL_MS
          && p.getPowerUsage() == POWER_USAGE_HIGH && !asked.isHiddenFromAppOps();
      if (now == highPower) return;
      if (now) {
        highPower = service.startOp(OP_MONITOR_HIGH_POWER, identity);
      } else {
        highPower = false;
        service.finishOp(OP_MONITOR_HIGH_POWER, identity);
      }
    }

    /** acceptLocationChange, then the delivery. */
    private void accept(Location fine) {
      if (!registered) return;
      if (SystemClock.elapsedRealtime() >= expiration) {
        expired();
        return;
      }
      if (once) {
        boolean allowed = service.note(op(level), identity);
        finish(!allowed ? null : level == FINE ? fine : fudger.createCoarse(fine));
        return;
      }
      Location location = level == FINE ? fine : fudger.createCoarse(fine);
      if (!due(location, last, request.getMinUpdateIntervalMillis(), request.getMinUpdateDistanceMeters())) return;
      if (!service.note(op(level), identity)) return;
      last = location;
      if (++delivered >= request.getMaxUpdates()) finish(location);
      else post(() -> transport.location(new Location(location)), true);
    }

    /** Its last location, or none for getCurrentLocation. */
    private void finish(Location location) {
      finished = true;
      post(() -> transport.location(location == null ? null : new Location(location)), false);
      end(this, false);
    }

    private void tellEnabled(boolean now) {
      if (!once) post(() -> transport.enabled(name, now), false);
    }

    private void post(Call call, boolean whileActive) {
      service.handler.post(() -> {
        synchronized (LOCK) {
          if (cut || (whileActive && !active && !finished)) return;
        }
        try {
          call.run();
        } catch (RemoteException e) {
          gone();
        } catch (RuntimeException e) {
          System.err.println("E/LocationManagerService: " + name + " provider, " + identity.packageName + " : "
              + e.getClass().getName());
        }
      });
    }
  }

  private interface Call {
    void run() throws RemoteException;
  }

  private List<Registration> all() {
    return new ArrayList<>(registrations.values());
  }

  /** putRegistration: replaces that of the same client. */
  void register(Object key, Identity identity, int level, LocationRequest asked, Transport transport, boolean once) {
    if (once && asked.getDurationMillis() > MAX_GET_CURRENT_LOCATION_TIMEOUT_MS) {
      asked = new LocationRequest.Builder(asked).setDurationMillis(MAX_GET_CURRENT_LOCATION_TIMEOUT_MS).build();
    }
    Registration r = new Registration(key, identity, level, asked, transport, once);
    synchronized (LOCK) {
      Registration old = registrations.get(key);
      if (old != null) {
        end(old, true);
        r.last = old.last;
      }
      registrations.put(key, r);
      r.start();
      refresh(r);
      if (once && r.registered && !r.active) r.finish(null);
      update();
    }
  }

  void unregister(Object key) {
    synchronized (LOCK) {
      Registration r = registrations.get(key);
      if (r == null) return;
      end(r, true);
      update();
    }
  }

  void flush(Object key, int requestCode, String unknown) {
    synchronized (LOCK) {
      Registration r = registrations.get(key);
      if (r == null) throw new IllegalArgumentException(unknown);
      r.post(() -> r.transport.flushed(requestCode), false);  // nothing is batched
    }
  }

  /** With LOCK, as what follows. */
  private void end(Registration r, boolean cut) {
    if (cut) r.cut = true;
    if (!r.registered) return;
    r.registered = false;
    registrations.remove(r.key, r);
    if (r.expire != null) service.handler.removeCallbacks(r.expire);
    r.transport.unwatch();
    refresh(r);
  }

  private void refresh(Registration r) {
    boolean now = r.registered && r.permitted && enabled;
    if (now == r.active) return;
    r.active = now;
    if (now) r.onActive();
    else r.onInactive();
  }

  void permissionsChanged() {
    for (Registration r : all()) {
      r.permissionChanged();
      refresh(r);
    }
    update();
  }

  void foregroundChanged() {
    for (Registration r : all()) r.foregroundChanged();
    update();
  }

  /** mergeRegistrations. */
  private ProviderRequest merge(List<Registration> active) {
    if (passive == null) return new ProviderRequest.Builder().setIntervalMillis(0).build();
    long interval = Long.MAX_VALUE, maxDelay = Long.MAX_VALUE;
    int quality = QUALITY_LOW_POWER;
    boolean lowPower = true;
    for (Registration r : active) {
      if (r.request.getIntervalMillis() == PASSIVE_INTERVAL) continue;
      interval = Math.min(r.request.getIntervalMillis(), interval);
      quality = Math.min(r.request.getQuality(), quality);
      maxDelay = Math.min(r.request.getMaxUpdateDelayMillis(), maxDelay);
      lowPower &= r.request.isLowPower();
    }
    if (interval == Long.MAX_VALUE) return NOTHING;
    if (maxDelay / 2 < interval) maxDelay = 0;
    return new ProviderRequest.Builder().setIntervalMillis(interval).setQuality(quality).setMaxUpdateDelayMillis(maxDelay)
        .setLowPower(lowPower).build();
  }

  /** calculateRequestDelayMillis: how long the last locations are still good enough. */
  private long requestDelay(long interval, List<Registration> active) {
    if (passive == null) return 0;
    long delay = interval;
    for (Registration r : active) {
      long asked = r.request.getIntervalMillis();
      Location l = r.last != null ? r.last : last(r.level, asked);
      delay = Math.min(delay, l == null ? 0 : Math.max(0, asked - l.getElapsedRealtimeAgeMillis()));
    }
    return delay;
  }

  /** updateService. */
  private void update() {
    List<Registration> active = new ArrayList<>();
    for (Registration r : registrations.values()) if (r.active) active.add(r);
    if (active.isEmpty()) {
      merged = null;
      setRequest(NOTHING);
      return;
    }
    ProviderRequest wanted = merge(active);
    ProviderRequest old = merged == null ? NOTHING : merged;
    if (merged != null && wanted.equals(merged)) return;
    merged = wanted;
    long delay = !wanted.isActive() || wanted.getIntervalMillis() > old.getIntervalMillis() ? 0
        : requestDelay(wanted.getIntervalMillis(), active);
    if (delay < MIN_REQUEST_DELAY_MS) {
      setRequest(wanted);
      return;
    }
    if (delayed != null) service.handler.removeCallbacks(delayed);
    delayed = new Runnable() {
      @Override
      public void run() {
        synchronized (LOCK) {
          if (delayed == this) setRequest(wanted);
        }
      }
    };
    service.handler.postDelayed(delayed, delay);
  }

  private void setRequest(ProviderRequest request) {
    if (delayed != null) service.handler.removeCallbacks(delayed);
    delayed = null;
    if (request.equals(current)) {
      service.updateHost();  // the watch follows the registrations
      return;
    }
    if (!current.isActive()) lastFix = 0;
    current = request;
    service.updateHost();
    if (requestListeners.isEmpty()) return;
    service.handler.post(() -> {
      for (IProviderRequestListener l : requestListeners) {
        try {
          l.onProviderRequestChanged(name, request);
        } catch (RemoteException e) {
          requestListeners.remove(l);
        }
      }
    });
  }

  /** onReportLocation. */
  private void report(Location location) {
    setLast(location);
    for (Registration r : all()) if (r.active) r.accept(location);
    update();
    if (passive != null) passive.report(location);
  }

  // --- The transports -----------------------------------------------------------------------------------------------

  /** The death of a client's binder. */
  abstract static class BinderTransport implements Transport {
    private final IBinder binder;
    private IBinder.DeathRecipient death;

    BinderTransport(IBinder binder) {
      this.binder = binder;
    }

    @Override
    public boolean watch(Runnable gone) {
      IBinder.DeathRecipient d = gone::run;
      try {
        binder.linkToDeath(d, 0);
      } catch (RemoteException e) {
        return false;
      }
      death = d;
      return true;
    }

    @Override
    public void unwatch() {
      if (death == null) return;
      try {
        binder.unlinkToDeath(death, 0);
      } catch (java.util.NoSuchElementException e) {
        // It has just died.
      }
      death = null;
    }

    @Override
    public void enabled(String provider, boolean enabled) throws RemoteException {}

    @Override
    public void flushed(int requestCode) throws RemoteException {}
  }

  /** LocationPendingIntentTransport. */
  static final class IntentTransport implements Transport {
    private final PendingIntent intent;
    private PendingIntent.CancelListener canceled;

    IntentTransport(PendingIntent intent) {
      this.intent = intent;
    }

    private void send(Intent fillIn) throws RemoteException {
      if (LocationService.send(intent, fillIn) < 0) throw new RemoteException();
    }

    @Override
    public void location(Location location) throws RemoteException {
      send(LocationService.withLocation(new Intent(), location));
    }

    @Override
    public void enabled(String provider, boolean enabled) throws RemoteException {
      send(new Intent().putExtra("providerEnabled", enabled));
    }

    @Override
    public void flushed(int requestCode) throws RemoteException {
      send(new Intent().putExtra("flushComplete", requestCode));
    }

    @Override
    public boolean watch(Runnable gone) {
      PendingIntent.CancelListener l = i -> gone.run();
      if (!intent.addCancelListener(Runnable::run, l)) return false;
      canceled = l;
      return true;
    }

    @Override
    public void unwatch() {
      if (canceled != null) intent.removeCancelListener(canceled);
      canceled = null;
    }
  }
}
