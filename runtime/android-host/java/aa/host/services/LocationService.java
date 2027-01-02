package aa.host.services;

import aa.host.Reflect;
import android.app.PendingIntent;
import android.app.compat.CompatChanges;
import android.content.ContentResolver;
import android.content.Intent;
import android.location.Criteria;
import android.location.GnssCapabilities;
import android.location.GnssMeasurementRequest;
import android.location.IGnssAntennaInfoListener;
import android.location.IGnssMeasurementsListener;
import android.location.IGnssNavigationMessageListener;
import android.location.IGnssNmeaListener;
import android.location.IGnssStatusListener;
import android.location.ILocationCallback;
import android.location.ILocationListener;
import android.location.LastLocationRequest;
import android.location.Location;
import android.location.LocationProvider;
import android.location.LocationRequest;
import android.location.provider.ForwardGeocodeRequest;
import android.location.provider.IGeocodeCallback;
import android.location.provider.IProviderRequestListener;
import android.location.provider.ProviderProperties;
import android.location.provider.ProviderRequest;
import android.location.provider.ReverseGeocodeRequest;
import android.os.Binder;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.ICancellationSignal;
import android.os.RemoteException;
import android.os.SystemClock;
import android.provider.Settings;
import com.android.internal.app.IAppOpsCallback;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Objects;
import java.util.concurrent.CopyOnWriteArrayList;

/**
 * The "location" service: LocationManagerService (android-17.0.0_r1), its providers and their clients being
 * {@link LocationProviderManager}s, on the PC's own location service ({@link HostLocation}).
 *
 * <p>With one, the providers of a phone: "network", "fused" and "gps", all three fed by it, each at the pace it is asked
 * and with the fields it declares; disabled while Windows refuses this program its position. Without one, a device that has
 * "passive" and a "fused" with nothing to fuse, which answers nothing, as the image's own (FusedLocation) on such a device. The user's switch is the setting "location_mode". A client's permission and app op are checked when it
 * registers and at every delivery, so that nothing is given in the background without ACCESS_BACKGROUND_LOCATION. No
 * position is ever written to a log or a file: the last ones are lost with the process.
 *
 * <p>Not done: the GNSS chip (satellites, NMEA, measurements, batches: a device without GnssManagerService); the geofences;
 * the geocoder (none: isGeocodeAvailable is false); the restrictions of the app ops while the location is off; the packages
 * denied by "locationPackagePrefixBlacklist".
 */
public final class LocationService extends android.location.ILocationManager.Stub {
  private static final int SYSTEM_UID = 1000;
  /** AppOpsManager.OP_MOCK_LOCATION, MODE_ALLOWED, MODE_ERRORED, WATCH_FOREGROUND_CHANGES. */
  private static final int OP_MOCK_LOCATION = 58, MODE_ALLOWED = 0, MODE_ERRORED = 2, WATCH_FOREGROUND_CHANGES = 1;
  /** Settings.Secure.LOCATION_MODE, LOCATION_MODE_OFF, LOCATION_MODE_ON. */
  private static final String LOCATION_MODE = "location_mode";
  private static final int LOCATION_MODE_OFF = 0, LOCATION_MODE_ON = 3;
  /** Settings.Global.LOCATION_BACKGROUND_THROTTLE_INTERVAL_MS and its default. */
  private static final String BACKGROUND_INTERVAL = "location_background_throttle_interval_ms";
  /** Settings.Global.LOCATION_BACKGROUND_THROTTLE_PACKAGE_WHITELIST: more packages than the image's. */
  private static final String BACKGROUND_EXEMPTED = "location_background_throttle_package_whitelist";
  private static final int DEFAULT_BACKGROUND_INTERVAL_MS = 30 * 60 * 1000;
  /** LocationManager.BLOCK_PENDING_INTENT_SYSTEM_API_USAGE; LocationRequest.LOW_POWER_EXCEPTIONS. */
  private static final long BLOCK_PENDING_INTENT_SYSTEM_API_USAGE = 169887240L, LOW_POWER_EXCEPTIONS = 168936375L;
  private static final String FINE_PERMISSION = "android.permission.ACCESS_FINE_LOCATION";
  private static final String COARSE_PERMISSION = "android.permission.ACCESS_COARSE_LOCATION";

