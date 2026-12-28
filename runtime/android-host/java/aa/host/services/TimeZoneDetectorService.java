package aa.host.services;

import android.app.time.ITimeZoneDetectorListener;
import android.app.time.LocationTimeZoneAlgorithmStatus;
import android.app.time.TelephonyTimeZoneAlgorithmStatus;
import android.app.time.TimeZoneCapabilities;
import android.app.time.TimeZoneCapabilitiesAndConfig;
import android.app.time.TimeZoneConfiguration;
import android.app.time.TimeZoneDetectorStatus;
import android.app.time.TimeZoneState;
import android.app.timezonedetector.ManualTimeZoneSuggestion;
import android.app.timezonedetector.TelephonyTimeZoneSuggestion;
import android.os.RemoteCallbackList;
import android.os.RemoteException;
import android.os.UserHandle;
import java.util.Objects;

/**
 * The "time_zone_detector" service (TimeZoneDetectorService, TimeZoneDetectorStrategyImpl,
 * ConfigurationInternal and ServiceConfigAccessorImpl of android-17.0.0_r1).
 *
 * <p>Whether the zone can be found by itself is decided as there: by the telephone network if the
 * image wants it and the device has telephony, by location if the image names a provider. This
 * device has neither: "not supported", and the user may choose. The zone is the one the device was
 * started with (persist.sys.timezone, the one of Windows behind a window), which nobody has to
 * confirm; without any it is GMT, to be confirmed.
 *
 * <p>Not done: changing the zone. A choice of the user is refused (false), as when a policy
 * forbids it, but for the zone in force.
 */
public final class TimeZoneDetectorService extends android.app.timezonedetector.ITimeZoneDetectorService.Stub {
  private static final String AUTO = "auto_time_zone";
  private static final String AUTO_EXPLICIT = "auto_time_zone_explicit";
  private static final String NOTIFICATIONS = "time_zone_notifications";
  private static final String OFFSET_NOTIFICATIONS = "time_zone_offset_change_notifications";

  private final DeviceTime device;
  private volatile boolean confirmed;
  private final RemoteCallbackList<ITimeZoneDetectorListener> listeners = new RemoteCallbackList<>();

  public TimeZoneDetectorService(PackageService packages) {
    device = new DeviceTime(packages);
  }

  // --- ServiceConfigAccessorImpl ---

  private boolean telephony() {
    return DeviceTime.config("config_enableTelephonyTimeZoneDetection") && device.hasTelephony();
  }

  private static boolean location() {
    return DeviceTime.config("config_enableGeolocationTimeZoneDetection")
        && (DeviceTime.config("config_enablePrimaryLocationTimeZoneProvider")
            || DeviceTime.config("config_enableSecondaryLocationTimeZoneProvider"));
  }

  private static boolean notifications() {
    return DeviceTime.config("config_enableTimeZoneNotificationsSupported");
  }

  private static boolean offsetNotifications() {
    return DeviceTime.config("config_enableTimeZoneOffsetChangeNotificationsSupported");
  }

  // --- ConfigurationInternal ---

  /** asCapabilities; no policy forbids the user anything (UserService), and location is off (LocationService). */
  private TimeZoneCapabilities capabilities() {
    boolean automatic = telephony() || location();
    boolean enabled = DeviceTime.setting(AUTO, true);
    return new TimeZoneCapabilities.Builder(UserHandle.of(0))
        .setConfigureAutoDetectionEnabledCapability(automatic ? DeviceTime.POSSESSED : DeviceTime.NOT_SUPPORTED)
        .setUseLocationEnabled(false)
        .setConfigureGeoDetectionEnabledCapability(
            telephony() && location() ? DeviceTime.NOT_APPLICABLE : DeviceTime.NOT_SUPPORTED)
        .setSetManualTimeZoneCapability(automatic && enabled ? DeviceTime.NOT_APPLICABLE : DeviceTime.POSSESSED)
        .setConfigureNotificationsEnabledCapability(notifications() ? DeviceTime.POSSESSED : DeviceTime.NOT_SUPPORTED)
        .setConfigureTimeZoneOffsetChangeNotificationsEnabledCapability(
            offsetNotifications() ? DeviceTime.POSSESSED : DeviceTime.NOT_SUPPORTED)
        .build();
  }

  private static TimeZoneConfiguration configuration() {
    return new TimeZoneConfiguration.Builder()
        .setAutoDetectionEnabled(DeviceTime.setting(AUTO, true))
        .setGeoDetectionEnabled(false)
        .setNotificationsEnabled(DeviceTime.setting(NOTIFICATIONS, true))
        .setTimeZoneOffsetChangeNotificationsEnabled(DeviceTime.setting(OFFSET_NOTIFICATIONS, true))
        .build();
  }

