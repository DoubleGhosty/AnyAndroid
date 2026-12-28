package aa.host.services;

import android.app.time.ExternalTimeSuggestion;
import android.app.time.ITimeDetectorListener;
import android.app.time.TimeCapabilities;
import android.app.time.TimeCapabilitiesAndConfig;
import android.app.time.TimeConfiguration;
import android.app.time.TimeState;
import android.app.time.UnixEpochTime;
import android.app.timedetector.ManualTimeSuggestion;
import android.app.timedetector.TelephonyTimeSuggestion;
import android.content.res.Resources;
import android.os.ParcelableException;
import android.os.RemoteCallbackList;
import android.os.RemoteException;
import android.os.SystemClock;
import android.os.UserHandle;
import java.time.DateTimeException;
import java.util.Objects;

/**
 * The "time_detector" service (TimeDetectorService, TimeDetectorStrategyImpl and
 * ConfigurationInternal of android-17.0.0_r1).
 *
 * <p>The clock is the one of Windows, which sets it from the network or has it from the user:
 * nobody has to confirm it, and nothing sets it from here. A time chosen by the user is refused
 * (false), as when a policy forbids it. AnyAndroid asks no time server itself: there is no "latest
 * network time", what Android answers before its first one.
 */
public final class TimeDetectorService extends android.app.timedetector.ITimeDetectorService.Stub {
  private static final String AUTO = "auto_time";
  /** ServiceConfigAccessorImpl.SYSTEM_CLOCK_CONFIRMATION_THRESHOLD_MILLIS. */
  private static final int CONFIRMATION_THRESHOLD = 1000;

  private final DeviceTime device;
  private final RemoteCallbackList<ITimeDetectorListener> listeners = new RemoteCallbackList<>();

  public TimeDetectorService(PackageService packages) {
    device = new DeviceTime(packages);
  }

  /** ServiceConfigAccessorImpl.isAutoDetectionSupported: by the sources the image allows. */
  private boolean automatic() {
    Resources res = Resources.getSystem();
    int id = res.getIdentifier("config_autoTimeSourcesPriority", "array", "android");
    if (id == 0) return false;
    for (String source : res.getStringArray(id)) {
      if (!"telephony".equals(source) || device.hasTelephony()) return true;
    }
    return false;
  }

  /** ConfigurationInternal.timeCapabilities; no policy forbids the user anything (UserService). */
  private TimeCapabilities capabilities() {
    boolean automatic = automatic();
    return new TimeCapabilities.Builder(UserHandle.of(0))
        .setConfigureAutoDetectionEnabledCapability(automatic ? DeviceTime.POSSESSED : DeviceTime.NOT_SUPPORTED)
        .setSetManualTimeCapability(
            automatic && DeviceTime.setting(AUTO, true) ? DeviceTime.NOT_APPLICABLE : DeviceTime.POSSESSED)
        .build();
  }

  private static TimeConfiguration configuration() {
    return new TimeConfiguration.Builder().setAutoDetectionEnabled(DeviceTime.setting(AUTO, true)).build();
  }

  @Override
  public TimeCapabilitiesAndConfig getCapabilitiesAndConfig() {
    device.enforceManage();
    return new TimeCapabilitiesAndConfig(capabilities(), configuration());
  }

  @Override
  public synchronized boolean updateConfiguration(TimeConfiguration requested) {
    device.enforceManage();
    Objects.requireNonNull(requested);
    TimeConfiguration changed = capabilities().tryApplyConfigChanges(configuration(), requested);
    if (changed == null) return false;
    if (automatic() && DeviceTime.setting(AUTO, true) != changed.isAutoDetectionEnabled()) {
      DeviceTime.set(AUTO, changed.isAutoDetectionEnabled());
    }
    SystemBackground.handler().post(this::notifyListeners);
    return true;
  }

  @Override
  public void addListener(ITimeDetectorListener listener) {
    device.enforceManage();
    listeners.register(Objects.requireNonNull(listener), null);
  }

  @Override
  public void removeListener(ITimeDetectorListener listener) {
    device.enforceManage();
    if (!listeners.unregister(Objects.requireNonNull(listener))) {
      System.err.println("W/time_detector: Client asked to remove listener=" + listener + ", but no listeners were removed.");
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
  public TimeState getTimeState() {
    device.enforceManage();
    return new TimeState(new UnixEpochTime(SystemClock.elapsedRealtime(), System.currentTimeMillis()), false);
  }

  @Override
  public boolean confirmTime(UnixEpochTime time) {
    device.enforceManage();
    long then = Objects.requireNonNull(time).at(SystemClock.elapsedRealtime()).getUnixEpochTimeMillis();
    return Math.abs(then - System.currentTimeMillis()) <= CONFIRMATION_THRESHOLD;
  }

  @Override
  public boolean setManualTime(ManualTimeSuggestion suggestion) {
    device.enforceManage();
    return choose(suggestion);
  }

  @Override
  public boolean suggestManualTime(ManualTimeSuggestion suggestion) {
    device.enforceSuggestManual();
    return choose(suggestion);
  }

  private boolean choose(ManualTimeSuggestion suggestion) {
    Objects.requireNonNull(suggestion);
    if (capabilities().getSetManualTimeCapability() != DeviceTime.POSSESSED) {
      System.err.println("I/time_detector: User does not have the capability needed to set the time manually");
      return false;
    }
    System.err.println("W/time_detector: [AnyAndroid] heure refusée : c'est celle de Windows qui vaut");
    return false;
  }

  /** Neither is used: the clock is not this service's to set. */
  @Override
  public void suggestTelephonyTime(TelephonyTimeSuggestion suggestion) {
    device.enforceSuggestTelephony();
    Objects.requireNonNull(suggestion);
  }

  @Override
  public void suggestExternalTime(ExternalTimeSuggestion suggestion) {
    device.enforce(DeviceTime.SUGGEST_EXTERNAL, "suggest time from external source");
    Objects.requireNonNull(suggestion);
  }

  @Override
  public UnixEpochTime latestNetworkTime() {
    throw new ParcelableException(new DateTimeException("Missing network time fix"));
  }
}
