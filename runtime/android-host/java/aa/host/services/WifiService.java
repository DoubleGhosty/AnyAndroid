package aa.host.services;

import android.net.DhcpInfo;
import android.net.wifi.ISubsystemRestartCallback;
import android.net.wifi.IScanResultsCallback;
import android.net.wifi.IWifiStateChangedListener;
import android.net.wifi.WifiInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.WorkSource;
import com.android.wifi.x.com.android.modules.utils.ParceledListSlice;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * The "wifi" service: WifiServiceImpl (packages/modules/Wifi, android-17.0.0_r1) of a phone whose
 * Wi-Fi is turned off, its network being the wired one of {@link ConnectivityService}.
 *
 * <p>Every phone has the feature android.hardware.wifi, and applications take
 * {@code getSystemService(WIFI_SERVICE)} for granted: without it WifiFrameworkInitializer gives
 * null (the Google app stops on it). The host's own Wi-Fi is not shown as Android's: its sockets
 * reach the network whatever the adapter.
 *
 * <p>The answers are those of WifiServiceImpl in the state WIFI_STATE_DISABLED: an empty WifiInfo
 * and DhcpInfo, no scan result, no saved network, no feature of the chip; only the 2.4 GHz band is
 * supported (config_wifi24ghzSupport, true by default, asks no chip). Locks and network
 * suggestions are kept, as they are with Wi-Fi off. Permissions as there.
 *
 * <p>Not done: turning Wi-Fi on (refused, also to the system's applications), the broadcast of a
 * failed scan, the validation of network suggestions, access points, Passpoint, the callbacks'
 * calls (the state never changes).
 */
public final class WifiService extends android.net.wifi.IWifiManager.Stub {
  private static final int PERMISSION_GRANTED = 0;
  private static final int PER_USER_RANGE = 100000;
  /** WifiManager.WIFI_STATE_DISABLED, WIFI_AP_STATE_DISABLED. */
  private static final int WIFI_STATE_DISABLED = 1;
  private static final int WIFI_AP_STATE_DISABLED = 11;
  /** WifiManager.WIFI_MODE_FULL to WIFI_MODE_FULL_LOW_LATENCY (WifiLockManager.isValidLockMode). */
  private static final int WIFI_MODE_FULL = 1;
  private static final int WIFI_MODE_FULL_LOW_LATENCY = 4;
  /** WifiManager.STATUS_NETWORK_SUGGESTIONS_*. */
  private static final int SUGGESTIONS_SUCCESS = 0;
  private static final int SUGGESTIONS_ERROR_REMOVE_INVALID = 5;

  private final PackageService packages;
  private final Set<IBinder> locks = new HashSet<>();
  /** WifiMulticastLockManager's holders: uid, tag and binder of each lock. */
  private final List<List<Object>> multicastLocks = new ArrayList<>();
  private final Map<String, List<Object>> suggestions = new HashMap<>();

  public WifiService(PackageService packages) {
    this.packages = packages;
  }

  /** Context.enforceCallingOrSelfPermission(permission, message). */
  private void enforce(String permission, String message) {
    int uid = Binder.getCallingUid();
    if (uid == 1000 || uid == 0 || packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED) return;
    throw new SecurityException((message == null ? "" : message + ": ") + "Neither user " + uid
        + " nor current process has " + permission + ".");
  }

  private void enforceAccess() {
    enforce("android.permission.ACCESS_WIFI_STATE", "WifiService");
  }

  private void enforceMulticast() {
    enforce("android.permission.CHANGE_WIFI_MULTICAST_STATE", "WifiService");
  }

  /** enforceChangePermission: NETWORK_SETTINGS, otherwise CHANGE_WIFI_STATE (its app op keeps its default, allowed). */
  private void enforceChange(String packageName) {
    checkPackage(packageName);
    int uid = Binder.getCallingUid();
    if (packages.checkUidPermission("android.permission.NETWORK_SETTINGS", uid) == PERMISSION_GRANTED) return;
    enforce("android.permission.CHANGE_WIFI_STATE", "WifiService");
  }

  /** AppOpsManager.checkPackage. */
  private void checkPackage(String packageName) {
    int uid = Binder.getCallingUid();
    if (packageName != null) {
      if ((uid == 1000 || uid == 0) && "android".equals(packageName)) return;
      if (packages.getPackageUid(packageName, 0, uid / PER_USER_RANGE) == uid) return;
    }
    throw new SecurityException("Package " + packageName + " does not belong to " + uid);
  }

  // --- State ---

  /** WifiManager.VERBOSE_LOGGING_LEVEL_DISABLED (the constructor of WifiManager asks it). */
  public int getVerboseLoggingLevel() {
    return 0;
  }

  public int getWifiEnabledState() {
    enforceAccess();
    return WIFI_STATE_DISABLED;
  }

  public int getWifiApEnabledState() {
    enforceAccess();
    return WIFI_AP_STATE_DISABLED;
  }

  /** Refused: false, as to an application that targets Android 10 or later. */
  public boolean setWifiEnabled(String packageName, boolean enable) {
    enforceChange(packageName);
    return false;
  }

  /** The setting WIFI_SCAN_ALWAYS_AVAILABLE's default. */
  public boolean isScanAlwaysAvailable() {
    enforceAccess();
    return false;
  }

  public void addWifiStateChangedListener(IWifiStateChangedListener listener) {
    enforceAccess();
    if (listener == null) throw new IllegalArgumentException("listener must not be null");
  }

  public void removeWifiStateChangedListener(IWifiStateChangedListener listener) {
    enforceAccess();
    if (listener == null) throw new IllegalArgumentException("listener must not be null");
  }

  public void registerSubsystemRestartCallback(ISubsystemRestartCallback callback) {
    if (callback == null) throw new IllegalArgumentException("Callback must not be null");
    enforceAccess();
  }

  public void unregisterSubsystemRestartCallback(ISubsystemRestartCallback callback) {
    if (callback == null) throw new IllegalArgumentException("Callback must not be null");
    enforceAccess();
  }

  // --- Scans, networks, connection ---

  public boolean startScan(String packageName, String featureId) {
    enforceChange(packageName);
    return false;
  }

  /** WifiManager gives an empty list too when the caller may not see the results. */
  public ParceledListSlice getScanResults(String callingPackage, String callingFeatureId) {
    enforceAccess();
    return new ParceledListSlice<>(new ArrayList<>());
  }

  public void registerScanResultsCallback(IScanResultsCallback callback) {
    if (callback == null) throw new IllegalArgumentException("callback must not be null");
    enforceAccess();
  }

  public void unregisterScanResultsCallback(IScanResultsCallback callback) {
    enforceAccess();
  }

  public ParceledListSlice getConfiguredNetworks(String packageName, String featureId, boolean callerNetworksOnly) {
    enforceAccess();
    checkPackage(packageName);
    return new ParceledListSlice<>(new ArrayList<>());
  }

  public WifiInfo getConnectionInfo(String callingPackage, String callingFeatureId) {
    enforceAccess();
    checkPackage(callingPackage);
    return new WifiInfo();
  }

  public DhcpInfo getDhcpInfo(String packageName) {
    enforceAccess();
    checkPackage(packageName);
    return new DhcpInfo();
  }

  // --- What the chip supports ---

  public boolean isFeatureSupported(int feature) {
    enforceAccess();
    return false;
  }

  public boolean is24GHzBandSupported() {
    return true;
  }

  public boolean is5GHzBandSupported() {
    return false;
  }

  public boolean is6GHzBandSupported() {
    return false;
  }

  public boolean is60GHzBandSupported() {
    return false;
  }

  public boolean isWifiStandardSupported(int standard) {
    return false;
  }

  // --- Locks ---

  public boolean acquireWifiLock(IBinder lock, int lockType, String tag, WorkSource ws, String packageName,
      Bundle extras) {
    if (packageName == null) throw new NullPointerException("Package name should not be null");
    enforce("android.permission.WAKE_LOCK", null);
    if (lockType < WIFI_MODE_FULL || lockType > WIFI_MODE_FULL_LOW_LATENCY) {
      throw new IllegalArgumentException("lockMode =" + lockType);
    }
    synchronized (locks) {
      return locks.add(lock);
    }
  }

  public boolean releaseWifiLock(IBinder lock) {
    enforce("android.permission.WAKE_LOCK", null);
    synchronized (locks) {
      return locks.remove(lock);
    }
  }

  private static List<Object> multicastLock(IBinder binder, String lockTag) {
    return java.util.Arrays.asList(Binder.getCallingUid(), lockTag, binder);
  }

  public void acquireMulticastLock(IBinder binder, String lockTag, String attributionTag, String packageName) {
    enforceMulticast();
    synchronized (multicastLocks) {
      multicastLocks.add(multicastLock(binder, lockTag));
    }
  }

  public void releaseMulticastLock(IBinder binder, String lockTag) {
    enforceMulticast();
    synchronized (multicastLocks) {
      multicastLocks.remove(multicastLock(binder, lockTag));
    }
  }

  public boolean isMulticastEnabled() {
    enforceAccess();
    synchronized (multicastLocks) {
      return !multicastLocks.isEmpty();
    }
  }

  // --- Network suggestions (WifiNetworkSuggestionsManager) ---

  /** An added suggestion replaces an equal one. */
  public int addNetworkSuggestions(List networkSuggestions, String packageName, String featureId) {
    enforceChange(packageName);
    if (networkSuggestions == null) return SUGGESTIONS_SUCCESS;
    synchronized (suggestions) {
      List<Object> mine = suggestions.computeIfAbsent(packageName, k -> new ArrayList<>());
      for (Object s : networkSuggestions) {
        mine.remove(s);
        mine.add(s);
      }
    }
    return SUGGESTIONS_SUCCESS;
  }

  /** An empty list removes all the package's suggestions; one it has not added removes none. */
  public int removeNetworkSuggestions(List networkSuggestions, String packageName, int action) {
    enforceChange(packageName);
    if (networkSuggestions == null) return SUGGESTIONS_SUCCESS;
    synchronized (suggestions) {
      List<Object> mine = suggestions.get(packageName);
      if (mine == null || !mine.containsAll(networkSuggestions)) return SUGGESTIONS_ERROR_REMOVE_INVALID;
      if (networkSuggestions.isEmpty()) {
        mine.clear();
      } else {
        mine.removeAll(networkSuggestions);
      }
      if (mine.isEmpty()) suggestions.remove(packageName);
    }
    return SUGGESTIONS_SUCCESS;
  }

  public ParceledListSlice getNetworkSuggestions(String packageName) {
    checkPackage(packageName);
    enforceAccess();
    synchronized (suggestions) {
      List<Object> mine = suggestions.get(packageName);
      return new ParceledListSlice<>(mine == null ? new ArrayList<>() : new ArrayList<>(mine));
    }
  }
}