  /** TimeZoneDetectorStrategyImpl.createTimeZoneDetectorStatus: 1 not supported, 2 not running, 3 running (DetectorStatusTypes). */
  private TimeZoneDetectorStatus status() {
    boolean enabled = DeviceTime.setting(AUTO, true);
    int detector = !telephony() && !location() ? 1 : enabled ? 3 : 2;
    return new TimeZoneDetectorStatus(detector, new TelephonyTimeZoneAlgorithmStatus(telephony() ? 3 : 1),
        location() ? LocationTimeZoneAlgorithmStatus.NOT_RUNNING : LocationTimeZoneAlgorithmStatus.NOT_SUPPORTED);
  }

  /** SystemTimeZone.getTimeZoneId. */
  private static String zone() {
    return (String) aa.host.Reflect.callStatic(aa.host.Reflect.type("android.os.SystemProperties"), "get",
        "persist.sys.timezone", "GMT");
  }

  /** SystemTimeZone.getTimeZoneConfidence, below TIME_ZONE_CONFIDENCE_HIGH: the zone nobody chose. */
  private boolean unsure() {
    return !confirmed && ((String) aa.host.Reflect.callStatic(aa.host.Reflect.type("android.os.SystemProperties"), "get",
        "persist.sys.timezone")).isEmpty();
  }

  // --- ITimeZoneDetectorService ---

  @Override
  public TimeZoneCapabilitiesAndConfig getCapabilitiesAndConfig() {
    device.enforceManage();
    return new TimeZoneCapabilitiesAndConfig(status(), capabilities(), configuration());
  }

  @Override
  public synchronized boolean updateConfiguration(TimeZoneConfiguration requested) {
    device.enforceManage();
    Objects.requireNonNull(requested);
    TimeZoneConfiguration changed = capabilities().tryApplyConfigChanges(configuration(), requested);
    if (changed == null) return false;
    // storeConfiguration: a device that cannot find its zone does not write the choice down.
    if (telephony() || location()) {
      if (requested.hasIsAutoDetectionEnabled()) DeviceTime.set(AUTO_EXPLICIT, true);
      store(AUTO, changed.isAutoDetectionEnabled());
    }
    if (notifications()) store(NOTIFICATIONS, changed.areNotificationsEnabled());
    if (offsetNotifications()) store(OFFSET_NOTIFICATIONS, changed.areTimeZoneOffsetChangeNotificationsEnabled());
    SystemBackground.handler().post(this::notifyListeners);
    return true;
  }

  private static void store(String name, boolean value) {
    if (DeviceTime.setting(name, true) != value) DeviceTime.set(name, value);
  }

  @Override
  public void addListener(ITimeZoneDetectorListener listener) {
    device.enforceManage();
    listeners.register(Objects.requireNonNull(listener), null);
  }

  @Override
  public void removeListener(ITimeZoneDetectorListener listener) {
    device.enforceManage();
    if (!listeners.unregister(Objects.requireNonNull(listener))) {
      System.err.println("W/time_zone_detector: Client asked to remove listener=" + listener + ", but no listeners were removed.");
    }
  }

  private void notifyListeners() {
    synchronized (listeners) {
      for (int i = listeners.beginBroadcast() - 1; i >= 0; i--) {
        try {
          listeners.getBroadcastItem(i).onChange();
        } catch (RemoteException e) {
          // RemoteCallbackList drops the dead ones.
        }
      }
      listeners.finishBroadcast();
    }
  }

  @Override
  public TimeZoneState getTimeZoneState() {
    device.enforceManage();
    return new TimeZoneState(zone(), unsure());
  }

  @Override
  public boolean confirmTimeZone(String timeZoneId) {
    device.enforceManage();
    if (!Objects.requireNonNull(timeZoneId).equals(zone())) return false;
    confirmed = true;
    return true;
  }

  @Override
  public boolean setManualTimeZone(ManualTimeZoneSuggestion suggestion) {
    device.enforceManage();
    return choose(suggestion);
  }

  @Override
  public boolean suggestManualTimeZone(ManualTimeZoneSuggestion suggestion) {
    device.enforceSuggestManual();
    return choose(suggestion);
  }

  private boolean choose(ManualTimeZoneSuggestion suggestion) {
    String chosen = Objects.requireNonNull(suggestion).getZoneId();
    if (capabilities().getSetManualTimeZoneCapability() != DeviceTime.POSSESSED) {
      System.err.println("I/time_zone_detector: User does not have the capability needed to set the time zone manually: " + chosen);
      return false;
    }
    if (chosen.equals(zone())) return confirmed = true;
    System.err.println("W/time_zone_detector: [AnyAndroid] fuseau « " + chosen + " » refusé : l'appareil garde celui de son démarrage");
    return false;
  }

  /** Kept but never used without telephony detection (doAutoTimeZoneDetection). */
  @Override
  public void suggestTelephonyTimeZone(TelephonyTimeZoneSuggestion suggestion) {
    device.enforceSuggestTelephony();
    Objects.requireNonNull(suggestion);
  }

  /** The zone of the user's home, for one who travels: unknown. Newer than android-17.0.0_r1. */
  @Override
  public String getHomeTimeZone() {
    device.enforceManage();
    return null;
  }
}
