package aa.host.services;

import android.location.Criteria;
import android.location.ILocationListener;
import android.location.LastLocationRequest;
import android.location.Location;
import android.location.LocationRequest;
import android.os.Binder;
import java.util.ArrayList;
import java.util.List;

/**
 * The "location" service: LocationManagerService (android-17.0.0_r1) on a device without any
 * source of location.
 *
 * <p>Only the passive provider exists, as on every device (the others come with GNSS hardware or
 * the network location overlays). Location is off for the user, so no provider is enabled and no
 * location is ever delivered; listeners are accepted (with the permission checks of
 * LocationPermissions) and never called. An unknown provider is refused as AOSP refuses it.
 */
public final class LocationService extends android.location.ILocationManager.Stub {
  private static final String PASSIVE_PROVIDER = "passive";
  private static final int PERMISSION_GRANTED = 0;

  private final PackageService packages;
  private final List<ILocationListener> listeners = new ArrayList<>();

  public LocationService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  private boolean holds(String permission) {
    int uid = Binder.getCallingUid();
    return uid == 1000 || uid == 0 || packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED;
  }

  /** LocationPermissions.enforceLocationPermission for PERMISSION_COARSE. */
  private void enforceCoarse() {
    if (holds("android.permission.ACCESS_FINE_LOCATION") || holds("android.permission.ACCESS_COARSE_LOCATION")) return;
    throw new SecurityException("uid " + Binder.getCallingUid() + " does not have "
        + "android.permission.ACCESS_COARSE_LOCATION or android.permission.ACCESS_FINE_LOCATION.");
  }

  private static boolean exists(String provider) {
    return PASSIVE_PROVIDER.equals(provider);
  }

  public boolean hasProvider(String provider) {
    return exists(provider);
  }

  public List getAllProviders() {
    List<String> out = new ArrayList<>();
    out.add(PASSIVE_PROVIDER);
    return out;
  }

  /** getProviders: none without a location permission; none enabled with location off. */
  public List getProviders(Criteria criteria, boolean enabledOnly) {
    List<String> out = new ArrayList<>();
    if (!holds("android.permission.ACCESS_FINE_LOCATION") && !holds("android.permission.ACCESS_COARSE_LOCATION")) {
      return out;
    }
    if (!enabledOnly) out.add(PASSIVE_PROVIDER);
    return out;
  }

  public String getBestProvider(Criteria criteria, boolean enabledOnly) {
    return null;
  }

  public boolean isLocationEnabledForUser(int userId) {
    return false;
  }

  public boolean isProviderEnabledForUser(String provider, int userId) {
    return false;
  }

  public Location getLastLocation(String provider, LastLocationRequest request, String packageName,
      String attributionTag) {
    enforceCoarse();
    return null;
  }

  public void registerLocationListener(String provider, LocationRequest request, ILocationListener listener,
      String packageName, String attributionTag, String listenerId) {
    enforceCoarse();
    if (!exists(provider)) throw new IllegalArgumentException("provider \"" + provider + "\" does not exist");
    synchronized (listeners) {
      listeners.add(listener);
    }
  }

  public void unregisterLocationListener(ILocationListener listener) {
    synchronized (listeners) {
      listeners.remove(listener);
    }
  }

  /**
   * registerGnssStatusCallback: without a GNSS HAL there is no GnssManagerService, and
   * LocationManagerService then does nothing, without a permission check either. LocationManager
   * returns true all the same, as on such a device.
   */
  @Override
  public void registerGnssStatusCallback(android.location.IGnssStatusListener callback, String packageName,
      String attributionTag, String listenerId) {}

  @Override
  public void unregisterGnssStatusCallback(android.location.IGnssStatusListener callback) {}

  private String extraLocationControllerPackage;
  private boolean extraLocationControllerPackageEnabled;

  private void enforceLocationHardware() {
    if (!holds("android.permission.LOCATION_HARDWARE")) {
      throw new SecurityException("Access denied, requires: android.permission.LOCATION_HARDWARE");
    }
  }

  @Override
  public void setExtraLocationControllerPackage(String packageName) {
    enforceLocationHardware();
    synchronized (listeners) {
      extraLocationControllerPackage = packageName;
    }
  }

  @Override
  public String getExtraLocationControllerPackage() {
    synchronized (listeners) {
      return extraLocationControllerPackage;
    }
  }

  @Override
  public void setExtraLocationControllerPackageEnabled(boolean enabled) {
    enforceLocationHardware();
    synchronized (listeners) {
      extraLocationControllerPackageEnabled = enabled;
    }
  }

  @Override
  public boolean isExtraLocationControllerPackageEnabled() {
    synchronized (listeners) {
      return extraLocationControllerPackageEnabled && extraLocationControllerPackage != null;
    }
  }
}