  private static volatile LocationService instance;

  private final PackageService packages;
  private final AppOpsService appOps;
  /** FgThread's part: the clients are called here, one after the other. */
  final Handler handler;
  /** AppOpsManager.getClientId, for the operations that last. */
  private final IBinder opsClient = new Binder();
  private final List<LocationProviderManager> managers = new CopyOnWriteArrayList<>();
  private LocationProviderManager passive;
  private volatile boolean ready, on;

  public LocationService(PackageService packages, AppOpsService appOps) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.appOps = appOps;
    HandlerThread thread = new HandlerThread("location");
    thread.setDaemon(true);
    thread.start();
    handler = new Handler(thread.getLooper());
    instance = this;

    // SystemAppOpsHelper, SystemLocationPermissionsHelper, SystemAppForegroundHelper.
    appOps.startWatchingModeWithFlags(LocationProviderManager.OP_COARSE, null, WATCH_FOREGROUND_CHANGES,
        new IAppOpsCallback.Stub() {
          @Override
          public void opChanged(int op, int uid, String packageName, String persistentDeviceId) {
            handler.post(LocationService.this::permissionsChanged);
          }
        });
    appOps.setPermissionListener(() -> handler.post(this::permissionsChanged));
    ForegroundUids.listenImportance(() -> handler.post(() -> {
      synchronized (LocationProviderManager.LOCK) {
        for (LocationProviderManager m : managers) m.foregroundChanged();
      }
    }));
  }

  /** onSystemReady: the settings and the system context are only there after the services. */
  private List<LocationProviderManager> providers() {
    if (ready) return managers;
    synchronized (LocationProviderManager.LOCK) {
      if (managers.isEmpty()) start();
      if (android.app.ActivityThread.currentSystemContext() == null) return managers;  // off for now
      modeChanged();
      ready = true;
    }
    return managers;
  }

  private void start() {
    SystemCaches.invalidate("location_enabled");  // the clients' caches are off until the first nonce

    // PassiveLocationProvider, FusedLocationProvider and GnssLocationProvider's properties; the network one is not AOSP's:
    // approximate, from the network, without a move.
    passive = new LocationProviderManager(this, LocationProviderManager.PASSIVE,
        new ProviderProperties.Builder().setPowerUsage(1).setAccuracy(2).build(), true, null);
    managers.add(passive);
    boolean source = HostLocation.exists(), allowed = !source || HostLocation.access() == HostLocation.ALLOWED;
    LocationProviderManager fused = new LocationProviderManager(this, LocationProviderManager.FUSED, new ProviderProperties.Builder()
        .setHasAltitudeSupport(true).setHasSpeedSupport(true).setHasBearingSupport(true).setPowerUsage(1).setAccuracy(1)
        .build(), allowed, passive);
    if (!source) {
      managers.add(fused);
    } else {
      managers.add(new LocationProviderManager(this, LocationProviderManager.NETWORK, new ProviderProperties.Builder()
          .setHasNetworkRequirement(true).setPowerUsage(1).setAccuracy(2).build(), allowed, passive));
      managers.add(fused);
      managers.add(new LocationProviderManager(this, LocationProviderManager.GPS, new ProviderProperties.Builder()
          .setHasSatelliteRequirement(true).setHasAltitudeSupport(true).setHasSpeedSupport(true).setHasBearingSupport(true)
          .setPowerUsage(3).setAccuracy(1).build(), allowed, passive));
      HostLocation.listen(new HostLocation.Listener() {
        @Override
        public void onAccess(int access) {
          setAccess(access);
        }

        @Override
        public void onFix(double[] fix) {
          hostLocation(fix);
        }
      });
    }
  }

  private void permissionsChanged() {
    synchronized (LocationProviderManager.LOCK) {
      for (LocationProviderManager m : managers) m.permissionsChanged();
    }
  }

  // --- The host's source ------------------------------------------------------------------------------------------------

  private void setAccess(int access) {
    synchronized (LocationProviderManager.LOCK) {
      for (LocationProviderManager m : managers) if (m != passive) m.setRealAllowed(access == HostLocation.ALLOWED);
    }
  }

  /** Windows' answer may have changed while nobody listened. */
  private void refreshAccess() {
    if (HostLocation.exists()) setAccess(HostLocation.access());
  }

  /** The clients of each provider and what is asked of it, for the tests. */
  public static String stateFromProbe() {
    LocationService s = instance;
    StringBuilder out = new StringBuilder();
    synchronized (LocationProviderManager.LOCK) {
      for (LocationProviderManager m : s.providers()) m.describe(out);
    }
    return out.length() == 0 ? "aucun client" : out.toString();
  }

  /** With LOCK. One request to the host for all the providers. */
  void updateHost() {
    if (!HostLocation.exists()) return;
    boolean watch = false, accurate = false;
    long interval = -1;
    for (LocationProviderManager m : managers) {
      if (m == passive) continue;
      watch |= m.hasRegistrations();
      ProviderRequest r = m.hostRequest();
      if (r == null) continue;
      interval = interval < 0 ? r.getIntervalMillis() : Math.min(interval, r.getIntervalMillis());
      accurate |= m.name.equals(LocationProviderManager.GPS) || r.getQuality() == LocationProviderManager.QUALITY_HIGH_ACCURACY;
    }
    HostLocation.request(watch, interval, accurate);
  }

  private void hostLocation(double[] f) {
    long age = (long) (f[7] * 1e6);
    long elapsed = SystemClock.elapsedRealtimeNanos() - age;
    long time = System.currentTimeMillis() - age / 1_000_000;
    synchronized (LocationProviderManager.LOCK) {
      for (LocationProviderManager m : managers) {
        if (m == passive || m.hostRequest() == null) continue;
        Location l = new Location(m.name);
        l.setTime(time);
        l.setElapsedRealtimeNanos(elapsed);
        l.setLatitude(f[0]);
        l.setLongitude(f[1]);
        l.setAccuracy((float) f[2]);
        if (!m.name.equals(LocationProviderManager.NETWORK)) {
          if (!Double.isNaN(f[3])) l.setAltitude(f[3]);
          if (!Double.isNaN(f[3]) && !Double.isNaN(f[4])) l.setVerticalAccuracyMeters((float) f[4]);
          if (!Double.isNaN(f[5])) l.setBearing((float) f[5]);
          if (!Double.isNaN(f[6])) l.setSpeed((float) f[6]);
        }
        m.hostLocation(l);
      }
    }
  }

  // --- What the managers need of the system ----------------------------------------------------------------------------

  private boolean holds(String permission, int uid) {
    return uid == SYSTEM_UID || uid == 0 || packages.checkUidPermission(permission, uid) == 0;
  }

  /** LocationPermissionsHelper.hasLocationPermissions. */
  boolean permitted(int level, LocationProviderManager.Identity identity) {
    return holds(level == LocationProviderManager.FINE ? FINE_PERMISSION : COARSE_PERMISSION, identity.uid)
        && note(LocationProviderManager.op(level), identity);
  }

  /** AppOpsHelper.noteOpNoThrow, and checkOpNoThrow: this service keeps no history of the operations. */
  boolean note(int op, LocationProviderManager.Identity identity) {
    return identity.uid == SYSTEM_UID || appOps.noteMode(op, identity.uid, identity.packageName) == MODE_ALLOWED;
  }

  boolean startOp(int op, LocationProviderManager.Identity identity) {
    return appOps.start(opsClient, op, identity.uid, identity.packageName) == MODE_ALLOWED;
  }

  void finishOp(int op, LocationProviderManager.Identity identity) {
    appOps.finish(opsClient, op, identity.uid, identity.packageName);
  }

  boolean changeEnabled(long change, int uid) {
    long token = Binder.clearCallingIdentity();
    try {
      return CompatChanges.isChangeEnabled(change, uid);
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }

  /** LocationManagerInternal.isProvider(null, identity). */
  boolean isProvider(LocationProviderManager.Identity identity) {
    for (LocationProviderManager m : managers) if (identity.packageName.equals(m.providerPackage())) return true;
    return false;
  }

  void broadcast(Intent intent) {
    if (!ready) return;  // the first reading of the settings is no change
    handler.post(() -> ActivityTaskService.sActivityService.sendSystemBroadcast(intent));
  }

  /** The extra "location" of a pending intent, a Parcelable. */
  static Intent withLocation(Intent intent, Location location) {
    Reflect.call(intent, "putExtra", "location", location);
    return intent;
  }

  /** ActivityManager.START_CANCELED once canceled. */
  static int send(PendingIntent intent, Intent fillIn) {
    return ActivityTaskService.sActivityService.sendIntentSender(null, intent.getTarget(), null, 0, fillIn, null, null, null,
        null);
  }

  // --- The user's switch ----------------------------------------------------------------------------------------------

  private static ContentResolver resolver() {
    return (ContentResolver) Reflect.call(android.app.ActivityThread.currentSystemContext(), "getContentResolver");
  }

  private static boolean readMode() {
    long token = Binder.clearCallingIdentity();
    try {
      return Settings.Secure.getInt(resolver(), LOCATION_MODE, LOCATION_MODE_OFF) != LOCATION_MODE_OFF;
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }

  boolean locationOn() {
    return on;
  }

  /** Whether the user's location is on (SystemSettingsHelper.isLocationEnabled). */
  static boolean isOn() {
    LocationService s = instance;
    if (s == null) return false;
    s.providers();
    return s.on;
  }

  /** Registration.isThrottlingExempt: Google Play services, which answers for its own clients, is in the image's list. */
  boolean isThrottlingExempt(LocationProviderManager.Identity identity) {
    if (isProvider(identity)) return true;
    Object idle = android.os.ServiceManager.getService("deviceidle");
    if (idle instanceof DeviceIdleService && ((DeviceIdleService) idle).isLocationUnthrottled(identity.packageName)) return true;
    long token = Binder.clearCallingIdentity();
    try {
      String more = Settings.Global.getString(resolver(), BACKGROUND_EXEMPTED);
      return more != null && java.util.Arrays.asList(more.split(",")).contains(identity.packageName);
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }

  long backgroundIntervalMs() {
    long token = Binder.clearCallingIdentity();
    try {
      return Settings.Global.getInt(resolver(), BACKGROUND_INTERVAL, DEFAULT_BACKGROUND_INTERVAL_MS);
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }

  /** SettingsProvider has written a setting (the ContentObservers of SystemSettingsHelper). */
  static void settingChanged(String table, String name) {
    LocationService s = instance;
    if (s != null && s.ready && table.equals("secure") && LOCATION_MODE.equals(name)) s.modeChanged();
  }

  /** onLocationModeChanged. */
  private void modeChanged() {
    synchronized (LocationProviderManager.LOCK) {
      boolean now = readMode();
      if (now == on) return;
      on = now;
      SystemCaches.invalidate("location_enabled");
      broadcast(new Intent("android.location.MODE_CHANGED").putExtra("android.location.extra.LOCATION_ENABLED", now)
          .addFlags(LocationProviderManager.BROADCAST_FLAGS));
      for (LocationProviderManager m : managers) m.enabledChanged();
    }
  }

  @Override
  public void setLocationEnabledForUser(boolean enabled, int userId) {
    enforce("android.permission.WRITE_SECURE_SETTINGS");
    long token = Binder.clearCallingIdentity();
    try {
      Settings.Secure.putInt(resolver(), LOCATION_MODE, enabled ? LOCATION_MODE_ON : LOCATION_MODE_OFF);
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }

  @Override
  public boolean isLocationEnabledForUser(int userId) {
    providers();
    return on;
  }

  @Override
  public boolean isAdasGnssLocationEnabledForUser(int userId) {
    return false;
  }

  // --- The callers ------------------------------------------------------------------------------------------------------

  /** Context.enforceCallingOrSelfPermission. */
  private void enforce(String permission) {
    int uid = Binder.getCallingUid();
    if (!holds(permission, uid)) {
      throw new SecurityException("Neither user " + uid + " nor current process has " + permission + ".");
    }
  }

  /** The checks of @EnforcePermission. */
  private void requires(String permission) {
    if (!holds(permission, Binder.getCallingUid())) {
      throw new SecurityException("Access denied, requires: " + permission);
    }
  }

  /** CallerIdentity.fromBinder. */
  private LocationProviderManager.Identity caller(String packageName, String attributionTag) {
    int uid = Binder.getCallingUid();
    String[] names = packages.getPackagesForUid(uid);
    boolean own = names != null && Arrays.asList(names).contains(packageName);
    if (!own && !(uid == SYSTEM_UID && "android".equals(packageName))) {
      throw new SecurityException("invalid package \"" + packageName + "\" for uid " + uid);
    }
    return new LocationProviderManager.Identity(uid, Binder.getCallingPid(), packageName, attributionTag);
  }

  /** LocationPermissions.getPermissionLevel, 0 for none. */
  private int level(int uid) {
    return holds(FINE_PERMISSION, uid) ? LocationProviderManager.FINE
        : holds(COARSE_PERMISSION, uid) ? LocationProviderManager.COARSE : 0;
  }

  /** LocationPermissions.enforceLocationPermission for PERMISSION_COARSE. */
  private int enforceLevel(int uid) {
    int level = level(uid);
    if (level != 0) return level;
    throw new SecurityException("uid " + uid + " does not have " + COARSE_PERMISSION + " or " + FINE_PERMISSION + ".");
  }

  private LocationProviderManager manager(String provider) {
    if (provider == null) return null;
    for (LocationProviderManager m : providers()) if (m.name.equals(provider)) return m;
    return null;
  }

  private LocationProviderManager existing(String provider) {
    LocationProviderManager m = manager(provider);
    if (m == null) throw new IllegalArgumentException("provider \"" + provider + "\" does not exist");
    return m;
  }

  /** validateLocationRequest. */
  private LocationRequest validate(LocationRequest request, int uid) {
    if (!request.getWorkSource().isEmpty()) enforce("android.permission.UPDATE_DEVICE_STATS");
    if (request.isLowPower() && !holds("android.permission.LOCATION_HARDWARE", uid)) {
      if (changeEnabled(LOW_POWER_EXCEPTIONS, uid)) enforce("android.permission.LOCATION_HARDWARE");
      request = new LocationRequest.Builder(request).setLowPower(false).build();
    }
    validate(request.isHiddenFromAppOps(), request.isAdasGnssBypass(), request.isLocationSettingsIgnored());
    return request;
  }

  private void validate(boolean hidden, boolean adas, boolean settingsIgnored) {
    if (hidden) enforce("android.permission.UPDATE_APP_OPS_STATS");
    if (adas) throw new IllegalArgumentException("adas gnss bypass requests are only allowed on automotive devices");
    if (settingsIgnored) enforce("android.permission.LOCATION_BYPASS");
  }

  // --- The providers ------------------------------------------------------------------------------------------------------

  @Override
  public boolean hasProvider(String provider) {
    return manager(provider) != null;
  }

  @Override
  public List<String> getAllProviders() {
    List<String> out = new ArrayList<>();
    for (LocationProviderManager m : providers()) out.add(m.name);
    return out;
  }

  @Override
  public List<String> getProviders(Criteria criteria, boolean enabledOnly) {
    if (level(Binder.getCallingUid()) == 0) return Collections.emptyList();
    refreshAccess();
    List<String> out = new ArrayList<>();
    for (LocationProviderManager m : providers()) {
      if (enabledOnly && !m.isEnabled()) continue;
      if (criteria != null && !LocationProvider.propertiesMeetCriteria(m.name, m.properties(), criteria)) continue;
      out.add(m.name);
    }
    return out;
  }

  @Override
  public String getBestProvider(Criteria criteria, boolean enabledOnly) {
    List<String> names = getProviders(criteria, enabledOnly);
    if (names.isEmpty()) names = getProviders(null, enabledOnly);
    if (names.isEmpty()) return null;
    for (String best : new String[] {LocationProviderManager.FUSED, LocationProviderManager.GPS, LocationProviderManager.NETWORK}) {
      if (names.contains(best)) return best;
    }
    return names.get(0);
  }

  @Override
  public ProviderProperties getProviderProperties(String provider) {
    return existing(provider).properties();
  }

  @Override
  public boolean isProviderEnabledForUser(String provider, int userId) {
    LocationProviderManager m = manager(provider);
    if (m == null) return false;
    refreshAccess();
    return m.isEnabled();
  }

  @Override
  public boolean isProviderPackage(String provider, String packageName, String attributionTag) {
    requires("android.permission.READ_DEVICE_CONFIG");
    for (LocationProviderManager m : providers()) {
      if ((provider == null || provider.equals(m.name)) && packageName.equals(m.providerPackage())) return true;
    }
    return false;
  }

  @Override
  public List<String> getProviderPackages(String provider) {
    requires("android.permission.READ_DEVICE_CONFIG");
    LocationProviderManager m = manager(provider);
    String name = m == null ? null : m.providerPackage();
    return name == null ? Collections.emptyList() : Collections.singletonList(name);
  }

  @Override
  public void addProviderRequestListener(IProviderRequestListener listener) {
    requires("android.permission.INTERACT_ACROSS_USERS");
    for (LocationProviderManager m : providers()) m.addRequestListener(listener);
  }

  @Override
  public void removeProviderRequestListener(IProviderRequestListener listener) {
    for (LocationProviderManager m : providers()) m.removeRequestListener(listener);
  }

  @Override
  public String[] getBackgroundThrottlingWhitelist() {
    return new String[0];
  }

  /** No provider of the PC takes a command. */
  @Override
  public void sendExtraCommand(String provider, String command, Bundle extras) {
    enforceLevel(Binder.getCallingUid());
    enforce("android.permission.ACCESS_LOCATION_EXTRA_COMMANDS");
    Objects.requireNonNull(provider);
    Objects.requireNonNull(command);
  }

  // --- The locations ------------------------------------------------------------------------------------------------------

  @Override
  public Location getLastLocation(String provider, LastLocationRequest request, String packageName, String attributionTag) {
    LocationProviderManager.Identity identity = caller(packageName, attributionTag);
    int level = enforceLevel(identity.uid);
    validate(request.isHiddenFromAppOps(), request.isAdasGnssBypass(), request.isLocationSettingsIgnored());
    LocationProviderManager m = manager(provider);
    if (m == null) return null;
    refreshAccess();
    return m.getLastLocation(identity, level);
  }

  @Override
  public void injectLocation(Location location) {
    requires("android.permission.LOCATION_HARDWARE");
    requires(FINE_PERMISSION);
    if (!location.isComplete()) throw new IllegalArgumentException();
    LocationProviderManager m = manager(location.getProvider());
    if (m != null) m.injectLast(new Location(location));
  }

  @Override
  public ICancellationSignal getCurrentLocation(String provider, LocationRequest request, ILocationCallback callback,
      String packageName, String attributionTag, String listenerId) {
    LocationProviderManager.Identity identity = caller(packageName, attributionTag);
    int level = enforceLevel(identity.uid);
    LocationRequest valid = validate(request, identity.uid);
    LocationProviderManager m = existing(provider);
    IBinder key = callback.asBinder();
    refreshAccess();
    m.register(key, identity, level, valid, new LocationProviderManager.BinderTransport(key) {
      @Override
      public void location(Location location) throws RemoteException {
        callback.onLocation(location);
      }
    }, true);
    ICancellationSignal transport = CancellationSignal.createTransport();
    CancellationSignal.fromTransport(transport).setOnCancelListener(() -> m.unregister(key));
    return transport;
  }

  @Override
  public void registerLocationListener(String provider, LocationRequest request, ILocationListener listener,
      String packageName, String attributionTag, String listenerId) {
    LocationProviderManager.Identity identity = caller(packageName, attributionTag);
    int level = enforceLevel(identity.uid);
    LocationRequest valid = validate(request, identity.uid);
    LocationProviderManager m = existing(provider);
    IBinder key = listener.asBinder();
    refreshAccess();
    m.register(key, identity, level, valid, new LocationProviderManager.BinderTransport(key) {
      @Override
      public void location(Location location) throws RemoteException {
        List<Location> one = new ArrayList<>();
        one.add(location);
        listener.onLocationChanged(one, null);
      }

      @Override
      public void enabled(String provider, boolean enabled) throws RemoteException {
        listener.onProviderEnabledChanged(provider, enabled);
      }

      @Override
      public void flushed(int requestCode) throws RemoteException {
        listener.onFlushComplete(requestCode);
      }
    }, false);
  }

  @Override
  public void unregisterLocationListener(ILocationListener listener) {
    for (LocationProviderManager m : providers()) m.unregister(listener.asBinder());
  }

  @Override
  public void requestListenerFlush(String provider, ILocationListener listener, int requestCode) {
    existing(provider).flush(listener.asBinder(), requestCode, "unregistered listener cannot be flushed");
  }

  @Override
  public void registerLocationPendingIntent(String provider, LocationRequest request, PendingIntent pendingIntent,
      String packageName, String attributionTag) {
    LocationProviderManager.Identity identity = caller(packageName, attributionTag);
    int level = enforceLevel(identity.uid);
    if (changeEnabled(BLOCK_PENDING_INTENT_SYSTEM_API_USAGE, identity.uid)
        && (request.isLowPower() || request.isHiddenFromAppOps() || request.isLocationSettingsIgnored()
            || !request.getWorkSource().isEmpty())) {
      throw new SecurityException("PendingIntent location requests may not use system APIs: " + request);
    }
    LocationRequest valid = validate(request, identity.uid);
    LocationProviderManager m = existing(provider);
    refreshAccess();
    m.register(pendingIntent, identity, level, valid, new LocationProviderManager.IntentTransport(pendingIntent), false);
  }

  @Override
  public void unregisterLocationPendingIntent(PendingIntent pendingIntent) {
    for (LocationProviderManager m : providers()) m.unregister(pendingIntent);
  }

  @Override
  public void requestPendingIntentFlush(String provider, PendingIntent pendingIntent, int requestCode) {
    existing(provider).flush(Objects.requireNonNull(pendingIntent), requestCode,
        "unregistered pending intent cannot be flushed");
  }

  // --- The test providers ---------------------------------------------------------------------------------------------------

  /** AppOpsHelper.noteOp(OP_MOCK_LOCATION): refused with an exception unless the user chose the application. */
  private LocationProviderManager.Identity mocking(String packageName, String attributionTag) {
    int uid = Binder.getCallingUid();
    int mode = appOps.noteMode(OP_MOCK_LOCATION, uid, packageName);
    if (mode == MODE_ERRORED) {
      throw new SecurityException(packageName + " from uid " + uid + " not allowed to perform MOCK_LOCATION");
    }
    return mode == MODE_ALLOWED
        ? new LocationProviderManager.Identity(uid, Binder.getCallingPid(), packageName, attributionTag) : null;
  }

  private LocationProviderManager tested(String provider) {
    LocationProviderManager m = manager(provider);
    if (m == null) throw new IllegalArgumentException("provider doesn't exist: " + provider);
    return m;
  }

  @Override
  public void addTestProvider(String name, ProviderProperties properties, List<String> locationTags, String packageName,
      String attributionTag) {
    LocationProviderManager.Identity identity = mocking(packageName, attributionTag);
    if (identity == null) return;
    Objects.requireNonNull(name);
    synchronized (LocationProviderManager.LOCK) {
      LocationProviderManager m = manager(name);
      if (m == null) {
        m = new LocationProviderManager(this, name, null, false, passive);
        managers.add(m);
      }
      m.setMock(properties, identity);
    }
  }

  @Override
  public void removeTestProvider(String provider, String packageName, String attributionTag) {
    if (mocking(packageName, attributionTag) == null) return;
    synchronized (LocationProviderManager.LOCK) {
      LocationProviderManager m = manager(provider);
      if (m == null) return;
      m.removeMock();
      if (m.hasProvider()) return;
      managers.remove(m);
      m.stop();
    }
  }

  @Override
  public void setTestProviderEnabled(String provider, boolean enabled, String packageName, String attributionTag) {
    if (mocking(packageName, attributionTag) == null) return;
    tested(provider).setMockAllowed(enabled);
  }

  @Override
  public void setTestProviderLocation(String provider, Location location, String packageName, String attributionTag) {
    if (mocking(packageName, attributionTag) == null) return;
    if (!location.isComplete()) {
      throw new IllegalArgumentException("incomplete location object, missing timestamp or accuracy?");
    }
    tested(provider).setMockLocation(location);
  }

  // --- The geocoder: none ---------------------------------------------------------------------------------------------------

  @Override
  public boolean isGeocodeAvailable() {
    return false;
  }

  private void noGeocoder(String packageName, IGeocodeCallback callback) {
    caller(packageName, null);
    try {
      callback.onError(null);
    } catch (RemoteException e) {
      // Its process is gone.
    }
  }

  @Override
  public void reverseGeocode(ReverseGeocodeRequest request, IGeocodeCallback callback) {
    noGeocoder(request.getCallingPackage(), callback);
  }

  @Override
  public void forwardGeocode(ForwardGeocodeRequest request, IGeocodeCallback callback) {
    noGeocoder(request.getCallingPackage(), callback);
  }

  // --- The GNSS chip: none (mGnssManagerService is null) ------------------------------------------------------------------------

  @Override
  public int getGnssYearOfHardware() {
    return 0;
  }

  @Override
  public String getGnssHardwareModelName() {
    return "";
  }

  @Override
  public int getGnssBatchSize() {
    return 0;
  }

  @Override
  public GnssCapabilities getGnssCapabilities() {
    return new GnssCapabilities.Builder().build();
  }

  @Override
  public List getGnssAntennaInfos() {
    return null;
  }

  /** Without a permission check either; LocationManager returns true all the same, as on such a device. */
  @Override
  public void registerGnssStatusCallback(IGnssStatusListener callback, String packageName, String attributionTag,
      String listenerId) {}

  @Override
  public void unregisterGnssStatusCallback(IGnssStatusListener callback) {}

  @Override
  public void registerGnssNmeaCallback(IGnssNmeaListener callback, String packageName, String attributionTag,
      String listenerId) {}

  @Override
  public void unregisterGnssNmeaCallback(IGnssNmeaListener callback) {}

  @Override
  public void addGnssMeasurementsListener(GnssMeasurementRequest request, IGnssMeasurementsListener listener,
      String packageName, String attributionTag, String listenerId) {}

  @Override
  public void removeGnssMeasurementsListener(IGnssMeasurementsListener listener) {}

  @Override
  public void addGnssAntennaInfoListener(IGnssAntennaInfoListener listener, String packageName, String attributionTag,
      String listenerId) {}

  @Override
  public void removeGnssAntennaInfoListener(IGnssAntennaInfoListener listener) {}

  @Override
  public void addGnssNavigationMessageListener(IGnssNavigationMessageListener listener, String packageName,
      String attributionTag, String listenerId) {}

  @Override
  public void removeGnssNavigationMessageListener(IGnssNavigationMessageListener listener) {}

  // --- The extra location controller --------------------------------------------------------------------------------------------

  private final Object controllerLock = new Object();
  private String extraLocationControllerPackage;
  private boolean extraLocationControllerPackageEnabled;

  @Override
  public void setExtraLocationControllerPackage(String packageName) {
    requires("android.permission.LOCATION_HARDWARE");
    synchronized (controllerLock) {
      extraLocationControllerPackage = packageName;
    }
  }

  @Override
  public String getExtraLocationControllerPackage() {
    synchronized (controllerLock) {
      return extraLocationControllerPackage;
    }
  }

  @Override
  public void setExtraLocationControllerPackageEnabled(boolean enabled) {
    requires("android.permission.LOCATION_HARDWARE");
    synchronized (controllerLock) {
      extraLocationControllerPackageEnabled = enabled;
    }
  }

  @Override
  public boolean isExtraLocationControllerPackageEnabled() {
    synchronized (controllerLock) {
      return extraLocationControllerPackageEnabled && extraLocationControllerPackage != null;
    }
  }
}
